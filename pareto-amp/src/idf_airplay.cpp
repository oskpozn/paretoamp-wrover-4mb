// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Geelen Audio contributors

#include "idf_airplay.h"

#if HAL_HAS_AIRPLAY

#include "audio_engine.h"
#include "hal/dac.h"
#include "idf_audio_arbitrator.h"
#include "idf_config_manager.h"
#include "idf_events.h"
#include "idf_volume.h"
#include "idf_identity.h"
#include "idf_led.h"
#include "idf_mdns.h"
#include "idf_voice_feedback.h"

#include "raop.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace geelen_idf {

namespace {

constexpr const char* TAG = "airplay";

// AirPlay uses a shorter AudioEngine prefill than Snapclient's 750 ms default
// while still exceeding the 185 ms I2S DMA ring (16 * 512 frames) + low-water
// threshold so the initial DMA prime never triggers an immediate rebuffer loop.
constexpr uint32_t kAirplayPrefillMs = 240;
constexpr uint32_t kAirplayLowWaterMs = 40;
// Must match init_i2s() in idf_main.cpp: 16 * 512 frames @ 44.1 kHz (~185.8 ms).
constexpr uint32_t kI2sDmaLatencyMs = (16U * 512U * 1000U) / geelen::SAMPLE_RATE;
constexpr uint32_t kTotalOutputLatencyMs = kAirplayPrefillMs + kI2sDmaLatencyMs;

// PSRAM RTP reorder backing buffer passed to rtp_init via RAOP_SETUP:
// 384 frames * 1408 bytes (352 stereo s16 samples) = ~528 KiB (~3.07 s),
// exceeding rtp.c's BUFFER_FRAMES_MIN (375) in one contiguous PSRAM allocation.
constexpr size_t kRtpSlotBytes = 352 * 4;
constexpr size_t kRtpSlotCount = 384;
constexpr size_t kRtpBackingBytes = kRtpSlotCount * kRtpSlotBytes;

// PSRAM staging ring between rtp_thread's non-blocking data callback and our
// Core 1 feeder task that enforces NTP/RTP playtime gating.
constexpr size_t kStageMaxBytes = 1408;
constexpr size_t kStageSlots = 256;

struct StageSlot {
  uint32_t playtime_ms;
  uint16_t len_bytes;
  uint8_t pcm[kStageMaxBytes];
};

geelen::AudioEngine* s_engine = nullptr;
ConfigManager* s_cfg = nullptr;

struct raop_ctx_s* s_raop = nullptr;
uint8_t* s_rtp_backing = nullptr;

StageSlot* s_stage = nullptr;
SemaphoreHandle_t s_stage_mutex = nullptr;
SemaphoreHandle_t s_stage_sem = nullptr;
size_t s_stage_head = 0;
size_t s_stage_tail = 0;
size_t s_stage_count = 0;

TaskHandle_t s_task = nullptr;
std::atomic<bool> s_running{false};
std::atomic<bool> s_enabled{true};
std::atomic<bool> s_wifi_up{false};
std::atomic<bool> s_session_active{false};
std::atomic<bool> s_ap_vol_inited{false};
std::atomic<bool> s_sync_gate_armed{true};
std::atomic<uint32_t> s_flush_gen{0};

uint32_t now_ms() {
  return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

void stage_clear() {
  if (!s_stage_mutex) return;
  xSemaphoreTake(s_stage_mutex, portMAX_DELAY);
  s_stage_head = 0;
  s_stage_tail = 0;
  s_stage_count = 0;
  xSemaphoreGive(s_stage_mutex);
}

void stage_push(const uint8_t* data, size_t len, uint32_t playtime_ms) {
  if (!s_stage || !s_stage_mutex || !data || len == 0 || len > kStageMaxBytes) return;

  xSemaphoreTake(s_stage_mutex, portMAX_DELAY);
  if (s_stage_count >= kStageSlots) {
    s_stage_tail = (s_stage_tail + 1) % kStageSlots;
    s_stage_count--;
  }
  StageSlot& slot = s_stage[s_stage_head];
  slot.playtime_ms = playtime_ms;
  slot.len_bytes = (uint16_t)len;
  memcpy(slot.pcm, data, len);
  s_stage_head = (s_stage_head + 1) % kStageSlots;
  s_stage_count++;
  xSemaphoreGive(s_stage_mutex);

  if (s_stage_sem) xSemaphoreGive(s_stage_sem);
}

bool stage_peek(StageSlot* out) {
  if (!s_stage || !s_stage_mutex || !out) return false;
  xSemaphoreTake(s_stage_mutex, portMAX_DELAY);
  if (s_stage_count == 0) {
    xSemaphoreGive(s_stage_mutex);
    return false;
  }
  *out = s_stage[s_stage_tail];
  xSemaphoreGive(s_stage_mutex);
  return true;
}

void stage_pop() {
  if (!s_stage_mutex) return;
  xSemaphoreTake(s_stage_mutex, portMAX_DELAY);
  if (s_stage_count > 0) {
    s_stage_tail = (s_stage_tail + 1) % kStageSlots;
    s_stage_count--;
  }
  xSemaphoreGive(s_stage_mutex);
}

uint8_t map_raop_db_to_pct(double db) {
  if (db >= 0.0) return 100;
  if (db < -30.0) db = -30.0;
  double lin = pow(10.0, db / 20.0) * 100.0;
  long pct = lround(lin);
  if (pct < 1) pct = 1;
  if (pct > 100) pct = 100;
  return (uint8_t)pct;
}

bool on_raop_cmd(raop_event_t event, ...) {
  va_list args;
  va_start(args, event);
  bool ok = true;

  switch (event) {
    case RAOP_SETUP: {
      if (arbitrator().isActive() && !arbitrator().requestOwnership(ArbOwner::AirPlay)) {
        ESP_LOGW(TAG, "RAOP_SETUP rejected (auto-switch disabled)");
        ok = false;
        break;
      }
      uint8_t** buf = va_arg(args, uint8_t**);
      size_t* size = va_arg(args, size_t*);
      if (buf && size && s_rtp_backing) {
        *buf = s_rtp_backing;
        *size = kRtpBackingBytes;
      }
      stage_clear();
      s_flush_gen.fetch_add(1, std::memory_order_release);
      s_sync_gate_armed.store(true, std::memory_order_release);
      s_session_active.store(true, std::memory_order_release);
      const bool first_init = !s_ap_vol_inited.exchange(true, std::memory_order_acq_rel);
      volumeOnProtocolSessionStart(VolProto::AirPlay, first_init);
      if (s_engine && !arbitrator().isActive()) {
        s_engine->setPrefillConfig(kAirplayPrefillMs, kAirplayLowWaterMs);
        if (!voiceFeedbackActive()) s_engine->flush();
      }
      ESP_LOGI(TAG, "RAOP_SETUP (prefill=%ums dma=%ums)",
               (unsigned)kAirplayPrefillMs, (unsigned)kI2sDmaLatencyMs);
      break;
    }

    case RAOP_STREAM:
      if (arbitrator().isActive() && !arbitrator().requestOwnership(ArbOwner::AirPlay)) {
        ESP_LOGW(TAG, "RAOP_STREAM rejected (auto-switch disabled)");
        ok = false;
        break;
      }
      s_session_active.store(true, std::memory_order_release);
      s_sync_gate_armed.store(true, std::memory_order_release);
      ESP_LOGI(TAG, "RAOP_STREAM");
      break;

    case RAOP_FLUSH:
      stage_clear();
      s_flush_gen.fetch_add(1, std::memory_order_release);
      s_sync_gate_armed.store(true, std::memory_order_release);
      if (s_engine) s_engine->flush();
      ESP_LOGI(TAG, "RAOP_FLUSH -> flushed AudioEngine");
      break;

    case RAOP_STOP:
      stage_clear();
      s_flush_gen.fetch_add(1, std::memory_order_release);
      s_sync_gate_armed.store(true, std::memory_order_release);
      if (s_session_active.exchange(false, std::memory_order_acq_rel)) {
        s_ap_vol_inited.store(false, std::memory_order_release);
        if (arbitrator().isActive()) {
          arbitrator().releaseOwnership(ArbOwner::AirPlay);
        } else if (s_engine) {
          s_engine->flush();
        }
      }
      ESP_LOGI(TAG, "RAOP_STOP");
      break;

    case RAOP_STALLED:
      stage_clear();
      s_flush_gen.fetch_add(1, std::memory_order_release);
      s_sync_gate_armed.store(true, std::memory_order_release);
      if (s_raop) raop_abort(s_raop);
      if (s_session_active.exchange(false, std::memory_order_acq_rel)) {
        s_ap_vol_inited.store(false, std::memory_order_release);
        if (arbitrator().isActive()) {
          arbitrator().releaseOwnership(ArbOwner::AirPlay);
        } else if (s_engine) {
          s_engine->flush();
        }
      }
      ESP_LOGW(TAG, "RAOP_STALLED -> aborted session");
      break;

    case RAOP_VOLUME: {
      double db = va_arg(args, double);
      if (s_engine) {
        s_ap_vol_inited.store(true, std::memory_order_release);
        const bool is_active = (!arbitrator().isActive() || arbitrator().canFeed(ArbOwner::AirPlay));
        if (db <= -144.0) {
          volumeOnProtocolRemote(VolProto::AirPlay, 0, true, is_active);
          ESP_LOGI(TAG, "RAOP_VOLUME: muted (db=%.2f)", db);
        } else {
          uint8_t pct = map_raop_db_to_pct(db);
          volumeOnProtocolRemote(VolProto::AirPlay, pct, false, is_active);
          ESP_LOGI(TAG, "RAOP_VOLUME: db=%.2f -> %u%%", db, (unsigned)pct);
        }
      }
      break;
    }

    case RAOP_METADATA: {
      const char* artist = va_arg(args, const char*);
      const char* album = va_arg(args, const char*);
      const char* title = va_arg(args, const char*);
      ESP_LOGI(TAG, "track: %s - %s (%s)",
               artist ? artist : "", title ? title : "", album ? album : "");
      break;
    }

    default:
      break;
  }

  va_end(args);
  return ok;
}

void on_raop_data(const uint8_t* data, size_t len, uint32_t playtime_ms) {
  if (!s_running.load(std::memory_order_relaxed)) return;
  if (arbitrator().isActive() && !arbitrator().canFeed(ArbOwner::AirPlay)) return;
  stage_push(data, len, playtime_ms);
}

void start_raop_if_ready() {
  if (s_raop || !s_enabled.load(std::memory_order_acquire) ||
      !s_wifi_up.load(std::memory_order_acquire) || !mdnsIsUp()) {
    return;
  }

  esp_netif_ip_info_t ip_info{};
  esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  if (!netif || esp_netif_get_ip_info(netif, &ip_info) != ESP_OK || ip_info.ip.addr == 0) {
    return;
  }

  uint8_t mac[6] = {0};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);

  char host[HOSTNAME_MAX] = {0};
  if (s_cfg) s_cfg->getHostname(host, sizeof(host));
  if (!host[0] && !identityCopyHostname(host, sizeof(host))) {
    snprintf(host, sizeof(host), "pareto-amp");
  }

  s_raop = raop_create(ip_info.ip.addr, host, mac, 11025, &on_raop_cmd, &on_raop_data);
  if (s_raop) {
    ESP_LOGI(TAG, "AirPlay 1 ready (%02X%02X%02X%02X%02X%02X@%s on port 5000)",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], host);
  } else {
    ESP_LOGE(TAG, "raop_create failed");
  }
}

void stop_raop() {
  s_session_active.store(false, std::memory_order_release);
  if (s_raop) {
    raop_delete(s_raop);
    s_raop = nullptr;
  }
  stage_clear();
  if (s_engine && (!arbitrator().isActive() || arbitrator().canFeed(ArbOwner::AirPlay))) {
    s_engine->flush();
  }
}

void airplay_task(void*) {
  StageSlot slot{};
  const size_t max_ring_frames =
      (size_t)geelen::SAMPLE_RATE * 320U / 1000U;

  while (s_running.load(std::memory_order_acquire)) {
    const bool should_listen =
        s_enabled.load(std::memory_order_acquire) &&
        s_wifi_up.load(std::memory_order_acquire) && mdnsIsUp();
    if (!s_raop && should_listen) {
      start_raop_if_ready();
    } else if (s_raop && !should_listen) {
      stop_raop();
    }

    if (!stage_peek(&slot)) {
      if (s_stage_sem) {
        xSemaphoreTake(s_stage_sem, pdMS_TO_TICKS(100));
      } else {
        vTaskDelay(pdMS_TO_TICKS(20));
      }
      continue;
    }

    if (arbitrator().isActive() && !arbitrator().canFeed(ArbOwner::AirPlay)) {
      stage_pop();
      continue;
    }

    if (voiceFeedbackActive()) {
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }

    const uint32_t gen = s_flush_gen.load(std::memory_order_acquire);
    const uint32_t now = now_ms();
    const uint32_t target_feed = slot.playtime_ms - kTotalOutputLatencyMs;
    const int32_t wait_ms = (int32_t)(target_feed - now);

    if (s_sync_gate_armed.load(std::memory_order_acquire)) {
      if (wait_ms > 5) {
        uint32_t sleep_ms = (uint32_t)wait_ms;
        if (sleep_ms > 20U) sleep_ms = 20U;
        const TickType_t ticks = pdMS_TO_TICKS(sleep_ms);
        vTaskDelay(ticks > 0 ? ticks : 1);
        continue;
      }
      if ((int32_t)(now - target_feed) > 50) {
        stage_pop();
        continue;
      }
      s_sync_gate_armed.store(false, std::memory_order_release);
      ESP_LOGI(TAG, "sync gate released (playtime=%lu now=%lu total_lat=%lu ms)",
               (unsigned long)slot.playtime_ms, (unsigned long)now,
               (unsigned long)kTotalOutputLatencyMs);
    } else {
      if ((int32_t)(now - slot.playtime_ms) > 40) {
        stage_pop();
        continue;
      }
      if (wait_ms > 320 ||
          (s_engine && s_engine->bufferedFrames() >= max_ring_frames)) {
        const TickType_t ticks = pdMS_TO_TICKS(10);
        vTaskDelay(ticks > 0 ? ticks : 1);
        continue;
      }
    }

    if (gen != s_flush_gen.load(std::memory_order_acquire)) {
      continue;
    }

    if (s_engine && arbitrator().canFeed(ArbOwner::AirPlay)) {
      s_engine->feedPCM(slot.pcm, slot.len_bytes);
    }
    stage_pop();
  }

  stop_raop();
  s_task = nullptr;
  vTaskDelete(nullptr);
}

void on_wifi_up(void*, esp_event_base_t, int32_t, void*) {
  s_wifi_up.store(true, std::memory_order_release);
  if (s_stage_sem) xSemaphoreGive(s_stage_sem);
}

void on_wifi_down(void*, esp_event_base_t, int32_t, void*) {
  s_wifi_up.store(false, std::memory_order_release);
  if (s_stage_sem) xSemaphoreGive(s_stage_sem);
}

}  // namespace

bool airplayStart(geelen::AudioEngine* engine, ConfigManager* cfg) {
  if (!engine || !cfg) return false;
  if (s_running.load(std::memory_order_acquire)) return true;

  s_engine = engine;
  s_cfg = cfg;
  if (!arbitrator().isActive()) {
    s_engine->setPrefillConfig(kAirplayPrefillMs, kAirplayLowWaterMs);
    s_enabled.store(true, std::memory_order_release);
  } else {
    s_enabled.store(arbitrator().isEnabled(), std::memory_order_release);
  }

  if (!s_rtp_backing) {
    s_rtp_backing = (uint8_t*)heap_caps_malloc(kRtpBackingBytes, MALLOC_CAP_SPIRAM);
    if (!s_rtp_backing) {
      ESP_LOGE(TAG, "failed to allocate %u bytes PSRAM RTP buffer", (unsigned)kRtpBackingBytes);
      return false;
    }
  }
  if (!s_stage) {
    s_stage = (StageSlot*)heap_caps_calloc(kStageSlots, sizeof(StageSlot), MALLOC_CAP_SPIRAM);
    if (!s_stage) {
      ESP_LOGE(TAG, "failed to allocate PSRAM playout stage ring");
      return false;
    }
  }
  if (!s_stage_mutex) s_stage_mutex = xSemaphoreCreateMutex();
  if (!s_stage_sem) s_stage_sem = xSemaphoreCreateBinary();
  if (!s_stage_mutex || !s_stage_sem) return false;

  stage_clear();
  s_sync_gate_armed.store(true, std::memory_order_release);
  s_session_active.store(false, std::memory_order_release);
  s_running.store(true, std::memory_order_release);

  eventRegister(EV_WIFI_UP, &on_wifi_up, nullptr);
  eventRegister(EV_WIFI_DOWN, &on_wifi_down, nullptr);
  eventRegister(EV_WIFI_AP_FALLBACK, &on_wifi_down, nullptr);

  esp_netif_ip_info_t ip_info{};
  esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  if (netif && esp_netif_get_ip_info(netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
    s_wifi_up.store(true, std::memory_order_release);
  }

  // Pinned to Core 1 at priority 5 (below audio_task at 20). On classic ESP32
  // WROVER, place the stack in PSRAM so internal DRAM stays clear for Wi-Fi/DMA.
#if CONFIG_IDF_TARGET_ESP32
  if (xTaskCreatePinnedToCoreWithCaps(airplay_task, "airplay", 6144, nullptr, 5,
                                      &s_task, 1, MALLOC_CAP_SPIRAM) != pdPASS) {
#else
  if (xTaskCreatePinnedToCore(airplay_task, "airplay", 6144, nullptr, 5, &s_task, 1) != pdPASS) {
#endif
    ESP_LOGE(TAG, "failed to create airplay task");
    s_running.store(false, std::memory_order_release);
    return false;
  }

  ESP_LOGI(TAG, "AirPlay 1 receiver armed (enabled=%d, Core 1 prio 5, stack 6144 B DRAM, PSRAM buffers)",
           (int)s_enabled.load(std::memory_order_relaxed));
  return true;
}

void airplayStop() {
  s_running.store(false, std::memory_order_release);
  if (s_stage_sem) xSemaphoreGive(s_stage_sem);
}

bool airplayIsRunning() {
  return s_running.load(std::memory_order_acquire);
}

void airplaySetEnabled(bool enabled) {
  s_enabled.store(enabled, std::memory_order_release);
  if (!enabled) {
    s_session_active.store(false, std::memory_order_release);
    s_ap_vol_inited.store(false, std::memory_order_release);
    stage_clear();
    s_flush_gen.fetch_add(1, std::memory_order_release);
    s_sync_gate_armed.store(true, std::memory_order_release);
    if (s_raop) raop_abort(s_raop);
  }
  if (s_stage_sem) xSemaphoreGive(s_stage_sem);
}

void airplayStopSession() {
  s_session_active.store(false, std::memory_order_release);
  s_ap_vol_inited.store(false, std::memory_order_release);
  stage_clear();
  s_flush_gen.fetch_add(1, std::memory_order_release);
  s_sync_gate_armed.store(true, std::memory_order_release);
  if (s_raop) raop_abort(s_raop);
  if (s_stage_sem) xSemaphoreGive(s_stage_sem);
}

void airplaySetRemoteVolumePct(uint8_t /*pct*/) {
  // AirPlay 1 (RAOP) only receives client RTSP SET_PARAMETER volume; local gain
  // stays managed via AudioEngine/VolumeCoordinator.
}

}  // namespace geelen_idf

#endif  // HAL_HAS_AIRPLAY

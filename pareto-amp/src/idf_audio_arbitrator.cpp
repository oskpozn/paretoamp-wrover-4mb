// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Geelen Audio contributors

#include "idf_audio_arbitrator.h"

#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32

#include "audio_engine.h"
#include "idf_config_manager.h"
#include "idf_events.h"
#include "idf_state_stream.h"
#include "idf_voice_feedback.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <atomic>

namespace geelen_idf {

namespace {

constexpr const char* TAG = "arb";
constexpr uint64_t kGraceDurationUs = 4000000ULL;
constexpr uint32_t kAirplayPrefillMs = 240;
constexpr uint32_t kAirplayLowWaterMs = 40;
constexpr uint32_t kSpotifyPrefillMs = 300;
constexpr uint32_t kSpotifyLowWaterMs = 60;

geelen::AudioEngine* s_engine = nullptr;
ConfigManager* s_cfg = nullptr;
ArbHooks s_hooks{};
SemaphoreHandle_t s_mutex = nullptr;
esp_timer_handle_t s_grace_timer = nullptr;

std::atomic<bool> s_active{false};
std::atomic<bool> s_enabled{true};
std::atomic<bool> s_mix_airplay{true};
std::atomic<bool> s_mix_dlna{true};
std::atomic<bool> s_mix_spotify{true};
std::atomic<bool> s_mix_snap{true};
std::atomic<ArbOwner> s_owner{ArbOwner::Snapclient};
std::atomic<ArbState> s_state{ArbState::Snapclient};
ArbOwner s_last_non_snap = ArbOwner::Snapclient;
uint32_t s_grace_epoch = 0;

void log_heap(const char* action) {
  const size_t dram = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  const size_t psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  ESP_LOGI(TAG, "%s (state=%s enabled=%d dram=%u B psram=%u B)",
           action, arbitrator().stateName(), (int)s_enabled.load(std::memory_order_relaxed),
           (unsigned)dram, (unsigned)psram);
}

void on_grace_timer(void*) {
  uint32_t epoch = 0;
  if (s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    epoch = s_grace_epoch;
    xSemaphoreGive(s_mutex);
  }
  eventPost(EV_ARB_GRACE_EXPIRED, &epoch, sizeof(epoch));
}

void on_grace_expired_event(void*, esp_event_base_t, int32_t, void* event_data) {
  if (!s_active.load(std::memory_order_acquire) || !s_mutex) return;
  const uint32_t evt_epoch = event_data ? *static_cast<const uint32_t*>(event_data) : 0;

  ArbOwner prev = ArbOwner::Snapclient;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  if (s_state.load(std::memory_order_relaxed) != ArbState::GraceWait ||
      evt_epoch != s_grace_epoch) {
    xSemaphoreGive(s_mutex);
    return;
  }
  prev = s_last_non_snap;
  s_owner.store(ArbOwner::Snapclient, std::memory_order_release);
  s_state.store(ArbState::Snapclient, std::memory_order_release);
  xSemaphoreGive(s_mutex);

  if (prev == ArbOwner::AirPlay && s_hooks.stop_airplay_session) {
    s_hooks.stop_airplay_session();
  } else if (prev == ArbOwner::DLNA && s_hooks.stop_dlna_playback) {
    s_hooks.stop_dlna_playback();
  } else if (prev == ArbOwner::Spotify && s_hooks.stop_spotify_session) {
    s_hooks.stop_spotify_session();
  }

  if (s_hooks.restore_local_volume) {
    s_hooks.restore_local_volume();
  }
  if (s_engine) {
    s_engine->setPrefillConfig(geelen::AUDIO_PREFILL_MS, geelen::AUDIO_LOW_WATER_MS);
    if (!voiceFeedbackActive()) s_engine->flush();
  }

  log_heap("4s grace expired -> Snapclient");
  stateStreamMarkDirty();
}

bool isProtocolAllowed(ArbOwner o) {
  if (o == ArbOwner::Snapclient) return true;
  if (!s_enabled.load(std::memory_order_acquire)) return false;
  switch (o) {
    case ArbOwner::AirPlay:    return s_mix_airplay.load(std::memory_order_acquire);
    case ArbOwner::DLNA:       return s_mix_dlna.load(std::memory_order_acquire);
    case ArbOwner::Spotify:    return s_mix_spotify.load(std::memory_order_acquire);
    case ArbOwner::Snapclient: return true;
  }
  return false;
}

void stopSessionForOwner(ArbOwner owner) {
  if (owner == ArbOwner::AirPlay && s_hooks.stop_airplay_session) {
    s_hooks.stop_airplay_session();
  } else if (owner == ArbOwner::DLNA && s_hooks.stop_dlna_playback) {
    s_hooks.stop_dlna_playback();
  } else if (owner == ArbOwner::Spotify && s_hooks.stop_spotify_session) {
    s_hooks.stop_spotify_session();
  }
}

void applyPrefillForOwner(ArbOwner owner) {
  if (!s_engine) return;
  if (owner == ArbOwner::AirPlay) {
    s_engine->setPrefillConfig(kAirplayPrefillMs, kAirplayLowWaterMs);
  } else if (owner == ArbOwner::Spotify) {
    s_engine->setPrefillConfig(kSpotifyPrefillMs, kSpotifyLowWaterMs);
  } else {
    s_engine->setPrefillConfig(geelen::AUDIO_PREFILL_MS, geelen::AUDIO_LOW_WATER_MS);
  }
}

}  // namespace

void AudioArbitrator::init(geelen::AudioEngine* engine, ConfigManager* cfg,
                           const ArbHooks& hooks) {
  s_engine = engine;
  s_cfg = cfg;
  s_hooks = hooks;
  if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
  if (!s_grace_timer) {
    esp_timer_create_args_t targs{};
    targs.callback = &on_grace_timer;
    targs.name = "arb-grace";
    esp_timer_create(&targs, &s_grace_timer);
  }
  eventRegister(EV_ARB_GRACE_EXPIRED, &on_grace_expired_event, nullptr);

  const bool en = cfg ? cfg->getAutoSwitchEnabled() : true;
  s_enabled.store(en, std::memory_order_release);
  s_mix_airplay.store(cfg ? cfg->getArbMixAirPlay() : true, std::memory_order_release);
  s_mix_dlna.store(cfg ? cfg->getArbMixDlna() : true, std::memory_order_release);
  s_mix_spotify.store(cfg ? cfg->getArbMixSpotify() : true, std::memory_order_release);
  s_mix_snap.store(cfg ? cfg->getArbMixSnap() : true, std::memory_order_release);
  s_owner.store(ArbOwner::Snapclient, std::memory_order_release);
  s_state.store(ArbState::Snapclient, std::memory_order_release);
  s_last_non_snap = ArbOwner::Snapclient;
  s_grace_epoch = 0;
  s_active.store(true, std::memory_order_release);
  if (s_hooks.set_airplay_enabled) {
    s_hooks.set_airplay_enabled(en && s_mix_airplay.load(std::memory_order_acquire));
  }
  if (s_hooks.set_dlna_enabled) {
    s_hooks.set_dlna_enabled(en && s_mix_dlna.load(std::memory_order_acquire));
  }
  if (s_hooks.set_spotify_enabled) {
    s_hooks.set_spotify_enabled(en && s_mix_spotify.load(std::memory_order_acquire));
  }
  log_heap("arbitrator initialized");
}

bool AudioArbitrator::isActive() const {
  return s_active.load(std::memory_order_acquire);
}

void AudioArbitrator::setEnabled(bool en) {
  if (!s_active.load(std::memory_order_acquire) || !s_mutex) {
    s_enabled.store(en, std::memory_order_release);
    return;
  }

  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const bool prev_en = s_enabled.load(std::memory_order_relaxed);
  s_enabled.store(en, std::memory_order_release);
  if (prev_en == en) {
    xSemaphoreGive(s_mutex);
    return;
  }

  bool was_airplay = false;
  bool was_dlna = false;
  bool was_spotify = false;
  if (!en) {
    s_grace_epoch++;
    if (s_grace_timer) (void)esp_timer_stop(s_grace_timer);
    const ArbState st = s_state.load(std::memory_order_relaxed);
    was_airplay = (st == ArbState::AirPlay ||
                   (st == ArbState::GraceWait && s_last_non_snap == ArbOwner::AirPlay));
    was_dlna = (st == ArbState::DLNA ||
                (st == ArbState::GraceWait && s_last_non_snap == ArbOwner::DLNA));
    was_spotify = (st == ArbState::Spotify ||
                   (st == ArbState::GraceWait && s_last_non_snap == ArbOwner::Spotify));
    s_owner.store(ArbOwner::Snapclient, std::memory_order_release);
    s_state.store(ArbState::Snapclient, std::memory_order_release);
  }
  xSemaphoreGive(s_mutex);

  if (!en) {
    if (s_hooks.set_airplay_enabled) s_hooks.set_airplay_enabled(false);
    if (s_hooks.set_dlna_enabled) s_hooks.set_dlna_enabled(false);
    if (s_hooks.set_spotify_enabled) s_hooks.set_spotify_enabled(false);
    if (was_airplay && s_hooks.stop_airplay_session) s_hooks.stop_airplay_session();
    if (was_dlna && s_hooks.stop_dlna_playback) s_hooks.stop_dlna_playback();
    if (was_spotify && s_hooks.stop_spotify_session) s_hooks.stop_spotify_session();
    if (s_hooks.restore_local_volume) s_hooks.restore_local_volume();
    if (s_engine) {
      applyPrefillForOwner(ArbOwner::Snapclient);
      if (!voiceFeedbackActive()) s_engine->flush();
    }
    log_heap("auto-switch DISABLED -> Snapclient");
  } else {
    if (s_hooks.set_airplay_enabled) {
      s_hooks.set_airplay_enabled(s_mix_airplay.load(std::memory_order_acquire));
    }
    if (s_hooks.set_dlna_enabled) {
      s_hooks.set_dlna_enabled(s_mix_dlna.load(std::memory_order_acquire));
    }
    if (s_hooks.set_spotify_enabled) {
      s_hooks.set_spotify_enabled(s_mix_spotify.load(std::memory_order_acquire));
    }
    log_heap("auto-switch ENABLED");
  }

  stateStreamMarkDirty();
}

void AudioArbitrator::applyMixer(bool airplay, bool dlna, bool spotify, bool snapclient) {
  s_mix_airplay.store(airplay, std::memory_order_release);
  s_mix_dlna.store(dlna, std::memory_order_release);
  s_mix_spotify.store(spotify, std::memory_order_release);
  s_mix_snap.store(snapclient, std::memory_order_release);

  if (!s_active.load(std::memory_order_acquire) || !s_mutex) return;

  const bool en = s_enabled.load(std::memory_order_acquire);
  const bool eff_ap = en && airplay;
  const bool eff_dlna = en && dlna;
  const bool eff_spot = en && spotify;

  bool preempted = false;
  ArbOwner victim = ArbOwner::Snapclient;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const ArbState st = s_state.load(std::memory_order_relaxed);
  const bool block_ap = (!eff_ap && (st == ArbState::AirPlay || (st == ArbState::GraceWait && s_last_non_snap == ArbOwner::AirPlay)));
  const bool block_dlna = (!eff_dlna && (st == ArbState::DLNA || (st == ArbState::GraceWait && s_last_non_snap == ArbOwner::DLNA)));
  const bool block_spot = (!eff_spot && (st == ArbState::Spotify || (st == ArbState::GraceWait && s_last_non_snap == ArbOwner::Spotify)));
  if (block_ap || block_dlna || block_spot) {
    victim = (st == ArbState::GraceWait) ? s_last_non_snap : s_owner.load(std::memory_order_relaxed);
    s_grace_epoch++;
    if (s_grace_timer) (void)esp_timer_stop(s_grace_timer);
    s_owner.store(ArbOwner::Snapclient, std::memory_order_release);
    s_state.store(ArbState::Snapclient, std::memory_order_release);
    preempted = true;
  }
  xSemaphoreGive(s_mutex);

  if (s_hooks.set_airplay_enabled) s_hooks.set_airplay_enabled(eff_ap);
  if (s_hooks.set_dlna_enabled) s_hooks.set_dlna_enabled(eff_dlna);
  if (s_hooks.set_spotify_enabled) s_hooks.set_spotify_enabled(eff_spot);

  if (preempted) {
    stopSessionForOwner(victim);
    if (s_hooks.restore_local_volume) s_hooks.restore_local_volume();
    if (s_engine) {
      applyPrefillForOwner(ArbOwner::Snapclient);
      if (!voiceFeedbackActive()) s_engine->flush();
    }
  }
  ESP_LOGI(TAG, "mixer updated: ap=%d dlna=%d spot=%d (arb_en=%d state=%s)",
           (int)eff_ap, (int)eff_dlna, (int)eff_spot, (int)en, stateName());
  stateStreamMarkDirty();
}

bool AudioArbitrator::isEnabled() const {
  return s_enabled.load(std::memory_order_acquire);
}

bool AudioArbitrator::requestOwnership(ArbOwner requester) {
  if (!s_active.load(std::memory_order_acquire) || !s_mutex) return true;
  if (!isProtocolAllowed(requester)) {
    ESP_LOGW(TAG, "takeover rejected (disabled in auto-switch/mixer, requester=%u)", (unsigned)requester);
    return false;
  }

  xSemaphoreTake(s_mutex, portMAX_DELAY);
  if (!isProtocolAllowed(requester)) {
    xSemaphoreGive(s_mutex);
    return false;
  }

  s_grace_epoch++;
  if (s_grace_timer) (void)esp_timer_stop(s_grace_timer);

  const ArbState prev_state = s_state.load(std::memory_order_relaxed);
  if (prev_state == (ArbState)requester) {
    xSemaphoreGive(s_mutex);
    return true;
  }

  const bool stop_snap = (prev_state == ArbState::Snapclient);
  const bool stop_airplay =
      (requester != ArbOwner::AirPlay &&
       (prev_state == ArbState::AirPlay ||
        (prev_state == ArbState::GraceWait && s_last_non_snap == ArbOwner::AirPlay)));
  const bool stop_dlna =
      (requester != ArbOwner::DLNA &&
       (prev_state == ArbState::DLNA ||
        (prev_state == ArbState::GraceWait && s_last_non_snap == ArbOwner::DLNA)));
  const bool stop_spotify =
      (requester != ArbOwner::Spotify &&
       (prev_state == ArbState::Spotify ||
        (prev_state == ArbState::GraceWait && s_last_non_snap == ArbOwner::Spotify)));

  s_owner.store(requester, std::memory_order_release);
  s_state.store((ArbState)requester, std::memory_order_release);
  if (requester != ArbOwner::Snapclient) {
    s_last_non_snap = requester;
  }
  xSemaphoreGive(s_mutex);

  if (stop_snap && s_hooks.stop_snapclient) s_hooks.stop_snapclient();
  if (stop_airplay && s_hooks.stop_airplay_session) s_hooks.stop_airplay_session();
  if (stop_dlna && s_hooks.stop_dlna_playback) s_hooks.stop_dlna_playback();
  if (stop_spotify && s_hooks.stop_spotify_session) s_hooks.stop_spotify_session();
  if (stop_snap && requester != ArbOwner::Snapclient && s_hooks.restore_local_volume) {
    s_hooks.restore_local_volume();
  }

  if (s_engine) {
    if (!voiceFeedbackActive()) s_engine->flush();
    if (requester == ArbOwner::AirPlay) {
      s_engine->setPrefillConfig(kAirplayPrefillMs, kAirplayLowWaterMs);
    } else if (requester == ArbOwner::Spotify) {
      s_engine->setPrefillConfig(kSpotifyPrefillMs, kSpotifyLowWaterMs);
    } else {
      s_engine->setPrefillConfig(geelen::AUDIO_PREFILL_MS, geelen::AUDIO_LOW_WATER_MS);
    }
  }

  log_heap(requester == ArbOwner::AirPlay   ? "takeover -> AirPlay"
           : requester == ArbOwner::DLNA    ? "takeover -> DLNA"
           : requester == ArbOwner::Spotify ? "takeover -> Spotify"
                                            : "takeover -> Snapclient");
  stateStreamMarkDirty();
  return true;
}

void AudioArbitrator::releaseOwnership(ArbOwner releaser) {
  if (!s_active.load(std::memory_order_acquire) || !s_mutex) return;
  if (releaser == ArbOwner::Snapclient) return;

  xSemaphoreTake(s_mutex, portMAX_DELAY);
  if (s_state.load(std::memory_order_relaxed) != (ArbState)releaser) {
    xSemaphoreGive(s_mutex);
    return;
  }

  s_last_non_snap = releaser;
  s_state.store(ArbState::GraceWait, std::memory_order_release);
  s_grace_epoch++;
  if (s_grace_timer) {
    (void)esp_timer_stop(s_grace_timer);
    esp_timer_start_once(s_grace_timer, kGraceDurationUs);
  }
  xSemaphoreGive(s_mutex);

  if (s_engine && !voiceFeedbackActive()) s_engine->flush();
  log_heap(releaser == ArbOwner::AirPlay   ? "AirPlay stopped -> GraceWait (4s)"
           : releaser == ArbOwner::Spotify ? "Spotify stopped -> GraceWait (4s)"
                                           : "DLNA stopped -> GraceWait (4s)");
  stateStreamMarkDirty();
}

bool AudioArbitrator::canFeed(ArbOwner caller) const {
  if (!s_active.load(std::memory_order_acquire)) return true;
  return s_state.load(std::memory_order_acquire) == (ArbState)caller;
}

bool AudioArbitrator::isSnapclientPaused() const {
  if (!s_active.load(std::memory_order_acquire)) return false;
  return s_state.load(std::memory_order_acquire) != ArbState::Snapclient;
}

ArbOwner AudioArbitrator::currentOwner() const {
  return s_owner.load(std::memory_order_acquire);
}

ArbState AudioArbitrator::currentState() const {
  return s_state.load(std::memory_order_acquire);
}

const char* AudioArbitrator::stateName() const {
  switch (s_state.load(std::memory_order_acquire)) {
    case ArbState::Snapclient: return "snapclient";
    case ArbState::AirPlay:    return "airplay";
    case ArbState::DLNA:       return "dlna";
    case ArbState::Spotify:    return "spotify";
    case ArbState::GraceWait:  return "grace";
  }
  return "snapclient";
}

AudioArbitrator& arbitrator() {
  static AudioArbitrator s_instance;
  return s_instance;
}

}  // namespace geelen_idf

#endif  // CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32

// ESP-IDF Snapcast client implementation.
//
// Protocol handshake: after the TCP connect we immediately send a Hello
// (message_type::kHello = 5). The server replies with ServerSettings,
// StreamTags, CodecHeader and then starts pushing WireChunks every ~20 ms.
// Without the Hello, the server logs only "New connection from …" and the
// stream stays silent.

#include "idf_snapclient.h"

#include "snapcast_protocol.h"
#include "audio_engine.h"
#include "idf_audio_arbitrator.h"
#include "idf_voice_feedback.h"
#include "idf_identity.h"
#include "idf_volume.h"
#include "idf_config_manager.h"

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "lwip/tcp.h"

#include "cJSON.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace geelen_idf {

static const char* TAG = "Snap";

namespace {

Snapclient* s_snap_inst = nullptr;
ConfigManager* s_snap_cfg = nullptr;

portMUX_TYPE s_vol_mux = portMUX_INITIALIZER_UNLOCKED;
uint8_t s_push_pct = 100;
bool s_push_muted = false;
uint32_t s_push_seq = 0;
int64_t s_push_due_us = 0;
int64_t s_push_guard_until_us = 0;
TaskHandle_t s_vol_task = nullptr;

bool resolveHostIPv4(const char* host, uint16_t port, sockaddr_in* out) {
  if (!host || !host[0] || !out) return false;
  memset(out, 0, sizeof(*out));
  out->sin_family = AF_INET;
  out->sin_port = htons(port);
  in_addr_t ip = inet_addr(host);
  if (ip != INADDR_NONE) {
    out->sin_addr.s_addr = ip;
    return true;
  }
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  char port_str[8];
  snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
  if (getaddrinfo(host, port_str, &hints, &res) == 0 && res) {
    *out = *reinterpret_cast<sockaddr_in*>(res->ai_addr);
    freeaddrinfo(res);
    return true;
  }
  if (res) freeaddrinfo(res);
  return false;
}

bool sendTcpPayload(const char* host, uint16_t port, const char* data, size_t len) {
  sockaddr_in addr{};
  if (!resolveHostIPv4(host, port, &addr)) return false;

  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;

  timeval tv{};
  tv.tv_sec = 1;
  tv.tv_usec = 500000;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  bool ok = false;
  if (::connect(fd, (sockaddr*)&addr, sizeof(addr)) == 0) {
    size_t sent_total = 0;
    while (sent_total < len) {
      int n = ::send(fd, data + sent_total, len - sent_total, 0);
      if (n <= 0) break;
      sent_total += (size_t)n;
    }
    if (sent_total == len) {
      char rx[256];
      (void)::recv(fd, rx, sizeof(rx), 0);
      ok = true;
    }
  }
  shutdown(fd, SHUT_RDWR);
  close(fd);
  return ok;
}

bool pushClientVolumeRpc(const char* host, uint16_t stream_port, uint8_t pct, bool muted) {
  uint8_t mac[6] = {0};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char mac_str[18];
  snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

  char json[224];
  const int jlen = snprintf(
      json, sizeof(json),
      "{\"id\":1,\"jsonrpc\":\"2.0\",\"method\":\"Client.SetVolume\","
      "\"params\":{\"id\":\"%s\",\"volume\":{\"muted\":%s,\"percent\":%u}}}",
      mac_str, muted ? "true" : "false", (unsigned)pct);
  if (jlen <= 0 || (size_t)jlen >= sizeof(json)) return false;

  // 1) Try Snapserver raw TCP JSON-RPC port (stream_port + 1, default 1705).
  char tcp_msg[232];
  memcpy(tcp_msg, json, (size_t)jlen);
  tcp_msg[jlen] = '\r';
  tcp_msg[jlen + 1] = '\n';
  const uint16_t ctrl_port = (stream_port < 65535) ? (uint16_t)(stream_port + 1) : 1705;
  if (sendTcpPayload(host, ctrl_port, tcp_msg, (size_t)jlen + 2)) {
    ESP_LOGI(TAG, "Client.SetVolume -> %s:%u pct=%u muted=%d",
             host, (unsigned)ctrl_port, (unsigned)pct, (int)muted);
    return true;
  }

  // 2) Fallback: Snapserver HTTP JSON-RPC endpoint POST :1780/jsonrpc.
  char http_req[384];
  const int hlen = snprintf(
      http_req, sizeof(http_req),
      "POST /jsonrpc HTTP/1.1\r\n"
      "Host: %s:1780\r\n"
      "Content-Type: application/json\r\n"
      "Content-Length: %d\r\n"
      "Connection: close\r\n\r\n%s",
      host, jlen, json);
  if (hlen > 0 && (size_t)hlen < sizeof(http_req) &&
      sendTcpPayload(host, 1780, http_req, (size_t)hlen)) {
    ESP_LOGI(TAG, "Client.SetVolume HTTP -> %s:1780 pct=%u muted=%d",
             host, (unsigned)pct, (int)muted);
    return true;
  }

  ESP_LOGW(TAG, "Client.SetVolume failed (%s:%u / :1780)", host, (unsigned)ctrl_port);
  return false;
}

void snapVolTask(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    for (;;) {
      int64_t due = 0;
      uint8_t pct = 100;
      bool muted = false;
      uint32_t seq = 0;
      taskENTER_CRITICAL(&s_vol_mux);
      due = s_push_due_us;
      pct = s_push_pct;
      muted = s_push_muted;
      seq = s_push_seq;
      taskEXIT_CRITICAL(&s_vol_mux);

      const int64_t now = esp_timer_get_time();
      if (now < due) {
        int64_t rem_ms = (due - now + 999) / 1000;
        if (rem_ms > 90) rem_ms = 90;
        if (rem_ms < 10) rem_ms = 10;
        vTaskDelay(pdMS_TO_TICKS((uint32_t)rem_ms));
        continue;
      }

      if (s_snap_cfg && s_snap_inst && s_snap_inst->isConnected()) {
        char host[SNAPCAST_HOST_MAX] = {0};
        s_snap_cfg->getSnapcastHost(host, sizeof(host));
        const uint16_t port = s_snap_cfg->getSnapcastPort();
        if (host[0] != '\0') {
          (void)pushClientVolumeRpc(host, port, pct, muted);
        }
      }

      uint32_t cur_seq = 0;
      taskENTER_CRITICAL(&s_vol_mux);
      cur_seq = s_push_seq;
      taskEXIT_CRITICAL(&s_vol_mux);
      if (cur_seq == seq) break;
    }
  }
}

}  // namespace

void Snapclient::setEngine(geelen::AudioEngine* eng) {
  engine_ = eng;
  s_snap_inst = this;
}

void Snapclient::setConfig(ConfigManager* cfg) {
  cfg_ = cfg;
  s_snap_cfg = cfg;
}

bool snapclientIsConnected() {
  return s_snap_inst && s_snap_inst->isConnected();
}

void snapclientSetRemoteVolumePct(uint8_t pct, bool muted) {
  if (!s_snap_cfg || !s_snap_inst || !s_snap_inst->isConnected()) return;
  if (pct > 100) pct = 100;
  const int64_t now = esp_timer_get_time();
  taskENTER_CRITICAL(&s_vol_mux);
  s_push_pct = pct;
  s_push_muted = muted;
  s_push_seq++;
  s_push_due_us = now + 90000;
  s_push_guard_until_us = now + 500000;
  taskEXIT_CRITICAL(&s_vol_mux);

  if (!s_vol_task) {
#if CONFIG_IDF_TARGET_ESP32
    xTaskCreatePinnedToCoreWithCaps(snapVolTask, "snap-vol", 4096, nullptr, 4,
                                    &s_vol_task, 0, MALLOC_CAP_SPIRAM);
#else
    xTaskCreatePinnedToCore(snapVolTask, "snap-vol", 4096, nullptr, 4, &s_vol_task, 0);
#endif
  }
  if (s_vol_task) xTaskNotifyGive(s_vol_task);
}

bool Snapclient::connect(const char* host, uint16_t port) {
  disconnect();
  if (!host || host[0] == '\0') return false;

  sockaddr_in addr{};
  if (!resolveHostIPv4(host, port, &addr)) {
    ESP_LOGE(TAG, "Bad/unresolvable host: %s", host);
    return false;
  }

  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  sock_.store(fd, std::memory_order_release);

  // Larger receive buffer = can absorb a WiFi retransmit burst (~100 ms) without
  // the TCP window closing. LwIP's compile-time default `tcp rx win: 5760` is
  // only ~33 ms of 44.1 kHz stereo S16 audio; 32 KiB gives us ~186 ms of
  // slack, which matches the I2S DMA queue (16 × 512 frames = 185 ms).
  int rcvbuf = 32 * 1024;
  setsockopt(sock_, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
  // Nagle off: snapserver pushes 20 ms WireChunks at wall-clock cadence;
  // batching them delays each chunk by up to 200 ms which shows up as ring
  // buffer undershoot on the ESP32 side.
  int one = 1;
  setsockopt(sock_, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  setsockopt(sock_, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));

  // tick() uses BLOCKING recv() so the task sleeps between frames and LwIP
  // wakes it the instant bytes arrive (no 10 ms polling latency). The timeout
  // is just a safety net so the outer loop can notice an external
  // g_snap.disconnect() within ~1 s even if the server went radio-silent.
  timeval tv{};
  tv.tv_sec = 1;
  tv.tv_usec = 0;
  setsockopt(sock_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  tv.tv_sec = 5;
  setsockopt(sock_, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  if (::connect(sock_, (sockaddr*)&addr, sizeof(addr)) != 0) {
    ESP_LOGW(TAG, "Connect failed");
    disconnect();
    return false;
  }

  if (!sendHello()) {
    ESP_LOGW(TAG, "Hello send failed; dropping connection");
    disconnect();
    return false;
  }

  connected_ = true;
  ESP_LOGI(TAG, "Connected to snapserver %s:%u (Hello sent)", host,
           (unsigned)port);
  return true;
}

bool Snapclient::sendHello() {
  uint8_t mac[6] = {0};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char mac_str[18];
  std::snprintf(mac_str, sizeof(mac_str),
                "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2],
                mac[3], mac[4], mac[5]);

  char hostname[geelen_idf::HOSTNAME_MAX];
  if (!geelen_idf::identityCopyHostname(hostname, sizeof(hostname)) || !hostname[0]) {
    std::snprintf(hostname, sizeof(hostname), "geelen-audio");
  }

  uint8_t frame[384];
  const size_t n = geelen::buildSnapcastHelloFrame(
      frame, sizeof(frame),
      mac_str,
      hostname,      // HostName (snapweb display + identity)
      "Snapclient",  // ClientName (snapweb filters controls per client name)
      "0.1.0",       // Version
      "ESP-IDF",     // OS
      "xtensa",      // Arch
      1u);           // Instance
  if (n == 0) {
    ESP_LOGE(TAG, "buildSnapcastHelloFrame: scratch buffer too small");
    return false;
  }

  size_t sent_total = 0;
  while (sent_total < n) {
    const int sent = ::send(sock_, frame + sent_total, n - sent_total, 0);
    if (sent <= 0) {
      ESP_LOGW(TAG, "Hello send: errno=%d after %u/%u bytes", errno,
               (unsigned)sent_total, (unsigned)n);
      return false;
    }
    sent_total += (size_t)sent;
  }
  return true;
}

void Snapclient::disconnect() {
  const int fd = sock_.exchange(-1, std::memory_order_acq_rel);
  if (fd >= 0) {
    shutdown(fd, SHUT_RDWR);
    close(fd);
  }
  connected_.store(false, std::memory_order_release);
}

void Snapclient::requestDisconnect() {
  connected_.store(false, std::memory_order_release);
  const int fd = sock_.load(std::memory_order_acquire);
  if (fd >= 0) {
    shutdown(fd, SHUT_RDWR);
  }
}

// Parse a ServerSettings JSON payload and push volume/mute into the engine.
// Payload shape (from badaix/snapcast common/message/server_settings.hpp):
//   {"bufferMs":<int>,"latency":<int>,"muted":<bool>,"volume":<0..100>}
// `latency` and `bufferMs` are for the server's own lip-sync / drift-
// correction code path — we don't have a TimeProvider so we ignore them.
void Snapclient::applyCachedVolume() {
  if (!engine_) return;
  if (have_server_volume_) {
    volumeOnProtocolRemote(VolProto::Snapclient, last_volume_, last_muted_, true);
  } else {
    volumeOnProtocolSessionStart(VolProto::Snapclient, true);
  }
}

void Snapclient::applyServerSettings(const char* json, size_t len) {
  if (!engine_ || !json || len == 0) return;

  cJSON* root = cJSON_ParseWithLength(json, len);
  if (!root) {
    ESP_LOGW(TAG, "ServerSettings: JSON parse failed (len=%u)", (unsigned)len);
    return;
  }

  const cJSON* vol = cJSON_GetObjectItemCaseSensitive(root, "volume");
  const cJSON* mut = cJSON_GetObjectItemCaseSensitive(root, "muted");

  if (cJSON_IsNumber(vol)) {
    int v = vol->valueint;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    last_volume_ = (uint8_t)v;
  }
  if (cJSON_IsBool(mut)) {
    last_muted_ = cJSON_IsTrue(mut);
  }
  have_server_volume_ = true;

  const int64_t now = esp_timer_get_time();
  bool echo_suppressed = false;
  taskENTER_CRITICAL(&s_vol_mux);
  if (now < s_push_guard_until_us && (last_volume_ != s_push_pct || last_muted_ != s_push_muted)) {
    echo_suppressed = true;
  }
  taskEXIT_CRITICAL(&s_vol_mux);
  if (echo_suppressed) {
    cJSON_Delete(root);
    return;
  }

  const uint8_t effective = last_muted_ ? 0 : last_volume_;
  const bool is_active = (!arbitrator().isActive() || arbitrator().canFeed(ArbOwner::Snapclient));
  volumeOnProtocolRemote(VolProto::Snapclient, last_volume_, last_muted_, is_active);
  if (is_active) {
    ESP_LOGI(TAG, "ServerSettings applied: volume=%u muted=%d (effective=%u)",
             (unsigned)last_volume_, (int)last_muted_, (unsigned)effective);
  } else {
    ESP_LOGI(TAG, "ServerSettings cached while Snapclient paused: volume=%u muted=%d",
             (unsigned)last_volume_, (int)last_muted_);
  }

  cJSON_Delete(root);
}

// Drain one Snapcast frame from the socket per call:
//  1. Block on recv() for up to 26 bytes of base header. BLOCKING is the
//     point — at WiFi/LwIP level the socket is woken the moment bytes
//     arrive, so we never lag behind WireChunk delivery. If SO_RCVTIMEO
//     fires (server radio-silent), we return empty-handed and the caller
//     loops back.
//  2. Based on `type`, consume the payload:
//       - WireChunk (2)       → stream through feedPCM with TS prefix skip.
//       - ServerSettings (3)  → read full JSON payload, extract volume /
//                               muted, push to the AudioEngine.
//       - anything else       → drain the bytes and discard, so the stream
//                               stays framed (CodecHeader, StreamTags, Time,
//                               etc. — we'll wire them up later if needed).
//  3. For WireChunk, strip the 8-byte tv timestamp at the start of the
//     payload and feed the rest to the audio engine. We track `ts_consumed`
//     across recvs so a TCP-split frame is still fed correctly.
void Snapclient::tick() {
  if (!connected_ || sock_ < 0) return;
  if (!engine_) return;

  uint8_t hdr[geelen::SNAPCAST_BASE_HEADER_SIZE];
  size_t have = 0;
  while (have < sizeof(hdr)) {
    const int n = recv(sock_, hdr + have, sizeof(hdr) - have, 0);
    if (n == 0) { disconnect(); return; }  // peer closed
    if (n < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        // SO_RCVTIMEO fired mid-header. If we already have some bytes, stay
        // put and keep reading — otherwise return so the outer loop can
        // notice disconnect() requests from the UI/config path.
        if (have == 0) return;
        continue;
      }
      // EBADF / ECONNRESET / ... — the caller disconnected us, or the peer
      // reset the connection. Tear down cleanly.
      disconnect();
      return;
    }
    have += (size_t)n;
  }

  uint16_t type = 0;
  uint32_t payload_size = 0;
  if (!geelen::parseSnapcastBaseHeader(hdr, sizeof(hdr), type, payload_size)) {
    ESP_LOGW(TAG, "Bad base header; dropping connection");
    disconnect();
    return;
  }

  // ServerSettings gets the full payload accumulated in buf_ so cJSON has a
  // contiguous blob to parse. Typical size is <200 bytes (one recv). If it
  // ever exceeds our 2 KiB buffer, we fall through to drain-and-discard
  // instead of half-parsing it.
  if (type == geelen::SNAPCAST_MSG_SERVER_SETTINGS &&
      payload_size >= 4u &&
      payload_size <= (uint32_t)READ_BUF_SIZE) {
    size_t got = 0;
    while (got < payload_size) {
      const int n = recv(sock_, buf_ + got, payload_size - got, 0);
      if (n == 0) { disconnect(); return; }
      if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
        disconnect();
        return;
      }
      got += (size_t)n;
    }
    // JsonMessage payload layout: u32 json_len (LE) + json_len bytes.
    const uint32_t json_len = (uint32_t)buf_[0] |
                              ((uint32_t)buf_[1] << 8) |
                              ((uint32_t)buf_[2] << 16) |
                              ((uint32_t)buf_[3] << 24);
    if (json_len + 4u <= got) {
      applyServerSettings(reinterpret_cast<const char*>(buf_ + 4),
                          (size_t)json_len);
    }
    return;
  }

  uint32_t remaining = payload_size;
  size_t ts_consumed = 0;  // only meaningful for WireChunk
  while (remaining > 0) {
    const size_t want = remaining > READ_BUF_SIZE ? READ_BUF_SIZE : remaining;
    const int n = recv(sock_, buf_, want, 0);
    if (n <= 0) { disconnect(); return; }
    remaining -= (uint32_t)n;

    if (type != geelen::SNAPCAST_MSG_WIRE_CHUNK) continue;

    // Skip past the 8-byte tv (sec, usec) prefix that heads every
    // WireChunk payload. `ts_consumed` accumulates across split recvs.
    size_t off = 0;
    if (ts_consumed < geelen::SNAPCAST_WIRE_CHUNK_TS_SIZE) {
      const size_t ts_left =
          geelen::SNAPCAST_WIRE_CHUNK_TS_SIZE - ts_consumed;
      if ((size_t)n <= ts_left) {
        ts_consumed += (size_t)n;
        continue;
      }
      off = ts_left;
      ts_consumed = geelen::SNAPCAST_WIRE_CHUNK_TS_SIZE;
    }
    // Single source of truth for "voice prompt owns the ring": gate on it so
    // WireChunks don't splice into the middle of "Snapcast mode" / mode-clip,
    // and check the audio arbitrator so a preempted Snapclient never writes
    // trailing PCM into AirPlay/DLNA's ring buffer.
    if (!geelen_idf::voiceFeedbackActive() &&
        arbitrator().canFeed(ArbOwner::Snapclient)) {
      engine_->feedPCM(buf_ + off, (size_t)n - off);
    }
  }
}

}  // namespace geelen_idf

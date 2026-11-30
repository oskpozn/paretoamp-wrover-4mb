# Pareto Amp — Implementation Changes (AirPlay 1, In-Place Auto-Switch, ESP32-S3 16 MB & ESP32-WROVER 4 MB)

This document summarizes all source, configuration, partition, Web UI, and build changes made in `pareto-amp/` to support:
- Standalone **AirPlay 1 (RAOP)** mode (`AudioSource::AirPlay`, ordinal `5`).
- Unified **in-place Auto-Switching** in `Network` (`Snapclient`) mode across **Snapclient ↔ AirPlay 1 ↔ DLNA** with an **8-second grace timer** (`EV_ARB_GRACE_EXPIRED`), live **`/api/autoswitch`** toggle, NVS persistence (`auto_sw`), and Web UI toggle/status pill.
- Both **ESP32-S3-N16R8 (16 MB Flash / 8 MB Octal PSRAM)** (`amped-esp32s3-idf`) and **ESP32-WROVER (4 MB Flash / 4 MB PSRAM)** (`amped-esp32-idf`).

---

## 1. AirPlay 1 (`components/raop/` + Bridge)

- **`pareto-amp/components/raop/`** *(new vendored & adapted component)*:
  - Integrated the ESP-IDF RAOP AirPlay 1 receiver (`raop.c`, `rtp.c`, `util.c`, `dmap_parser.c`) and open-source ALAC decoder (`components/raop/alac/`).
  - Adapted headers/APIs for **ESP-IDF 5.5.2** and **mbedTLS 3.x**, enabled **Xtensa little-endian** handling in `EndianPortable.c`, enabled `components/raop/CMakeLists.txt` for both `esp32s3` and `esp32`, and added `RAOP_STOP` emission in `raop.c` on unexpected RTSP socket closure while `ctx->rtp != NULL`.
  - Task stacks (`raop-rtsp` 8 KiB, `raop-rtp` 6 KiB, `raop-dacp` 3 KiB) remain in internal DRAM (`xTaskCreatePinnedToCore`), while the RTP reorder buffer (`s_rtp_backing`) and PCM staging ring (`s_stage`) are allocated once in PSRAM (`MALLOC_CAP_SPIRAM`).
- **`pareto-amp/src/idf_airplay.h` & `pareto-amp/src/idf_airplay.cpp`** *(new)*:
  - Defined `HAL_HAS_AIRPLAY 1` for `CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32`.
  - Advertises `_raop._tcp` on port `5000` using `<STA-MAC>@<hostname>`.
  - Pins `airplay_task` to Core 1 at priority `5` with a `6144`-byte internal DRAM stack.
  - Configures AirPlay `AudioEngine` latency parameters to `240 ms` prefill / `40 ms` low-water (`kAirplayPrefillMs = 240`, `kAirplayLowWaterMs = 40`) to stay cleanly above the `~185 ms` (`16 × 512` frames) I2S DMA queue while enforcing NTP/RTP `playtime_ms` sync gating.
  - Enforces at least `1` FreeRTOS tick (`>= 10 ms` at `CONFIG_FREERTOS_HZ=100`) in `airplay_task` `vTaskDelay()` calls (`ticks > 0 ? ticks : 1`) so Core 1 is never busy-spun at `vTaskDelay(0)` (preventing Web UI SSE starvation).
  - Maps `RAOP_VOLUME` (`<= -144.0 dB` mute, `-30.0..0.0 dB` scale) to `AudioEngine` / hardware DAC volume and flushes `AudioEngine` on `RAOP_FLUSH` / `RAOP_STOP`.
  - Exposes `airplaySetEnabled(bool)` and `airplayStopSession()` for live enable/disable (`_raop._tcp` mDNS withdrawal) and in-place preemption.

---

## 2. In-Place Audio Arbitrator & Source Integration

- **`pareto-amp/src/idf_audio_arbitrator.h` & `pareto-amp/src/idf_audio_arbitrator.cpp`** *(new)*:
  - Mutex-guarded state machine (`ArbState::Snapclient`, `AirPlay`, `DLNA`, `GraceWait`) enabled for `CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32`.
  - Handles in-place ownership takeover without rebooting, an **8-second `esp_timer` grace period** (`kGraceDurationUs = 8000000ULL`) before returning to `Snapclient` (restoring `AUDIO_PREFILL_MS = 750` / `AUDIO_LOW_WATER_MS = 150`), and live `setEnabled(bool)` disable/enable.
- **`pareto-amp/src/idf_events.h` & `pareto-amp/src/idf_supervisor.cpp`**:
  - Added `EV_ARB_GRACE_EXPIRED` to `geelen_event_id_t` and `kEventNames[]`.
- **`pareto-amp/include/audio_engine.h` & `pareto-amp/src/audio_engine.cpp`**:
  - Preserved Snapclient defaults `AUDIO_PREFILL_MS = 750`, `AUDIO_LOW_WATER_MS = 150`.
  - Added `AudioEngine::setPrefillConfig(uint32_t prefill_ms, uint32_t low_water_ms)` and synchronous `AudioEngine::flush()`.
- **`pareto-amp/src/idf_snapclient.h` & `pareto-amp/src/idf_snapclient.cpp`**:
  - Preserved `SO_KEEPALIVE`, `shutdown(..., SHUT_RDWR)` before `close()`, and `EAGAIN`/`EWOULDBLOCK` handling.
  - Added atomic `connected_` / `sock_`, `Snapclient::requestDisconnect()` (cross-task `shutdown(fd, SHUT_RDWR)` so the `snap` task closes its own socket after waking from `recv()`), and `arbitrator().canFeed(ArbOwner::Snapclient)` gating in `Snapclient::tick()`.
- **`pareto-amp/src/idf_dlna.h`, `pareto-amp/src/idf_dlna.cpp`, `pareto-amp/src/idf_mp3_streamer.h`, `pareto-amp/src/idf_mp3_streamer.cpp`**:
  - Wired `arbitrator().requestOwnership(ArbOwner::DLNA)` on SOAP `Play`, `releaseOwnership(ArbOwner::DLNA)` on SOAP `Stop`/stream end, `can_feed_cb_` gating in `mp3::Streamer`, and `dlna::stopPlayback()` for preemption / auto-switch disable.
  - Raised `"dlna-ssdp"` stack (`8192` B internal DRAM) and cleaned up a redundant `http://` check in `mp3::Streamer` `Resume`.
- **`pareto-amp/src/idf_main.cpp` & `pareto-amp/src/CMakeLists.txt`**:
  - Added `idf_audio_arbitrator.cpp` to `CMakeLists.txt`.
  - In `AudioSource::Network` (`#if HAL_HAS_AIRPLAY`), initialized `arbitrator()`, auto-started `dlna::start(...)` when `dlna_on` or `auto_switch_enabled`, started background `airplayStart(...)`, wired `requestDisconnect()` + 3-second reconnect cooldown in the `snap` task, and added the `AudioSource::AirPlay` boot branch.
  - Set `raop*` / `airplay` UART log levels to `ESP_LOG_INFO`.

---

## 3. Configuration, HTTP API, SSE & Web UI

- **`pareto-amp/src/idf_config_manager.h` & `pareto-amp/src/idf_config_manager.cpp`**:
  - Added `AudioSource::AirPlay` (`5`) NVS persistence and `auto_switch_enabled` (`NVS_KEY_AUTO_SW = "auto_sw"`, default `true`) in the `D_NET` NVS save/load domain.
- **`pareto-amp/src/idf_mode_manager.h`, `pareto-amp/src/idf_voice_feedback.cpp`, `pareto-amp/src/idf_http_server.cpp`, `pareto-amp/test/test_native/test_native.cpp`**:
  - Updated mode names/ordinals/fallback handling for `AudioSource::AirPlay = 5`.
- **`pareto-amp/src/idf_api.cpp`**:
  - Exposed `"supports_airplay"`, `"auto_switch"`, and `"active_owner"` in `buildStateJson()` (`/api/state` and SSE state stream).
  - Registered `POST /api/autoswitch` (`{"enabled": true|false}`) to persist NVS, apply `arbitrator().setEnabled(enabled)` live without rebooting, and start DLNA SSDP if newly enabled in `Network` mode.
- **`pareto-amp/src/idf_state_stream.cpp`**:
  - Raised `"state-bc"` priority from `4` to `6` on Core 1 so `/api/state/stream` SSE snapshots/diffs remain responsive under active audio streaming.
- **`pareto-amp/web/api.js`, `pareto-amp/web/icons.js`, `pareto-amp/web/pages/mode.js`, `pareto-amp/web/pages/overview.js`**:
  - Added standalone `AirPlay 1` mode card + icon, `api.setAutoSwitch(enabled)`, live Auto-Switch toggles, and `active_owner` status pills in `overview.js` and `mode.js`.

---

## 4. Board Pinouts, Partitions, Preserved Fixes & `sdkconfig`

- **`pareto-amp/include/snapcast_protocol.h`**: Kept `SNAPCAST_WIRE_CHUNK_TS_SIZE = 12` (prevents 50 Hz digital hum).
- **`pareto-amp/src/hal/boards/amped_s3.h`**: Verified ESP32-S3-N16R8 I2S (`BCK=6`, `WS=4`, `DATA=5`), `AMP_EN=7`, `WS2812=9`, and EC11 (`A=12`, `B=13`, `SW=14`); kept strapping (`0,3,45,46`), USB (`19,20`), and Octal PSRAM (`35,36,37`) GPIOs unused.
- **`pareto-amp/src/hal/boards/amped_wrover.h` & `pareto-amp/src/idf_encoder.cpp`**: Kept `HAL_HAS_ENCODER 1` (`A=32`, `B=33`, `SW=14`), removed duplicate `HAL_HAS_ENCODER 0` override, and kept `GPIO_PULLUP_ENABLE` + `MALLOC_CAP_INTERNAL` encoder stack.
- **`pareto-amp/partitions_s3_16mb.csv` & `pareto-amp/partitions_4mb.csv`**:
  - `partitions_s3_16mb.csv`: `nvs` (`0x9000`, `24K`), `otadata` (`0xf000`, `8K`), `phy_init` (`0x11000`, `4K`), `ota_0` (`0x20000`, `4M`), `ota_1` (`0x420000`, `4M`), `spiffs` (`0x820000`, `3M`).
  - `partitions_4mb.csv`: `nvs` (`0x9000`, `24K`), `phy_init` (`0xf000`, `4K`), `factory` (`0x10000`, `3.125M`), `spiffs` (`0x330000`, `832K`).
- **`pareto-amp/platformio.ini`**:
  - `[env:amped-esp32s3-idf]`: `board_build.flash_size = 16MB`, `board_upload.flash_size = 16MB`, `partitions_s3_16mb.csv`, `-Os` in `sdkconfig.amped-esp32s3-idf`.
  - `[env:amped-esp32-idf]`: `board_build.flash_size = 4MB`, `board_upload.flash_size = 4MB`, `partitions_4mb.csv`, `upload_speed = 115200`.
- **`pareto-amp/sdkconfig.amped-esp32s3-idf`, `pareto-amp/sdkconfig.amped-esp32-idf`, `pareto-amp/sdkconfig.defaults`, `pareto-amp/dependencies.lock`**:
  - S3: `16MB` flash, `CONFIG_SPIRAM_MODE_OCT=y`, `CONFIG_COMPILER_OPTIMIZATION_SIZE=y` (`-Os` Windows GCC ICE workaround), `CONFIG_LWIP_MAX_SOCKETS=24`, `CONFIG_LWIP_TCP_WND_DEFAULT=32768`, `CONFIG_LWIP_TCP_RECVMBOX_SIZE=32`, `CONFIG_LWIP_TCPIP_RECVMBOX_SIZE=64`, `CONFIG_LWIP_UDP_RECVMBOX_SIZE=32`, `CONFIG_LWIP_SO_REUSE=y`, `CONFIG_MBEDTLS_HARDWARE_AES=y`.
  - WROVER 4 MB: `4MB` flash, `partitions_4mb.csv`, `CONFIG_SPIRAM_TYPE_AUTO=y`, `CONFIG_LWIP_MAX_SOCKETS=24`, `CONFIG_LWIP_UDP_RECVMBOX_SIZE=32`, `CONFIG_LWIP_TCP_WND_DEFAULT=32768`, `CONFIG_LWIP_TCP_RECVMBOX_SIZE=32`, `CONFIG_LWIP_SO_REUSE=y`, `CONFIG_MBEDTLS_HARDWARE_AES=y`.

---

## 5. Pre-Built Standalone Factory Binaries (`pareto-amp/dist/`)

| File | Target | Flash Size | Size (Bytes) | SHA-256 |
| --- | --- | --- | --- | --- |
| `S3-Autoswitch-DLNA-Airplay-working.bin` | ESP32-S3-N16R8 | 16 MB | `11,665,408` | `E874F7238898928CDCED39923429A6633159F5C3CFEC1F74387C674B70D35293` |
| `Wrover-4mb-Autoswitch-DLNA-Airplay-working.bin` | ESP32-WROVER | 4 MB | `4,194,304` | `D0EADD0F1C39367966E28BF888974338E96CB844468915966F315A0C09B0D81D` |

*(Both merged factory binaries flash at offset `0x0`.)*

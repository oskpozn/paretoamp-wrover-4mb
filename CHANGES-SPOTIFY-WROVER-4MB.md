# Pareto Amp (ESP32-WROVER 4 MB) — Spotify Connect (`cspot`), AirPlay 1 & Auto-Switch Notes

This document summarizes all firmware, component, memory, partition, and Web UI changes for the **ESP32-WROVER (4 MB Flash / 4 MB PSRAM)** target (`amped-esp32-idf`) in `pareto-amp/`.

---

## 1. Components & Solutions Adapted from `sle118/squeezelite-esp32`

- **AirPlay 1 (`pareto-amp/components/raop/`):**
  - Vendored RAOP + ALAC receiver adapted for ESP-IDF 5.5.2 and mbedTLS 3.x (`EndianPortable.c` Xtensa little-endian support, clean `RAOP_STOP` on RTSP close).
  - Under `#if CONFIG_IDF_TARGET_ESP32`, `raop-rtsp` (`raop.c`) and `raop-rtp` (`rtp.c`) task stacks are placed in PSRAM via `xTaskCreatePinnedToCoreWithCaps(..., MALLOC_CAP_SPIRAM)` and freed cleanly with `vTaskDeleteWithCaps(...)`.
- **Spotify Connect (`pareto-amp/components/spotify/`):**
  - Decoupled `cspot`, `bell`, `nanopb`, and bundled `tremor` from squeezelite-specific hooks using [cspot_sink.h](pareto-amp/components/spotify/cspot_sink.h), [cspot_private.h](pareto-amp/components/spotify/cspot_private.h), and standalone [Shim.cpp](pareto-amp/components/spotify/Shim.cpp).
  - `AccessKeyFetcher.cpp`: uses `https://login5.spotify.com/v3/login` (`LoginRequest_stored_credential_tag`, `LOGIN5_CLIENT_ID = "65b708073fc0480ea92a077233ca87bd"`).
  - `TrackQueue.cpp`: bounds-checks `cJSON` `"cdnurl"` responses under `BELL_ONLY_CJSON`.
  - `MercurySession.cpp`: raised `mercury_dispatcher` stack to `8 * 1024` bytes and made reconnect backoff interruptible (`100 ms` steps checking `isRunning`) so session disconnect/preemption returns immediately.
  - `TrackPlayer.cpp`: lowered `cspot_player` priority offset from `5` (`10`) to `2` (`7`, below `httpd` priority `10`) so Web UI requests stay responsive during Spotify connects and Vorbis playback.
  - `BellTask.h`: checks both `xStack` (`MALLOC_CAP_SPIRAM`) and `xTaskBuffer` (`MALLOC_CAP_INTERNAL`) before `xTaskCreateStaticPinnedToCore`, and reduced task cleanup timer delay from `5000 ms` to `500 ms`.
  - `TLSSocket.cpp`: logs `errno` and throws `std::runtime_error("mbedtls_net_connect failed")` immediately when `mbedtls_net_connect` fails instead of falling through to `mbedtls_ssl_setup`/`handshake`.

---

## 2. ESP32-WROVER 4 MB Memory, Flash & Network Fixes

- **4 MB Flash Partition & Build (`pareto-amp/partitions_4mb.csv`, `pareto-amp/platformio.ini`):**
  - `default_envs = amped-esp32-idf`, `board_build.flash_size = 4MB`, `board_upload.flash_size = 4MB`, `upload_speed = 115200`.
  - Partition layout (`partitions_4mb.csv`): `nvs` (`0x9000`, `24K`), `phy_init` (`0xf000`, `4K`), `factory` (`0x10000`, `3.125M`), `spiffs` (`0x330000`, `832K`).
  - Removed the 8 `data/audio/*.mp3` voice prompt files so the SPIFFS web partition fits comfortably inside `832 KB` and PSRAM remains available for audio/TLS buffers.
- **Reclaim Unused Bluetooth DRAM (`pareto-amp/src/idf_main.cpp`):**
  - When `g_cfg.getAudioSource() != AudioSource::Bluetooth`, calls `esp_bt_mem_release(ESP_BT_MODE_BTDM)` early in `app_main()`, increasing boot free internal DRAM from `24,755 B` to **`93,343 B`** while keeping Bluetooth mode working via normal reboot-on-mode-change.
- **Keep DLNA Separate from Auto-Switch on WROVER (`pareto-amp/src/idf_main.cpp`, `pareto-amp/src/idf_api.cpp`):**
  - Gated `auto_dlna` off on `CONFIG_IDF_TARGET_ESP32` and ensured `AudioSource::Dlna` starts `dlna::start(...)` when DLNA mode is explicitly selected via Web UI.
- **PSRAM Stack Offloads & DRAM Allocation Safety:**
  - Moved non-flash-writing task stacks to `MALLOC_CAP_SPIRAM` under `CONFIG_IDF_TARGET_ESP32`: `dlna-ssdp` (`idf_dlna.cpp`), `dlna-mp3` (`idf_mp3_streamer.cpp`), `airplay` (`idf_airplay.cpp`), `raop-rtsp` (`raop.c`), and `raop-rtp` (`rtp.c`).
  - Fixed `idf_encoder.cpp` (`MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT`) so the encoder task never allocates an internal DRAM stack without 8-bit capability or in PSRAM.
- **`sdkconfig.amped-esp32-idf`:**
  - `4MB` flash, `CONFIG_SPIRAM_TYPE_AUTO=y`, `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096`, `CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER=y`, `CONFIG_BT_ALLOCATION_FROM_SPIRAM_FIRST=y`, `CONFIG_FREERTOS_PLACE_FUNCTIONS_INTO_FLASH=y`, `CONFIG_COMPILER_OPTIMIZATION_SIZE=y` (`-Os`), `CONFIG_COMPILER_CXX_EXCEPTIONS=y`, `CONFIG_MDNS_MAX_SERVICES=6`, `CONFIG_LWIP_MAX_SOCKETS=32`, `CONFIG_LWIP_MAX_ACTIVE_TCP=24`, `CONFIG_LWIP_TCP_MSL=15000`, `CONFIG_LWIP_TCP_WND_DEFAULT=16384`, `CONFIG_LWIP_TCP_RECVMBOX_SIZE=32`, `CONFIG_LWIP_TCPIP_RECVMBOX_SIZE=64`, `CONFIG_LWIP_UDP_RECVMBOX_SIZE=32`.

---

## 3. Web UI Updates & Output Image

- [pareto-amp/web/app.js](pareto-amp/web/app.js): Browser tab `<title>` (`document.title`) and sidebar brand label (`shell__brand-text`) dynamically track the device's Friendly Name (`device_name`) via `/api/state/stream`.
- [pareto-amp/web/pages/mode.js](pareto-amp/web/pages/mode.js): Snapcast Auto-switch heading displays `"Auto-switch (AirPlay 1 & Spotify)"`, plus standalone `AirPlay 1` and `Spotify Connect` mode cards.
- [pareto-amp/web/pages/overview.js](pareto-amp/web/pages/overview.js): Snapcast Auto-switch toggle label displays `"Auto-switch from Snapclient to AirPlay or Spotify"`, and Bluetooth pairing button tracks `bt.up` so it shows `"Starting Bluetooth sink…"` until `A2dpSink::begin()` finishes.
- Verified flashed on `COM4` (`ESP32-D0WD-V3`, `192.168.0.113`) and a second WROVER board (`ESP32-D0WDQ6` rev `v1.0`, MAC `b4:e6:2d:8d:28:f5` in `Geelen-Audio` captive onboarding AP mode), and exported standalone 4 MB factory image (excluded from `pareto-amp/` by `.gitignore`, published in `firmware/`): `Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin` (`4,194,304` bytes, SHA-256 `DB9B970D4DF11956E7C9ABE9903B21B5BCF754A99BB49DCFEFB6011E369F3709`).
- Fixed Bluetooth & Spotify/Auto-Switch stability (`COM4`): moved `cspot_player`, `CSpotTrackQueue`, and `mercury_dispatcher` onto **Core 0** (leaving Core 1 uncontended for `audio_task` and `httpd`), kept `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096` so `cspot` large buffers stay in PSRAM while `WIFI_DYNAMIC_TX_BUFFER` + `BT_ALLOCATION_FROM_SPIRAM_FIRST` preserve `54.7 KiB` pre-init / `28.4 KiB` post-init internal DRAM for Bluetooth, isolated DLNA/Spotify handlers from `Bluetooth` mode, moved A2DP resampler buffers & `6144 B` `a2dp_pump` stack to PSRAM, raised `scheduleRestart()` stack to `4096 B`, and optimized `AudioEngine` ring `memcpy` + `O2` stage-outer EQ loop (`dma_wait` = `81%`).

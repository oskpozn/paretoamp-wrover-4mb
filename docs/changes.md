# Changelog — ESP32-WROVER 4 MB (`oskpozn/paretoamp-wrover-4mb`)

Consolidated release and implementation history for the **ESP32-WROVER (4 MB Flash / 4 MB PSRAM)** port (`amped-esp32-idf`), merged from `CHANGES-AUTOSWITCH-DLNA-AIRPLAY.md` and `CHANGES-SPOTIFY-WROVER-4MB.md`.

---

## `v0.2.2-wrover4mb` *(Newest)* — Volume Behavior, Protocol Sliders, Arbitrator Mixer, `[Audio] 1s log` & LED Card Cleanup

- [`firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin`](../firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin) (`4,194,304` bytes, SHA-256 `2BB4D645FF3BC7C4ED4CDF57AFB8DA834CFD89359562FFE57BC0366EF25C4644`) — flash at offset `0x0` (`--baud 115200`).
- **Snapclient → Snapserver `Client.SetVolume` Sync (`idf_snapclient.{h,cpp}`, `idf_volume.cpp`):** Changing volume locally via Web UI or EC11 encoder (either `Snapclient` active in `Software` mode or the `Snapclient` protocol slider) debounces (`90 ms`) and pushes `Client.SetVolume` JSON-RPC (`stream_port + 1`, with HTTP `POST :1780/jsonrpc` fallback) to Snapserver using a PSRAM-stacked Core 0 `"snap-vol"` task, while preserving a `500 ms` `ServerSettings` echo guard.
- **Optional Snapserver IP, Blank-Password Retain & Live Status (`idf_api.cpp`, `idf_main.cpp`, `idf_snapclient.cpp`, `idf_wifi_manager.cpp`, `idf_http_server.cpp`, `web/pages/{mode,overview,wifi}.js`):** Snapserver host is now optional in **Wi-Fi**, **Onboarding (`/setup`)**, and **Mode → Snapcast**; `WifiManager::probeCredentials` retains the saved STA password when left blank on the active SSID; fixed `extern "C"` linkage on `on_snapcast_config_changed()` + `g_snap_cfg_dirty` + `handle_post_snapcast` UAF so clearing or changing the Snapserver IP disconnects/reconnects immediately without reboot; and **Mode → Snapcast** / **Overview** show live `"No server detected"` vs `"Server connected"` status.
- **Hide Status LED Segment (`src/hal/boards/amped_wrover.h`):** Set `HAL_HAS_WS2812=0` (`led.present=false`), hiding the unused Status LED card on **Overview** and reclaiming flash/RMT resources (`factory` image `2,187,971` bytes).
- **`AudioArbitrator` Mixer (`idf_audio_arbitrator.*`, `idf_config_manager.*`, `idf_api.cpp`, `idf_main.cpp`, `web/components/mixer.js`, `web/pages/overview.js`, `web/pages/mode.js`):** Added per-protocol mixer toggles (`AirPlay 1`, `DLNA`, `Spotify`) under Auto-Switch in **Overview** and **Mode** (`POST /api/autoswitch` `{ mixer }`), backed by PSRAM-stacked `dlna-ssdp` (`8192 B`) and lazy `dlna-mp3` loading (`~122 KB` free internal DRAM / `3.79 MB` free PSRAM at boot in `Network` mode). Also fixed `setEnabled(false)` to abort active AirPlay 1 sessions and added `restore_local_volume` hook on Snapclient restoration.
- **Encoder & Master Volume Behavior (`idf_volume.{h,cpp}`, `audio_engine.*`, `components/spotify/Shim.cpp`, `idf_encoder.cpp`, `web/pages/audio.js`):** Added selectable **Software (Synced)** vs **Hardware (Master)** volume modes (`POST /api/volume/settings`, NVS `vol_mode`), `AudioEngine::setSoftVolume`, `cspot_set_volume` pushback, and `±3%` EC11 rotary detent integration via `volumeOnEncoderLive` / `volumeCommitMasterGanged`.
- **Protocol Volumes & Initial Levels (`idf_api.cpp`, `idf_airplay.*`, `idf_spotify.*`, `idf_dlna.cpp`, `idf_snapclient.cpp`, `web/pages/audio.js`):** Added live protocol sliders (`Snapclient`, `AirPlay`, `Spotify Connect`, `DLNA` via `POST /api/volume/protocol`) and NVS-persisted initial levels (`Inherit Master` or `0–100%` on session start).
- **UI-Switchable `[Audio] 1s log` (`audio_engine.*`, `idf_config_manager.*`, `idf_api.cpp`, `web/pages/logs.js`):** Periodic `[Audio]` stats logging defaults **OFF** (`audio_log` in NVS) and toggles live from **Logs** (`POST /api/audio-stats-log`), omitting S3-specific heartbeat LED text.
- **Verified on Hardware (`COM4` ESP32-D0WD-V3 & `COM11` ESP32-D0WDQ6 rev v1.0):** Clean boots (`App version: 0.2.2-wrover4mb`, `led: no WS2812 on this build`) and `200 OK` across `/api/state`, `/api/audio-stats-log`, `/api/volume/settings`, `/api/volume/protocol`, `/api/autoswitch`, and Web UI SPA pages on `COM4`.

---

## `v0.2.1.1-wrover4mb-spotify` — Spotify Connect Fixes, `4 s` Grace & Captive Portal Onboarding

- [`firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin`](../firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin) (`4,194,304` bytes, SHA-256 `16573905B79CB8BA5E64EC378A3D91AD4ED49675D056479819DDB51E1302173B`) — flash at offset `0x0` (`--baud 115200`).
- **Spotify Connect (`cspot`):** Updated Zeroconf `getInfo` (`LoginBlob.cpp`) with `clientID`, `scope: "streaming"`, `version: "2.9.0"`, `resolverVersion: "1"`, `deviceType: "Speaker"`, `supported_capabilities: 1`, `aliases: []`, `supported_drm_media_formats: []`; fixed Zeroconf decode & `APWelcome` credential sync (`Shim.cpp`, `Session.cpp`, `AuthChallenges.cpp`), added `login5` retry backoff (`AccessKeyFetcher`), fixed stale `Spirc Notify` preemption & `Load` reset order (`SpircHandler`, `TrackPlayer`, `TrackQueue`), and added `callbacksMutex` to `MercurySession` (preserving Core 0 task pinning and `reconnect()` shutdown loop).
- **Audio Arbitrator Grace Return:** Reduced `kGraceDurationUs` from `8 s` to **`4 s`** (`4000000ULL`) in `idf_audio_arbitrator.cpp`.
- **EC11 Encoder Volume Step:** Increased volume step per detent from `±1%` to **`±3%`** (`kDetentVolumeStepPct = 3`) in `idf_encoder.cpp`.
- **Wi-Fi Onboarding & Captive Portal (`idf_wifi_manager.*`, `idf_http_server.cpp`, `idf_api.cpp`, `web/pages/wifi.js`):** Added RFC 8910 DHCP Option 114 CAPPORT URI (`/.well-known/captive-portal`), strict DNS `A`/`IN` handling (`NOERROR` NODATA for `AAAA`/`HTTPS`/`SVCB`), `/setup` redirect/bounce for Windows `/redirect` and external domains in AP-only mode, `CONFIG_HTTPD_MAX_REQ_HDR_LEN=2048`, Hostname / Friendly Name (`Slave friendly name to hostname`) / Snapserver fields on both the captive portal and `/wifi` SPA page, and `8 s` post-save auto-redirect (`http://<hostname>.local/` on Windows, probed STA IP elsewhere) with a **Copy address** button.

---

## 1. AirPlay 1 (`components/raop/`), Spotify Connect (`cspot`) & `AudioArbitrator`

- **AirPlay 1 (`pareto-amp/components/raop/` & `idf_airplay.{h,cpp}`):**
  - Vendored RAOP + ALAC receiver updated for ESP-IDF 5.5.2 and mbedTLS 3.x (`EndianPortable.c` Xtensa little-endian support, clean `RAOP_STOP` on RTSP closure, `HAL_HAS_AIRPLAY=1`).
  - `kAirplayPrefillMs = 240`, `kAirplayLowWaterMs = 40`, RTP reorder + staging buffers in PSRAM (`MALLOC_CAP_SPIRAM`), and `raop-rtsp` / `raop-rtp` stacks offloaded to PSRAM via `xTaskCreatePinnedToCoreWithCaps(..., MALLOC_CAP_SPIRAM)` + `vTaskDeleteWithCaps(...)`.
- **Spotify Connect (`pareto-amp/components/spotify/` & `idf_spotify.{h,cpp}`):**
  - Decoupled `cspot`, `bell`, `nanopb`, and bundled `tremor` from `sle118/squeezelite-esp32` via `cspot_sink.h`, `cspot_private.h`, and `Shim.cpp` (`GET`/`POST /spotify_info`, `_spotify-connect._tcp`, NVS credentials).
  - Updated `AccessKeyFetcher.cpp` (`login5` v3), bounds-checked `TrackQueue.cpp`, guarded PSRAM/DRAM allocation in `BellTask.h` (`500 ms` cleanup), raised `mercury_dispatcher` stack to `8 KiB`, threw immediately on `mbedtls_net_connect` errors (`TLSSocket.cpp`), lowered `cspot_player` priority to `7` (below `httpd` prio `10`), and moved `cspot_player`, `CSpotTrackQueue`, and `mercury_dispatcher` onto **Core 0** so Core 1 audio & HTTP remain uncontended.
- **In-Place `AudioArbitrator` (`idf_audio_arbitrator.{h,cpp}`):**
  - Fresh 4 MB builds default to `AudioSource::Network` (`Snapclient` + `AirPlay 1` + `Spotify Connect`, **4-second `EV_ARB_GRACE_EXPIRED` grace return**, `POST /api/autoswitch` live toggle).
  - Kept DLNA out of WROVER `Network` Auto-Switch (`auto_dlna` gated off on `CONFIG_IDF_TARGET_ESP32`) while preserving standalone `AudioSource::Dlna` mode.

---

## 2. 4 MB Flash, DRAM & Bluetooth Stabilization

- **4 MB Flash Partitioning (`pareto-amp/partitions_4mb.csv`):**
  - `nvs` (`0x9000`, `24K`), `phy_init` (`0xf000`, `4K`), `factory` (`0x10000`, `3.125M`), `spiffs` (`0x330000`, `832K`); omitted the 8 voice-prompt `.mp3` clips from `data/audio/` to fit `832 KB`.
- **Bluetooth DRAM Reclaim & A2DP Isolation (`idf_main.cpp`, `idf_a2dp_sink.cpp`):**
  - Releases unused Bluetooth DRAM via `esp_bt_mem_release(ESP_BT_MODE_BTDM)` early in `app_main()` whenever `AudioSource != Bluetooth`, lifting boot free internal DRAM from `24,755 B` to **`93,343 B`**.
  - Isolates DLNA/Spotify HTTP/SSDP from `Bluetooth` mode, moves A2DP resampler buffers & `6144 B` `a2dp_pump` stack to PSRAM, fixes `idf_encoder.cpp` (`MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT`, `A=32, B=33, SW=14`), raises `scheduleRestart()` stack to `4096 B`, and optimizes `AudioEngine` ring `memcpy` + O2 stage-outer EQ cascade (`dma_wait = 81%`).
- **Network / `sdkconfig.amped-esp32-idf`:**
  - `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096`, `CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER=y`, `CONFIG_BT_ALLOCATION_FROM_SPIRAM_FIRST=y`, `CONFIG_FREERTOS_PLACE_FUNCTIONS_INTO_FLASH=y`, `CONFIG_COMPILER_OPTIMIZATION_SIZE=y`, `CONFIG_MDNS_MAX_SERVICES=6`, `CONFIG_LWIP_MAX_SOCKETS=32`, `CONFIG_LWIP_MAX_ACTIVE_TCP=24`, `CONFIG_LWIP_TCP_WND_DEFAULT=16384`, `CONFIG_LWIP_TCP_RECVMBOX_SIZE=32`, `CONFIG_LWIP_TCPIP_RECVMBOX_SIZE=64`, `CONFIG_LWIP_UDP_RECVMBOX_SIZE=32`, `SNAPCAST_WIRE_CHUNK_TS_SIZE=12`, `AUDIO_PREFILL_MS=750`, `AUDIO_LOW_WATER_MS=150`.
- **Web UI (`app.js`, `mode.js`, `overview.js`):**
  - Browser tab `<title>` and sidebar brand (`shell__brand-text`) track the configured **Friendly Name** (`device_name`); updated Auto-Switch copy (`AirPlay 1 & Spotify`) and Bluetooth pairing button feedback (`bt.up`).
  - Hardware-verified on `COM4` (`ESP32-D0WD-V3` and `ESP32-D0WDQ6` rev `v1.0`).

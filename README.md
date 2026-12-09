# Pareto Amp — ESP32-WROVER 4 MB (AirPlay 1, Spotify Connect & Auto-Switch)

> Adapted 4 MB ESP32-WROVER port companion to [oskpozn/paretoamp-S3N16R8](https://github.com/oskpozn/paretoamp-S3N16R8) (originally based on [geelenaudio/paretoamp](https://github.com/geelenaudio/paretoamp)).

**Licence:** GPL-3.0-or-later — [COPYING](COPYING), [docs/licensing.md](docs/licensing.md).

Adapted for **ESP32-WROVER (`4 MB` Flash / `4 MB` PSRAM)** wired to a **UDA1334A / PCM5100A** I2S DAC and **EC11** rotary encoder:
- **ESP32-WROVER (`4 MB` Flash / `4 MB` PSRAM)** — *this repository ([oskpozn/paretoamp-wrover-4mb](https://github.com/oskpozn/paretoamp-wrover-4mb), `amped-esp32-idf`)*
- **ESP32-S3-N16R8 (`16 MB` Flash / `8 MB` Octal PSRAM)** — companion repository: [oskpozn/paretoamp-S3N16R8](https://github.com/oskpozn/paretoamp-S3N16R8)

### What This Port Delivers in 4 MB Flash / 4 MB PSRAM

> **Newest release:** **`v0.2.2-wrover4mb`** ([`firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin`](firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin)) — adds **`Encoder & Master Volume Behavior`** (`Software (Synced)` vs `Hardware (Master)` ceiling), **per-protocol live & initial volume sliders** (`Snapclient`, `AirPlay 1`, `Spotify Connect`, `DLNA`), **bidirectional Snapclient → Snapserver `Client.SetVolume` sync**, **optional Snapserver IP** across Wi-Fi / Onboarding / Mode (with live `"No server detected"` status), the live **`AudioArbitrator` mixer** (`AirPlay 1` / `DLNA` / `Spotify`), a UI-switchable **`[Audio] 1s log`** toggle on `/logs` (`default off`), hides the unused Status LED card (`HAL_HAS_WS2812=0`), and preserves `4 s` grace return and `±3%` encoder detents.

- **Spotify Connect (`cspot`, iOS / Windows / Android) & AirPlay 1 (RAOP):** Ported from [sle118/squeezelite-esp32](https://github.com/sle118/squeezelite-esp32) (`_raop._tcp:5000` and `_spotify-connect._tcp` via `/spotify_info`) with `cspot` pinned to **Core 0** (`prio <= 7`), updated with `librespot`-compatible Zeroconf `getInfo`, `login5` retry backoff & `APWelcome` credential sync, `Spirc` stale-`Notify` handover & `Load` ordering fixes, and mutex-guarded Mercury callbacks so Core 1 audio & HTTP remain uncontended.
- **Captive Portal & First-Boot Onboarding:** Advertises RFC 8910 DHCP Option 114 (`/.well-known/captive-portal`), redirects Windows `/redirect` and external hosts to `http://192.168.4.1/setup`, configures Wi-Fi + `.local` Hostname + Friendly Name + Snapserver in one pass, and redirects after reboot (`8 s` countdown, probed STA IP on mobile / `.local` on Windows + Copy button).
- **In-Place `Network` Auto-Switch Mixer (`AirPlay 1` / `DLNA` / `Spotify`):** Fresh boards default to `Network` (**Snapclient**) with **AirPlay 1**, **DLNA**, and **Spotify Connect** selectable live via the **AudioArbitrator mixer** on **Overview** and **Mode** (`4-second` grace return; toggling a protocol off stops/disables it immediately). Bluetooth A2DP remains a standalone mode (`~122 KB` free internal DRAM in `Network` mode via `esp_bt_mem_release` + PSRAM task stacks for `dlna-ssdp`, `airplay`, and `cspot`).
- **Master Volume Modes & Protocol Sliders (`Audio` UI):** Switch between **Software (Synced)** (Master/encoder merge with active app volume and sync remote Spotify Connect levels) and **Hardware (Master)** (Master/encoder set an independent output ceiling while each protocol retains its own soft volume `AudioEngine::setSoftVolume` and NVS-persisted **Initial Volume** on session start).
- **UI-Switchable `[Audio] 1s log` & Clean Overview:** Periodic `[Audio]` ring/underrun/DMA stats logging is **off by default** and toggled live from **Logs** (`POST /api/audio-stats-log`), and unused `WS2812` support is disabled (`HAL_HAS_WS2812=0`), hiding the Status LED card on **Overview**.
- **4 MB Flash & Memory Offloads:** Custom `partitions_4mb.csv` (`3.125 MB` factory + `832 KB` SPIFFS, voice MP3 clips omitted), non-flash task stacks + A2DP resampler offloaded to PSRAM, `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096`, and O2 stage-outer EQ loop (`dma_wait ~81%`).
- **EC11 Rotary Encoder + Dynamic Web UI Brand:** `±3%` volume rotation per detent, press mute, and Friendly Name synced live to browser tab `<title>` and sidebar label (`app.js`).

---

## Architecture & Audio Pipeline

### 1. Core Split, Memory Offloads & Audio Output Pipe

```mermaid
flowchart LR
    subgraph CORE0["Core 0 (Wi-Fi, BT, LwIP & Spotify)"]
        BT["Bluedroid + A2DP cb<br/>(released via esp_bt_mem_release when != BT)"]
        CSPOT["cspot Player + Mercury<br/>(Spotify Connect ZeroConf)"]
        WIFI["Wi-Fi + LwIP TCP/IP (32 sockets / 24 TCP)"]
        LED["WS2812 Animator (GPIO12, PSRAM stack)"]
    end

    subgraph CORE1["Core 1 (Audio Path & Control Plane)"]
        SNAP["Snapclient (:1704, prio 5)"]
        AP1["AirPlay 1 RAOP (:5000, PSRAM stack)"]
        MP3["dlna-mp3 Helix (PSRAM stack, Manual DLNA)"]
        A2DP["a2dp_pump (prio 12, PSRAM stack + buffers)"]
        ARB["AudioArbitrator<br/>(Snapclient / AirPlay1 / Spotify)"]
        RING[(PSRAM SPSC Ring<br/>88,200 frames)]
        AUDIO["audio_task (prio 20)<br/>10-Band O2 PEQ -> Vol/Mute"]
        HTTP["esp_http_server (prio 10)<br/>SPA + API + /spotify_info + SSE"]
        I2S["I2S TX DMA (BCK=26, WS=25, DATA=22)"]
        DAC["UDA1334A I2S DAC -> Line Out"]
        SNAP --> ARB
        AP1 --> ARB
        ARB -->|"feedPCM()"| RING
        A2DP -->|"feedPCM()"| RING
        MP3 -->|"feedPCM()"| RING
        RING --> AUDIO --> I2S --> DAC
    end

    BT --> A2DP
    CSPOT --> ARB
    ENC["EC11 Encoder (GPIO32/33/14)"] --> AUDIO
    HTTP --> AUDIO
```

### 2. In-Place Auto-Switching (`Network` Mode on 4 MB WROVER)

```mermaid
stateDiagram-v2
    [*] --> Snapclient: "Boot in Network Mode (~93 KB DRAM free, DLNA excluded)"

    Snapclient --> AirPlay1: "RAOP SETUP / STREAM (prefill 240 ms)"
    Snapclient --> SpotifyConnect: "cspot PLAYBACK_START / PLAY (prefill 300 ms)"

    AirPlay1 --> SpotifyConnect: "Preempts current stream"
    SpotifyConnect --> AirPlay1: "Preempts current stream"

    AirPlay1 --> GraceWait_4s: "Pause / Teardown"
    SpotifyConnect --> GraceWait_4s: "Pause / Stop / Disc"

    GraceWait_4s --> AirPlay1: "Resumed < 4 s"
    GraceWait_4s --> SpotifyConnect: "Resumed < 4 s"
    GraceWait_4s --> Snapclient: "4 s expired -> restore 750 ms prefill"
```

---

## Hardware Wiring (ESP32-WROVER + UDA1334A + EC11 Encoder)

Full wiring & verification guide: [docs/hardware/amped-wrover-4mb-wiring-flashing.md](docs/hardware/amped-wrover-4mb-wiring-flashing.md).

| Signal | ESP32-WROVER Pin | Notes |
| --- | --- | --- |
| DAC `VIN` / `GND` | **`5V`** / **`GND`** | `5V` lets the UDA1334A LDO absorb Wi-Fi spikes cleanly |
| I2S `BCLK` (`BCK`) | **`GPIO26`** | `HAL_PIN_I2S_BCK` |
| I2S `WSEL` (`WS` / `LRCK`) | **`GPIO25`** | `HAL_PIN_I2S_WS` |
| I2S `DIN` (`DATA`) | **`GPIO22`** | `HAL_PIN_I2S_DATA` |
| Amp Enable *(external Class-D only)* | **`GPIO13`** | Leave disconnected on UDA1334A breakouts |
| WS2812B LED *(optional)* | **`GPIO12`** | `MTDI` strapping pin — keep idle-low at reset |
| EC11 `CLK` (`A`) / `DT` (`B`) / `SW` | **`GPIO32`** / **`GPIO33`** / **`GPIO14`** | Power breakouts from **`3.3V`** (never `5V`); internal pull-ups enabled |

- **Reserved GPIOs:** `GPIO 6–11` (Internal SPI Flash) · `GPIO 16–17` (PSRAM) · `GPIO 1, 3` (UART0 TX/RX).

---

## Flashing Guide

### Option A — Flash Prebuilt 4 MB Binary (`0x0`)

- **Newest (`v0.2.2-wrover4mb`):** [`firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin`](firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin) (`4,194,304` bytes)
- SHA-256: `20AA4454AE2079B561717D1DCF7B39BECF918C0271DA8FD6AC88208B3930C880`

> Use **`--baud 115200`** on CP2102 USB-UART bridges to avoid dropouts. Writing at `0x0` erases NVS.

```sh
pip install esptool
esptool --chip esp32 --port COM4 --baud 115200 erase-flash
esptool --chip esp32 --port COM4 --baud 115200 write-flash 0x0 firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin
```

### Option B — Build & Flash from Source (PlatformIO)

Use Python 3.11–3.13 with PlatformIO Core `6.1.19` (avoid `6.2.0`). Always run `-t upload` before `-t uploadfs` as **two separate commands**:

```sh
git clone https://github.com/oskpozn/paretoamp-wrover-4mb.git
cd paretoamp-wrover-4mb/pareto-amp

pio run -e amped-esp32-idf -t upload --upload-port COM4
pio run -e amped-esp32-idf -t uploadfs --upload-port COM4
```

---

## First-Boot Setup

1. Fresh 4 MB builds boot silently in **Network (`Snapcast`)** mode and start open hotspot **`Geelen-Audio`**. Join it — the **Wi-Fi & Device Setup** captive portal (`http://192.168.4.1/setup`) pops automatically on iOS, Android, macOS, and Windows (or open `http://192.168.4.1/` manually; full controls live at `http://192.168.4.1/index.html#/overview`).
2. Enter your 2.4 GHz Wi-Fi credentials, **Hostname** (`.local` address), **Friendly name**, and optional **Snapserver** (`192.168.0.152:1704`), then click **Validate & save**. After the 8 s reboot countdown, the browser redirects to the device (`http://<hostname>.local/` or probed IP) where **AirPlay 1 & Spotify** Auto-Switch is already active.
3. For manual DLNA or Bluetooth A2DP, switch mode on the **Mode** page.

Configure Snapserver (`/etc/snapserver.conf`) for uncompressed PCM:

```ini
codec = pcm
sampleformat = 44100:16:2
buffer = 1000
chunk_ms = 20
```

---

## Documentation

- [Changelog](docs/changes.md) — WROVER 4 MB AirPlay 1, Spotify Connect (`cspot`), DRAM reclaim & Core 0 stabilization notes
- [Architecture](docs/architecture.md) · [Audio Modes](docs/audio_modes.md) · [Control Plane](docs/control_plane.md)
- [Wi-Fi Onboarding](docs/wifi_onboarding.md) · [Using the Firmware](docs/using-firmware.md) · [Operating Guide](docs/operating_guide.md) · [User Guide](docs/user-guide.md)
- [Board Variants](docs/board_variants.md) · [Development](docs/development.md) · [Roadmap](docs/roadmap.md)
- [Amped-WROVER 4 MB Wiring & Flashing](docs/hardware/amped-wrover-4mb-wiring-flashing.md) · [Hardware Index](docs/hardware/README.md)
- [EQ Guide](docs/eq.md) · [REST API Reference](docs/api.md) · [Docs Home](docs/README.md)

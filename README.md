# Pareto Amp — ESP32-WROVER 4 MB (AirPlay 1, Spotify Connect & Auto-Switch)

> Adapted 4 MB ESP32-WROVER port of the forked [oskpozn/paretoamp-S3N8R16](https://github.com/oskpozn/paretoamp-S3N8R16) repository (originally based on [geelenaudio/paretoamp](https://github.com/geelenaudio/paretoamp)).

**Licence:** GPL-3.0-or-later — [COPYING](COPYING), [docs/licensing.md](docs/licensing.md).

I encountered [geelenaudio/paretoamp](https://github.com/geelenaudio/paretoamp) and found the firmware absolutely fascinating. Upon flashing it on a board, everything worked out of the box — the Web UI is clean and responsive, and the parametric EQ is the best I have worked with.

I decided to adapt the solution to my existing **Snapcast** home audio setup. I own two types of ESP32 boards wired to **UDA1334A** I2S DACs and **EC11** rotary encoders:
- **ESP32-WROVER (4 MB Flash / 4 MB PSRAM)** — *this repository (`amped-esp32-idf`)*
- **ESP32-S3 (N16R8 / N8R16, Octal PSRAM)** — companion repository: [oskpozn/paretoamp-S3N8R16](https://github.com/oskpozn/paretoamp-S3N8R16)

Fitting this stack into a **4 MB ESP32-WROVER** requires substantial cuts and memory optimizations: removing the 8 voice-prompt `.mp3` files (`data/audio/`) so Web UI SPIFFS fits in `832 KB`, offloading task stacks to PSRAM, reclaiming unused Bluetooth DRAM (`esp_bt_mem_release`) when not in Bluetooth mode, raising lwIP active TCP PCB/socket limits, and **excluding DLNA from the Auto-Switcher** (keeping DLNA as a separate manual mode selectable in the Web UI) so **Snapclient + AirPlay 1 + Spotify Connect (`cspot`)** from [sle118/squeezelite-esp32](https://github.com/sle118/squeezelite-esp32) fit reliably in internal DRAM with responsive Web UI control. I also enabled **EC11 rotary encoder** support for master output volume and mute.

---

## Architecture & Audio Pipeline

### 1. Snapcast Server vs. Direct Protocols & Audio Output Pipe

In normal operation (`Snapcast / Network` mode), the WROVER connects to your home **Snapserver** (aggregating **MPD**, **spotifyd**, and **AirPlay 2** in multi-room sync) while allowing direct connections from **AirPlay 1** or **Spotify Connect (`cspot`)** clients on the LAN. **DLNA** and **Bluetooth A2DP** remain available as standalone modes selected manually in the Web UI.

```mermaid
flowchart LR
    subgraph LAN["Home Network Inputs"]
        subgraph SNAP_SRC["Snapserver Multi-Room Sources"]
            MPD["MPD"]
            SPOTIFYD["spotifyd"]
            AP2["AirPlay 2 (shairport-sync)"]
            SNAPSRV["Snapserver (:1704 PCM 44.1kHz)"]
            MPD --> SNAPSRV
            SPOTIFYD --> SNAPSRV
            AP2 --> SNAPSRV
        end

        subgraph DIRECT_SRC["Direct Client Protocols (to ESP32-WROVER)"]
            AP1["AirPlay 1 (_raop._tcp:5000)"]
            CSPOT["Spotify Connect (cspot ZeroConf)"]
            DLNA["DLNA / UPnP (Manual Mode Only)"]
            BT["Bluetooth A2DP (Manual Mode Only)"]
        end
    end

    subgraph MODE["Mode Select (Web UI / Boot)"]
        NET_MODE["Snapcast (Network) + Auto-Switch (No DLNA)"]
        STANDALONE["Standalone Modes (DLNA / Bluetooth / AirPlay 1 / Spotify / Test Tone)"]
    end

    SNAPSRV -->|"TCP Raw PCM"| NET_MODE
    AP1 --> NET_MODE
    CSPOT --> NET_MODE

    AP1 -.-> STANDALONE
    CSPOT -.-> STANDALONE
    DLNA -.->|"Manual Web UI Switch"| STANDALONE
    BT -.->|"Manual Web UI Switch"| STANDALONE

    subgraph PIPE["ESP32-WROVER Audio Pipe (44.1 kHz / 16-bit Stereo)"]
        RING["AudioEngine Ring Buffer (88,200 frames in 4 MB PSRAM)"]
        PEQ["10-Band Software Parametric EQ"]
        VOL["Master Volume & Mute"]
        I2S["I2S TX DMA (BCK=26, WS=25, DATA=22)"]
        DAC["UDA1334A I2S DAC -> Line Out"]
        RING --> PEQ --> VOL --> I2S --> DAC
    end

    ENC["EC11 Rotary Encoder (GPIO32/33/14): Rotate +/-1% Vol, Click Mute"] --> VOL
    WEBUI["Web UI / Active Protocol Volume"] --> VOL

    NET_MODE --> RING
    STANDALONE --> RING
```

### 2. In-Place Auto-Switching (`Network` Mode on ESP32-WROVER 4 MB)

Unlike the ESP32-S3 build, **DLNA is excluded from `Network` Auto-Switch** on the 4 MB WROVER so `AirPlay 1`, `Spotify Connect`, `Snapclient`, and the Web UI fit comfortably inside internal DRAM (`~93–94 KB` free at boot). Pausing or stopping AirPlay 1 or Spotify Connect enters an **8-second grace period** before returning cleanly to Snapclient:

```mermaid
stateDiagram-v2
    [*] --> Snapclient: "Boot in Network Mode (DLNA off, ~94 KB DRAM free)"

    Snapclient --> AirPlay1: "RAOP SETUP / STREAM"
    Snapclient --> SpotifyConnect: "cspot PLAYBACK_START / PLAY"

    note right of AirPlay1: Snapclient disconnected (3s cooldown), prefill 240ms
    note right of SpotifyConnect: Snapclient disconnected (3s cooldown), prefill 300ms

    AirPlay1 --> SpotifyConnect: "Preempts current stream"
    SpotifyConnect --> AirPlay1: "Preempts current stream"

    AirPlay1 --> GraceWait_8s: "Pause / Teardown"
    SpotifyConnect --> GraceWait_8s: "Pause / Stop / Disc"

    GraceWait_8s --> AirPlay1: "Resumed before 8s"
    GraceWait_8s --> SpotifyConnect: "Resumed before 8s"
    GraceWait_8s --> Snapclient: "8s expired -> stop session, restore 750ms prefill"
```

---

## Hardware Wiring (ESP32-WROVER + UDA1334A + EC11 Encoder)

Full details: [WROVER-4MB-WIRING-AND-FLASHING.md](WROVER-4MB-WIRING-AND-FLASHING.md).

### I2S DAC (UDA1334A / PCM5100A)

| Signal | ESP32-WROVER Pin | Notes |
| --- | --- | --- |
| `VIN` | **`5V`** | Feed `5V` so the UDA1334A onboard 3.3 V regulator absorbs Wi-Fi spikes |
| `GND` | **`GND`** | Common ground with ESP32-WROVER |
| `BCLK` (`BCK`) | **`GPIO26`** | `HAL_PIN_I2S_BCK` |
| `WSEL` (`WS` / `LRCK`) | **`GPIO25`** | `HAL_PIN_I2S_WS` |
| `DIN` (`DATA`) | **`GPIO22`** | `HAL_PIN_I2S_DATA` |
| Amp Enable *(external Class-D amp only)* | **`GPIO13`** | Leave disconnected on UDA1334A (active-HIGH pin) |
| WS2812B LED *(optional)* | **`GPIO12`** | `MTDI` strapping pin — ensure any LED strip keeps it idle-low at reset |

### EC11 Rotary Encoder (`HAL_HAS_ENCODER = 1`)

- Power breakout PCBs from **`3.3V`** (never `5V`). For bare mechanical EC11 encoders, tie common pins directly to `GND` (`GPIO_PULLUP_ENABLE` is enabled in firmware).
- **Rotate:** adjusts master volume (`±1%` per detent). **Short press:** toggles mute.

| EC11 Pin | ESP32-WROVER Pin | Macro |
| --- | --- | --- |
| `CLK` (`A`) | **`GPIO32`** | `HAL_PIN_ENC_A` |
| `DT` (`B`) | **`GPIO33`** | `HAL_PIN_ENC_B` |
| `SW` (`KEY`) | **`GPIO14`** | `HAL_PIN_ENC_SW` |
| `GND` | **`GND`** | Common ground |
| `+` *(breakout PCB only)* | **`3.3V`** | Never connect to `5V` |

### Forbidden / Reserved GPIOs on ESP32-WROVER
- `GPIO 6–11` (Internal SPI Flash) · `GPIO 16–17` (PSRAM) · `GPIO 1, 3` (UART0 TX/RX).

---

## Flashing Guide

### Option A — Flash the Pre-Compiled Binary (Fastest, No Build Tools Needed)

Ready-to-flash merged 4 MB factory image (`bootloader` + `partitions_4mb.csv` + `factory` app + `832 KB` Web UI SPIFFS):

- Binary: [`firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin`](firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin) (`4,194,304` bytes)
- SHA-256: `4C5C7D42D004050C4AD60D465F53CC2C7018AD6870BFD394AA6F6138165BF01A`

> Flashing at offset `0x0` overwrites NVS (`0x9000`), clearing saved Wi-Fi credentials or presets. Use **`--baud 115200`** on CP2102 USB-UART bridges to avoid mid-flash dropouts. Replace `COM4` with your port (`/dev/ttyUSB0` on Linux/macOS).

```sh
pip install esptool
esptool --chip esp32 --port COM4 --baud 115200 erase-flash
esptool --chip esp32 --port COM4 --baud 115200 write-flash 0x0 firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin
```

### Option B — Clone & Build from Source (PlatformIO)

Use Python 3.11–3.13 with pinned PlatformIO Core `6.1.19` and `littlefs-python` / `fatfs-ng` (avoid `platformio==6.2.0` due to an SCons link conflict with `pioarduino 55.03.37`). Voice prompt `.mp3` files are already omitted from `pareto-amp/data/audio/` in this repo to fit the `832 KB` SPIFFS partition.

```sh
git clone https://github.com/oskpozn/paretoamp-wrover-4mb.git
cd paretoamp-wrover-4mb/pareto-amp

# Flash firmware (bootloader, partitions_4mb.csv, factory app) and SPIFFS separately:
pio run -e amped-esp32-idf -t upload --upload-port COM4
pio run -e amped-esp32-idf -t uploadfs --upload-port COM4
```

> Run `-t upload` and `-t uploadfs` as **two separate commands** (combining both `-t` flags in one `pio run` call causes PlatformIO to execute only the last target).

---

## First-Boot Setup

1. Fresh boards default to **Snapcast (`Network`)** mode and start the open Wi-Fi onboarding hotspot **`Geelen-Audio`**. Connect to it, open `http://192.168.4.1/`, and save your home Wi-Fi credentials.
2. In the Web UI (`Mode` / `Overview`), configure your Snapserver host/port (for example `192.168.0.152:1704`) and verify **Auto-switch from Snapclient to AirPlay or Spotify** is enabled.
3. If you want DLNA on this board, switch to **DLNA renderer** manually in Web UI **Mode** (and keep **Advertise as a renderer when this mode is active** off while using Auto-Switch).
4. Configure Snapserver (`/etc/snapserver.conf`) for uncompressed PCM:
   ```ini
   codec = pcm
   sampleformat = 44100:16:2
   buffer = 1000
   chunk_ms = 20
   ```

---

## Change Logs & Documentation

- [CHANGES-SPOTIFY-WROVER-4MB.md](CHANGES-SPOTIFY-WROVER-4MB.md) — 4 MB Flash/PSRAM/DRAM budget, BT DRAM release, lwIP PCB tuning, DLNA Auto-Switch removal, and `cspot` fixes
- [CHANGES-AUTOSWITCH-DLNA-AIRPLAY.md](CHANGES-AUTOSWITCH-DLNA-AIRPLAY.md) — Phase 1 AirPlay 1 (`raop`) and `AudioArbitrator` implementation notes
- [WROVER-4MB-WIRING-AND-FLASHING.md](WROVER-4MB-WIRING-AND-FLASHING.md) — Detailed wiring and bring-up verification checks
- [Operating guide](docs/operating_guide.md) · [EQ guide](docs/eq.md) · [API reference](docs/api.md) · [Hardware variants](docs/hardware/README.md)

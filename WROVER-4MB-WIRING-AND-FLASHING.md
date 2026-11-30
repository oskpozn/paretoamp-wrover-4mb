# Pareto Amp — ESP32-WROVER (4 MB Flash / 4 MB PSRAM) Wiring & Flashing Guide

Target environment: `amped-esp32-idf` (`ESP32-D0WDQ6`, 4 MB Flash, 4 MB Quad PSRAM, custom partition table [`pareto-amp/partitions_4mb.csv`](file:///c:/Users/tuo/git/paretoamp-s3n8r16/pareto-amp/partitions_4mb.csv)).

---

## 1. Hardware Wiring (`src/hal/boards/amped_wrover.h`)

### I2S DAC (UDA1334A / PCM5100A)
- Feed UDA1334A `VIN` from **`5V`** (its onboard 3.3 V regulator rejects Wi-Fi rail spikes cleanly).
- Leave **`GPIO13`** (active-HIGH external Class-D amp enable) **disconnected** if using a UDA1334A breakout whose `MUTE` pin is active-HIGH.

| Signal | ESP32-WROVER Pin | Notes |
| --- | --- | --- |
| I2S `BCK` / `BCLK` | **`GPIO26`** | `HAL_PIN_I2S_BCK` |
| I2S `WS` / `WSEL` / `LRCK` | **`GPIO25`** | `HAL_PIN_I2S_WS` |
| I2S `DATA` / `DIN` | **`GPIO22`** | `HAL_PIN_I2S_DATA` |
| Amp Enable *(external amp only)* | **`GPIO13`** | `HAL_PIN_AMP_EN` (active HIGH — leave unconnected for UDA1334A) |
| WS2812B Status LED *(optional)* | **`GPIO12`** | `HAL_PIN_WS2812` (`MTDI` strapping pin — must stay idle-low/floating safe at reset) |
| DAC `VIN` / `GND` | **`5V`** / **`GND`** | Connect ground to ESP32 `GND` |

### EC11 Rotary Encoder (`HAL_HAS_ENCODER = 1`, Internal Pull-Ups Enabled)
- Power breakout boards from **`3.3V`** (never `5V`, so pull-up resistors never drive >3.6 V into GPIOs).
- For bare mechanical EC11 switches with no PCB, wire the common pins directly to `GND` and rely on `GPIO_PULLUP_ENABLE`.

| EC11 Pin | ESP32-WROVER Pin | Macro |
| --- | --- | --- |
| `CLK` (`A`) | **`GPIO32`** | `HAL_PIN_ENC_A` |
| `DT` (`B`) | **`GPIO33`** | `HAL_PIN_ENC_B` |
| `SW` (`KEY`) | **`GPIO14`** | `HAL_PIN_ENC_SW` |
| `GND` | **`GND`** | Common ground |
| `+` *(breakout PCB only)* | **`3.3V`** | Never connect `+` to `5V` |

### Reserved / Forbidden GPIOs (Do Not Use)
- `GPIO 6–11`: Internal SPI Flash
- `GPIO 16–17`: PSRAM
- `GPIO 1, 3`: UART0 TX/RX (`COM4` console/flash)

---

## 2. Option A — Quick Flash Using the Standalone Factory Binary (`0x0`)

Pre-built all-in-one image (contains bootloader `0x1000`, `partitions_4mb.csv` `0x8000`, firmware `0x10000`, and Web UI SPIFFS `0x330000`):
- File: `pareto-amp/dist/Wrover-4mb-Autoswitch-DLNA-Airplay-working.bin` (`4,194,304` bytes)
- SHA-256: `D0EADD0F1C39367966E28BF888974338E96CB844468915966F315A0C09B0D81D`

> Note: Writing at `0x0` overwrites NVS (`0x9000`) with `0xFF`, clearing saved Wi-Fi/config on first boot. Use `115200` baud on CP2102 adapters to avoid packet dropouts.

```powershell
# Optional full erase if the board had a different partition layout before
C:\Users\tuo\.platformio\penv\Scripts\python.exe -m esptool --chip esp32 --port COM4 --baud 115200 erase-flash

# Flash the complete 4 MB factory image at offset 0x0
C:\Users\tuo\.platformio\penv\Scripts\python.exe -m esptool --chip esp32 --port COM4 --baud 115200 write-flash 0x0 pareto-amp\dist\Wrover-4mb-Autoswitch-DLNA-Airplay-working.bin
```

*(If `esptool` stalls at `Connecting...`, hold **BOOT**, tap **RESET** once, and release **BOOT** after `Writing at...` starts.)*

---

## 3. Option B — Build & Flash from Source (PlatformIO)

### Prerequisites
- Use Python 3.11–3.13 with PlatformIO Core `6.1.19` and `littlefs-python` / `fatfs-ng`:
  ```powershell
  C:\Users\tuo\AppData\Local\Programs\Python\Python313\python.exe -m pip install -U pip littlefs-python fatfs-ng
  C:\Users\tuo\AppData\Local\Programs\Python\Python313\python.exe -m pip install "platformio==6.1.19"
  ```
- **4 MB SPIFFS Requirement:** Move the 8 voice-prompt `.mp3` files out of `pareto-amp\data\audio\` before running `uploadfs` (those clips occupy ~1.87 MB of PSRAM at boot and overflow the `832 KB` `0xD0000` SPIFFS partition), then move them back afterward if you also build for S3:
  ```powershell
  cd C:\Users\tuo\git\paretoamp-s3n8r16\pareto-amp
  New-Item -ItemType Directory -Force data_audio_backup | Out-Null
  Move-Item data\audio\*.mp3 data_audio_backup\
  ```

### Flash Commands (Always Run `upload` Before `uploadfs`)
```powershell
# 1. Build & flash bootloader, partitions_4mb.csv, and firmware (COM4 @ 115200)
C:\Users\tuo\AppData\Local\Programs\Python\Python313\python.exe -m platformio run -d C:\Users\tuo\git\paretoamp-s3n8r16\pareto-amp -e amped-esp32-idf -t upload --upload-port COM4

# 2. Build & flash the Web UI SPIFFS image (0x330000, 832 KB)
C:\Users\tuo\AppData\Local\Programs\Python\Python313\python.exe -m platformio run -d C:\Users\tuo\git\paretoamp-s3n8r16\pareto-amp -e amped-esp32-idf -t uploadfs --upload-port COM4

# 3. Restore voice MP3s if switching back to ESP32-S3 development
Move-Item C:\Users\tuo\git\paretoamp-s3n8r16\pareto-amp\data_audio_backup\*.mp3 C:\Users\tuo\git\paretoamp-s3n8r16\pareto-amp\data\audio\

# 4. Monitor serial output (115200 baud)
C:\Users\tuo\AppData\Local\Programs\Python\Python313\python.exe -m platformio device monitor -e amped-esp32-idf --port COM4
```

---

## 4. Verification & First-Boot Setup

- **Expected serial boot checks:**
  - `SPI Flash Size : 4MB`
  - Partition table: `nvs 00009000`, `phy_init 0000f000`, `factory 00010000 (00320000)`, `spiffs 00330000 (000d0000)`
  - `Found 4MB PSRAM device` → `SPI SRAM memory test OK`
  - `Config: SPIFFS mounted at /spiffs`
  - `encoder: up (A=32 B=33 SW=14, core 0, prio 4, poll=2ms timer)`
  - `voice-cache: voice cache init complete: 0 bytes PSRAM across 8 slot(s)` *(expected when voice MP3s are excluded)*
  - `wifi_init: udp mbox: 32`, `tcp mbox: 32`, `tcp rx win: 32768`, `tcpip mbox: 64`
- **Wi-Fi onboarding:** Join AP **`Geelen-Audio`**, open `http://192.168.4.1/`, and save your home Wi-Fi credentials.
- **Snapserver (`/etc/snapserver.conf` on `192.168.0.152`):** Configure `codec = pcm`, `sampleformat = 44100:16:2`, `buffer = 1000`, `chunk_ms = 20`, then restart `snapserver`.
- **Network / Auto-Switch mode:** In the Web UI (`Mode` / `Overview`), select **Snapclient**, enter host/port (`192.168.0.152:1704`), and leave **Auto-switch on AirPlay / DLNA** enabled to let AirPlay 1 and DLNA take over in-place with an 8 s grace return to Snapcast.

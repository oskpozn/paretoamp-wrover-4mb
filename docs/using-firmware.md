# Using the firmware

Prebuilt merged 4 MB factory firmware for [oskpozn/paretoamp-wrover-4mb](https://github.com/oskpozn/paretoamp-wrover-4mb) is committed directly under [`firmware/`](../firmware/) (bootloader + `partitions_4mb.csv` + factory app + `832 KB` SPIFFS Web UI). Flash at offset `0x0` and the board boots straight into Pareto Amp.

To build from source instead, see [Development](development.md) and [Amped-WROVER 4 MB Wiring & Flashing](hardware/amped-wrover-4mb-wiring-flashing.md).

## 1. Binary

| Board | Variant | File (`firmware/`) | Size | SHA-256 | `--chip` |
| --- | --- | --- | --- | --- | --- |
| **Amped-ESP32-WROVER 4 MB** | Snapcast + AirPlay 1 & Spotify Auto-Switch, BT A2DP, standalone DLNA, EC11 | [`Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin`](../firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin) | `4,194,304` B | `DB9B970D4DF11956E7C9ABE9903B21B5BCF754A99BB49DCFEFB6011E369F3709` | `esp32` |
| **Amped-ESP32-S3-N16R8** | Maintained in [oskpozn/paretoamp-S3N16R8](https://github.com/oskpozn/paretoamp-S3N16R8) | `S3N16R8-USB-Audio-Autoswitch-48k.bin` | `11,665,408` B | `BB1FD95560DEAFC36E10F199E67DE620E55EA06DF8A1DEC537B4B88232BF61BF` | `esp32s3` |

## 2. Install esptool

```sh
pip install esptool
esptool version
```

Serial port examples: `COM4` (Windows), `/dev/ttyUSB0` (Linux), `/dev/cu.usbserial-*` (macOS). Always use **`--baud 115200`** on CP2102 ESP32-WROVER boards to prevent mid-flash timeouts.

## 3. Flash at `0x0`

A factory write **erases NVS** (Wi-Fi credentials, EQ presets, device name).

```sh
esptool --chip esp32 --port COM4 --baud 115200 erase-flash
esptool --chip esp32 --port COM4 --baud 115200 write-flash 0x0 firmware/Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin
```

## 4. First boot

1. Fresh 4 MB WROVER boards boot silently (no voice MP3s) in **Network (`Snapcast`)** mode and start open hotspot **`Geelen-Audio`**.
2. Connect to **`Geelen-Audio`**, open [http://192.168.4.1/](http://192.168.4.1/), pick your 2.4 GHz SSID, enter the password, and click **Validate & save**.
3. After reboot, open `http://geelen-audio.local/` (or the router DHCP IP), enter your **Snapserver** (`<host>:1704`), and confirm **Auto-switch** (`AirPlay 1 & Spotify`) is enabled.

## After that

| Want | Where |
| ---- | ----- |
| Volume, source, EQ, identity | Web UI on the LAN |
| AirPlay 1 / Spotify Connect / Bluetooth / DLNA | **Mode** / **Overview** ([operating guide](operating_guide.md)) |
| Serial log | `115200 8N1` on `COM4` / `/dev/ttyUSB0` |

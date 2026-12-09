# Compiled Firmware Release — ESP32-WROVER (4 MB Flash / 4 MB PSRAM)

Full merged factory image (bootloader + 4 MB partition table + `factory` app + SPIFFS Web UI):

| File | Size | SHA-256 | Release |
| --- | --- | --- | --- |
| `Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin` | `4,194,304` bytes | `2BB4D645FF3BC7C4ED4CDF57AFB8DA834CFD89359562FFE57BC0366EF25C4644` | `v0.2.2-wrover4mb` *(newest)*: `VolumeMode` (Software/Hardware) + protocol initial/live sliders, bidirectional Snapclient → Snapserver `Client.SetVolume` sync, optional Snapserver IP + live `"No server detected"` status, `AudioArbitrator` mixer (`AirPlay 1` / `DLNA` / `Spotify`), UI `[Audio] 1s log` toggle, `HAL_HAS_WS2812=0` (Status LED card hidden) |

## Flashing (from `0x0`)

> [!WARNING]
> Flashing the merged factory image at offset `0x0` erases NVS (Wi-Fi credentials, EQ presets, device name).

```bash
esptool --chip esp32 --port COM4 --baud 115200 write-flash 0x0 Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin
```

Use `--baud 115200` on CP2102 ESP32-WROVER boards to prevent mid-flash timeouts. Replace `COM4` with your serial port (`/dev/ttyUSB0` on Linux/macOS).

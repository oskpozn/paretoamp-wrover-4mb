# Compiled Firmware Release — ESP32-WROVER (4 MB Flash / 4 MB PSRAM)

Full merged factory image (bootloader + 4 MB partition table + `factory` app + SPIFFS Web UI):

| File | Size | SHA-256 |
| --- | --- | --- |
| `Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin` | `4,194,304` bytes | `DB9B970D4DF11956E7C9ABE9903B21B5BCF754A99BB49DCFEFB6011E369F3709` |

## Flashing (from `0x0`)

> [!WARNING]
> Flashing the merged factory image at offset `0x0` erases NVS (Wi-Fi credentials, EQ presets, device name).

```bash
esptool --chip esp32 --port COM4 --baud 115200 write-flash 0x0 Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin
```

Use `--baud 115200` on CP2102 ESP32-WROVER boards to prevent mid-flash timeouts. Replace `COM4` with your serial port (`/dev/ttyUSB0` on Linux/macOS).

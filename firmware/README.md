# Compiled Firmware Release — ESP32-WROVER (4 MB Flash / 4 MB PSRAM)

Full merged factory image (bootloader + 4 MB partition table + `factory` app + SPIFFS Web UI):

| File | Size | SHA-256 | Release |
| --- | --- | --- | --- |
| `Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin` | `4,194,304` bytes | `56482022567E7D5A086D583117BC3F6A08829F5B74C4FBE16C0046715E165CDC` | `v0.2.1.1-wrover4mb-spotify` *(newest)* |

## Flashing (from `0x0`)

> [!WARNING]
> Flashing the merged factory image at offset `0x0` erases NVS (Wi-Fi credentials, EQ presets, device name).

```bash
esptool --chip esp32 --port COM4 --baud 115200 write-flash 0x0 Wrover-4mb-Autoswitch-DLNA-Airplay-spotify.bin
```

Use `--baud 115200` on CP2102 ESP32-WROVER boards to prevent mid-flash timeouts. Replace `COM4` with your serial port (`/dev/ttyUSB0` on Linux/macOS).

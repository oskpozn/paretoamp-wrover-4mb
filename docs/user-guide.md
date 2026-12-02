# User guide

## First-time setup

1. Power the device. If no Wi-Fi is configured (or credentials were never
   verified), it starts an AP **Geelen-Audio** (open, no password).
2. Connect your phone/PC to **Geelen-Audio**.
3. Open a browser; you may be redirected to the setup page, or go to
   **http://192.168.4.1**.
4. Pick a network, enter the password, and click **Validate & save**. The
   device tries the credentials **without dropping the hotspot**. Wrong
   passwords show `AUTH_FAIL` and stay on the portal. On success it saves
   and reboots into STA.

## WiFi

- **Station mode:** After a successful validate/commit the device joins
  your network. Find its IP (serial log or DHCP list) and open
  **http://\<device-ip\>/**.
- **AP fallback:** Unverified or unreachable credentials start the
  **Geelen-Audio** AP. The reconnect ladder does **not** run while the
  portal is up, so the phone is not kicked off mid-setup.
- Details: [wifi_onboarding.md](wifi_onboarding.md).

## Network Auto-Switch, AirPlay 1 & Spotify Connect

- Fresh 4 MB WROVER builds default to **Snapcast (`Network`)** mode with **Auto-Switch** enabled for **AirPlay 1** (`_raop._tcp:5000`) and **Spotify Connect** (`cspot` Zeroconf, `_spotify-connect._tcp`).
- Casting from Apple AirPlay 1 or the Spotify app pauses Snapclient cleanly without rebooting and returns to Snapcast **8 seconds** after pause/disconnect.
- **DLNA / UPnP** is excluded from Auto-Switch on 4 MB WROVER to keep free internal DRAM healthy; select **DLNA** manually in Web UI **Mode** when needed.

## Bluetooth

- Switch to **Bluetooth** in Web UI **Mode** to pair over BT Classic A2DP (`Pareto Amp` or your **Friendly name**). Volume rocker (AVRCP) stays synced 0–100%.

## Identity / mDNS & EC11 Encoder

- **Overview** and **About → Identity** edit **Friendly name** (synced dynamically to browser `<title>`, Web UI sidebar brand, AirPlay, Spotify, DLNA, and BT) and **Hostname** (`http://<hostname>.local/`). Details: [identity.md](identity.md).
- **EC11 Rotary Encoder** (`GPIO 32/33/14`): rotate adjusts master volume (`±1%`), short press toggles mute.

## Web UI

- **Dashboard:** Volume, source, meters. On Louder the knob and sliders
  move the TAS fader; Amped uses software gain. Optional WS2812 colour and
  brightness live on Overview (`POST /api/led`); pixel count is firmware
  compile-time, not a slider.
- **EQ:** Parametric curve. Amped caps at 10 bands (software, always
  ganged — independent L/R is Louder-only; the Amped cascade is already at
  the Core 1 budget). Louder caps at 15 on-chip; default is one shared L/R
  curve. On Louder, **Unlink L/R** edits channels separately, with **Copy
  L→R / R→L** and **Relink** (uses Left). See [eq.md](eq.md).
- **Wi-Fi:** Validate then commit (same flow as the captive portal).
- **Reset:** Scoped reset via `/api/reset`.

## EQ presets

Presets apply to the live curve (both L/R on Louder when unlinked). A
15-band Louder preset loaded on Amped keeps all bands in storage; only
the first 10 of the **left** curve are applied.

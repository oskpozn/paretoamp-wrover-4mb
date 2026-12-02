# Operating guide

A practical guide for using the ESP32-WROVER (4 MB) Pareto Amp once powered on. To flash the prebuilt 4 MB factory image, see [Using the firmware](using-firmware.md) or [Amped-WROVER 4 MB Wiring & Flashing](hardware/amped-wrover-4mb-wiring-flashing.md). For architecture details, see [Architecture](architecture.md).

## At boot

4 MB WROVER builds omit the voice prompt `.mp3` clips so the Web UI fits in the `832 KB` SPIFFS partition, so boot is silent (`voice-cache: 0 bytes PSRAM`). Fresh devices default to **Snapcast (`Network`)** mode with **AirPlay 1 & Spotify Connect Auto-Switch** enabled, and if no Wi-Fi credentials are saved they start the open onboarding hotspot **`Geelen-Audio`**.

## First-time setup

1. **Power on.** Without saved Wi-Fi credentials, the board starts **`Geelen-Audio`** (open, no password).
2. **Connect your phone or laptop** to `Geelen-Audio` and open the captive sheet or [http://192.168.4.1/](http://192.168.4.1/).
3. **Pick your home 2.4 GHz network**, enter the password, and click **Validate & save**. Credentials are probed without dropping the hotspot.
4. On success, the device reboots onto your home Wi-Fi (`http://geelen-audio.local/` or the router DHCP IP; rename Friendly Name & Hostname under **About → Identity** or **Overview**, updating the browser title and sidebar brand dynamically).

## Switching modes

| Mode | Who plays | Auto-Switch / Notes |
|---|---|---|
| **Snapcast (`Network`)** *(fresh-flash default)* | Snapserver (`:1704`) on your LAN | In-place Auto-Switch (`auto_sw = true`) for **AirPlay 1** & **Spotify Connect** with 8 s grace return; DLNA kept out of Auto-Switch to preserve internal DRAM |
| **AirPlay 1** | Apple AirPlay / `raop` (`_raop._tcp:5000`) | Standalone mode |
| **Spotify Connect** | Spotify app (`cspot` ZeroConf) | Standalone mode |
| **Bluetooth** | Phone over BT Classic A2DP (`Pareto Amp`) | Standalone mode (in all other modes, `esp_bt_mem_release` frees `~68 KB` internal DRAM) |
| **DLNA** | Any UPnP controller (`SSDP:1900`) | Standalone mode (select manually in **Mode**) |
| **Test tone** | On-device generator | Diagnostic / speaker check |

- Switching `AudioSource` persists NVS and **reboots** so DRAM allocations (`esp_bt_mem_release` vs Bluedroid) are rebuilt cleanly.
- **EC11 Rotary Encoder:** rotate adjusts master volume (`±1%` per step); short press toggles mute.

See [audio_modes.md](audio_modes.md) for the full breakdown.

## Pairing Bluetooth

The stack stays **one phone** (`CONFIG_BT_ACL_CONNECTIONS=1`). It is
inquiry-visible only during a **3-minute pairing window** after A2DP
starts, after the phone disconnects, or when you tap **Pair new device**
on Overview. While connected it is connectable but hidden from scan
lists. After the window it is quiet: the last bonded phone can still
reconnect; nobody new will see it in a scan.

1. Put the device in Bluetooth mode. It advertises as the friendly name
   (default `Pareto Amp`).
2. During the pairing window, choose it from the phone's Bluetooth
   settings.
   - Modern phones often use SSP and never ask for a PIN.
   - For legacy PIN_REQ, the PIN is set under **About → Identity**
     (default `1234`). Changing the PIN does not unpair phones;
     **Reset → Bluetooth pairings** does.
   - You will hear a "Pairing" voice prompt while a PIN request is in
     flight.
3. On successful connect, you will hear "Bluetooth connected". The LED
   pairing pulse stops; the device drops out of scan lists.
4. Phone volume keys (AVRCP Target absolute volume) move the amp's
   ganged 0–100% level and persist like the Web UI. On Amped that is
   software gain; on Louder it is the TAS digital fader — the phone icon
   still tracks the same percent. Play/pause stays on the phone (A2DP
   audio-state); this firmware does not handle transport keys.
5. Music plays only AFTER the connect prompt finishes — that is by
   design so you don't lose the first second of a song.

The last paired device is remembered and will reconnect on next
power-on (quiet mode still accepts that bond).

## Snapcast quick-start

1. Set up snapserver somewhere on your LAN. A Raspberry Pi running
   `snapserver` + `librespot` (for Spotify) is a popular choice.
2. In the Web UI, set Mode to Snapcast and enter your snapserver host /
   port. Default port is `1704` (the audio stream port; not 1705 which
   is the JSON-RPC control channel).
3. The snap task reconnects automatically when you save host/port — no
   reboot needed.

## DLNA / UPnP

DLNA is always available when `dlna_enabled` is on, regardless of the
selected mode (except test tone). To play to the device:

1. From your phone or laptop, open a DLNA controller app and choose
   `Pareto Amp` (or whatever you renamed it to).
2. Pick a track and hit Play. The device acknowledges within a second.
3. Volume / pause / next-track all work through standard UPnP
   AVTransport / RenderingControl actions.

A DLNA `Play` arriving during the boot mode clip waits up to 15 s for
the prompt to finish before starting music — so the user always gets
the spoken mode confirmation.

## Troubleshooting

### "I don't hear the boot prompts"

- Check Voice Feedback in the Web UI Settings page; if it is off, no
  prompts are spoken.
- Check the amp enable line — GPIO 13 must go HIGH within ~50 ms of
  I2S init. If you are seeing audio later but not at boot, this might
  be a hardware mod issue.
- Boot prompts play as soon as the PCM cache is ready (no Bluedroid
  settle delay). If you only hear silence past 10 s, look at the serial
  log for `voice-fb` warnings.

### "Bluetooth connects but I don't hear music"

- Did you hear "Bluetooth connected" first? If yes, the prompt path
  works; check that the phone is actually streaming (and not muted on
  the phone side).
- If you hear nothing after the connect prompt, look at the serial log
  for `A2DP Audio state: 1` (started). No started → the phone is not
  streaming yet.
- If the prompt is also missing, the boot pair may still be in flight —
  wait 10 s and try again.

### "192.168.4.1 doesn't load"

- Make sure your phone is connected to `Geelen-Audio` (not your home
  Wi-Fi). Most phones automatically switch to the network that has
  Internet, which is the wrong direction here — turn cellular data off
  while you set up.
- Try the URL of any HTTP site (e.g. `http://example.com/`); the
  captive DNS will redirect to the setup page.
- If your OS is iOS / Android and refuses to follow the captive prompt,
  go directly to `http://192.168.4.1/` once connected to the AP — that
  is the full SPA, not only the Wi-Fi sheet.

### "Wi-Fi keeps falling back to AP"

- Double-check the saved password. ESP32 does not log the wrong-password
  error very loudly; on the SETUP HTML page you can re-enter it.
- 5 GHz-only networks will not work (this is an ESP32, 2.4 GHz only).
- If your router's 2.4 GHz radio is on a non-default channel (12 / 13)
  and you are in a country where the ESP32 region is locked to 1–11,
  STA association fails silently. Move the AP to channel 1 / 6 / 11.

### "Sound is glitchy / pulsing"

- Test-tone log sweep stuttered briefly in earlier firmware; current
  builds use a fast multiplicative step that should not stutter on a
  healthy board. If it does, check CPU usage with `/api/system/metrics`.
- Snapcast jitter usually comes from the network — wired backhaul
  to the snapserver is the easiest fix.
- Bluetooth pulsing tends to be coexistence with 2.4 GHz Wi-Fi. Move
  the device away from the router or switch the AP to channel 1 if
  the router defaults to channel 6 / 11.

### "Mode change didn't take effect"

The device reboots after any mode change. If you are on the Web UI you
will see a brief "device is restarting" indication; wait ~5 s and
reload. The boot prompts will tell you which mode it landed in.

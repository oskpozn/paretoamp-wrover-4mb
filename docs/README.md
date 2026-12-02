# Pareto Amp — Documentation

This directory documents the Pareto Amp firmware (from [geelen.audio](https://geelen.audio)) that runs on the Amped-ESP32 and related boards: how
the audio pipeline is wired together, how the device onboards onto Wi-Fi,
which spoken prompts you can expect to hear, and how to build / flash / extend
the project.

If you are operating the device, start with the **Operating guide**. If you
are diving into the code, start with **Architecture**.

## Contents

### Operations

- [Using the firmware](using-firmware.md) — [oskpozn/paretoamp-wrover-4mb](https://github.com/oskpozn/paretoamp-wrover-4mb) prebuilt 4 MB factory image (`firmware/`), `esptool` `0x0` flashing, first-boot hotspot.
- [Operating guide](operating_guide.md) — first-time setup, Snapcast + AirPlay 1 / Spotify Auto-Switch, standalone DLNA & Bluetooth, EC11 encoder, troubleshooting.
- [User guide](user-guide.md) — quick user reference (Network Auto-Switch, AirPlay 1, Spotify Connect, Bluetooth, Identity/mDNS, EQ presets).
- [Changelog](changes.md) — consolidated WROVER 4 MB notes (merged from `CHANGES-AUTOSWITCH-DLNA-AIRPLAY.md` & `CHANGES-SPOTIFY-WROVER-4MB.md`).
- [Manual test matrix](manual-test-matrix.md) — checklist for verifying a
  build before flashing.

### How it works

- [Architecture](architecture.md) — Core 0 / Core 1 task graph, `750/150 ms` ring buffer, `cspot` / BT DRAM reclaim & PSRAM stack offloads, `AudioArbitrator`. Diagrams included.
- [Control plane](control_plane.md) — Geelen event bus, supervisor +
  watchdog, Mode Manager FSM, Wi-Fi reconnect ladder, BT coex
  preference, push-based SPA state. Diagrams included.
- [Audio modes](audio_modes.md) — `Network`/Snapcast + Auto-Switch (`AirPlay 1` & `Spotify`), `Bluetooth`, `Dlna` (manual), `TestTone`, and reboot semantics.
- [Voice prompts](voice_prompts.md) — prompt FSM (note: 8 voice `.mp3` clips are omitted on 4 MB WROVER builds to fit the `832 KB` SPIFFS partition).
- [Wi-Fi onboarding](wifi_onboarding.md) — validate-then-commit, AP
  fallback, reconnect ladder, captive HTML, `/wifi` SPA page.
- [EQ](eq.md) — single-layer PEQ, O2 software cascade vs TAS5825M hardware backends.
- [HAL](hal.md) — compile-time board selector and DAC interface.
- [Identity](identity.md) — device name, hostname, mDNS, MAC override.
- [Board variants](board_variants.md) — 4 MB WROVER (`paretoamp-wrover-4mb`) vs 16 MB S3 (`paretoamp-S3N16R8`).
- [Roadmap](roadmap.md) — shipped milestones and remaining follow-ups.

### Reference

- [REST API](api.md) — endpoint reference (canonical schema
  lives in [`web/api/openapi.yaml`](../pareto-amp/web/api/openapi.yaml)
  and renders at `/docs` on the device).
- [Hardware variants](hardware/README.md) — pinout index, [Amped-WROVER 4 MB Wiring & Flashing](hardware/amped-wrover-4mb-wiring-flashing.md), and [hardware.md](hardware.md).
- [Licensing](licensing.md) — firmware licence and third-party inventory.

### Development

- [Development](development.md) — PlatformIO env, build / flash / factory
  images, SemVer tags, native test, adding SPIFFS audio, OpenAPI workflow.

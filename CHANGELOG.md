# Changelog

## 1.1.0 — 2027-01-01

**Before upgrading**, add `ww_web_password` to `secrets.yaml` and keep the existing `ww_api_key`. Update the YAML and component together.

- Require encrypted ESPHome OTA and HTTP Digest for the web interface (user `admin`). Reserve browser uploads for fallback AP recovery.
- Listen only when Ambilight is selected and the lamp is on. Optionally restrict UDP to one IPv4 sender with `udp_from`.
- Hold the last frame across short Wi-Fi interruptions and discard stale timing samples on reconnect or failed acquisition.
- Clear latched colors at startup, tolerate isolated DMA misses, bound SPI waits and report output faults.
- Idle the output timer for steady whole levels, update only affected color curves and remove per-frame logging and timing counters.
- Fix touch adjustment at both brightness limits, save stream brightness in 1% steps and keep the Breathing effect running over long sessions.
- Validate the chip, SPI pin conflicts, light count and timing bounds. Extend host tests for UDP, color, touch and rendering.

## 1.0.0 — 2026-12-20

Initial release of the standalone ESPHome firmware for Action / LSC Wall Washer (3225769).

- Control all three RGB zones through Home Assistant, the local web interface or the touch button.
- Receive UDP RAW from HyperHDR and other compatible senders, with automatic fallback to the saved light color.
- Apply color calibration, fixed-point smoothing, adaptive interpolation and scene-cut acceleration.
- Select the output rate automatically and provide independent dithering controls for steady light and Ambilight.
- Provide local effects, touch gestures and source diagnostics.

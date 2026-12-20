# Changelog

## 1.0.0 — 2026-12-20

Initial release of the standalone ESPHome firmware for Action / LSC Wall Washer (3225769).

- Control all three RGB zones through Home Assistant, the local web interface or the touch button.
- Receive UDP RAW from HyperHDR and other compatible senders, with automatic fallback to the saved light color.
- Apply color calibration, fixed-point smoothing, adaptive interpolation and scene-cut acceleration.
- Select the output rate automatically and provide independent dithering controls for steady light and Ambilight.
- Provide local effects, touch gestures and source diagnostics.

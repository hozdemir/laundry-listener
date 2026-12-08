# washing-machine-tune-detection

A small ESP32-C3 device that listens for the end-of-cycle beep of a washing
machine or dryer and sends a notification to Home Assistant, ntfy or Telegram.

The device is an ESP32-C3 SuperMini and an INMP441 I2S microphone wired
together, with no PCB, in a 3D-printed case. The firmware is ESPHome with one
small external component.

## Licenses

- Firmware, tools and docs: [MIT](LICENSE)
- Case design (CAD, STEP, STL): [CERN-OHL-P v2](LICENSE-HARDWARE)

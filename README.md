# washing-machine-tune-detection

A small ESP32-C3 device that listens for the end-of-cycle beep of a washing
machine or a dryer, works out which machine finished, and tells you through
Home Assistant, ntfy or Telegram.

![The case, assembled](docs/images/case-iso.svg)

- **About 4 USD of parts.** An ESP32-C3 SuperMini, an INMP441 microphone and
  five wires. No PCB.
- **Small.** The printed case is 27 × 42 × 11 mm. It mounts with magnets, a
  screw or tape.
- **Tells machines apart.** Each machine gets a profile: beep frequency,
  length, gap and count. Melodies work too.
- **Learns your machines.** Turn on learn mode, let the machine beep, and copy
  the logged values. Or analyze a phone recording with
  `tools/beep_analyze.py`.
- **Does not miss the end.** If no beep is heard, a fallback reports when the
  room goes quiet after a long noisy period.
- **ESPHome.** The firmware is one YAML file and one small external
  component.

## Get started

1. Buy the parts in the [bill of materials](docs/bom.md).
2. Print the case from [`cad/`](cad/README.md).
3. Solder the boards with [the wiring guide](docs/wiring.md).
4. Flash, calibrate and connect notifications with
   [the setup guide](docs/setup.md).

## How it works

The microphone delivers 16 kHz audio. For each profile frequency, a Goertzel
filter checks every 16 ms frame for a tone. A state machine per profile
matches the tones against the expected pattern, and a full match triggers the
notification. [The design notes](docs/design.md) explain the pipeline, the
data shapes and the trade-offs.

## Repository layout

| Path | Contents |
|---|---|
| `firmware/laundry-listener.yaml` | The device configuration. Start here. |
| `firmware/components/beep_detector/` | The ESPHome component. `beep_core.*` holds the detector itself, with no ESPHome dependency. |
| `tools/beep_analyze.py` | Finds beeps in a WAV recording and prints a profile. |
| `tests/` | Host tests for the detector and the analyzer. Run `tests/run.sh`. |
| `cad/` | Parametric CadQuery case model, fit checks, and exported STEP and STL files. |
| `docs/` | Bill of materials, wiring, setup and design notes. |

## Status

The detector passes its host tests on synthesized audio, and the firmware
builds for the ESP32-C3. The case passes its fit checks in CAD. None of it
has run on real hardware yet. Some board dimensions in `cad/case.py` are
marked `guess`. Measure your boards before you print.

## Licenses

- Firmware, tools and docs: [MIT](LICENSE)
- Case design (CAD, STEP, STL): [CERN-OHL-P v2](LICENSE-HARDWARE)

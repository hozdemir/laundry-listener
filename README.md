<p align="center">
  <img src="docs/images/hero.png" alt="Laundry Listener: a small blue-lidded case held by magnets on the side of a washing machine, hearing the end-of-cycle beep" width="100%">
</p>

<p align="center">
  <a href="https://github.com/hozdemir/laundry-listener/actions/workflows/tests.yml"><img alt="Tests" src="https://github.com/hozdemir/laundry-listener/actions/workflows/tests.yml/badge.svg"></a>
  <img alt="ESPHome" src="https://img.shields.io/badge/ESPHome-2026.6-000000?logo=esphome&logoColor=white">
  <img alt="ESP32-C3" src="https://img.shields.io/badge/board-ESP32--C3%20SuperMini-E7352C?logo=espressif&logoColor=white">
  <img alt="Home Assistant" src="https://img.shields.io/badge/Home%20Assistant-ready-41BDF5?logo=homeassistant&logoColor=white">
  <img alt="Parts cost" src="https://img.shields.io/badge/parts-%E2%89%88%204%20USD-2ea44f">
  <img alt="Firmware license: MIT" src="https://img.shields.io/badge/firmware-MIT-blue">
  <img alt="Hardware license: CERN-OHL-P v2" src="https://img.shields.io/badge/hardware-CERN--OHL--P%20v2-blue">
</p>

<p align="center">
  <b>Your washer and dryer already tell you when they finish. This device listens.</b><br>
  An ESP32-C3 and a tiny digital microphone in a 23 × 46 × 12 mm printed case.<br>
  It hears the end-of-cycle beep, works out which machine made it, and sends you a message.
</p>

<p align="center">
  <a href="#build-one">Build one</a> ·
  <a href="#how-it-works">How it works</a> ·
  <a href="docs/setup.md">Setup guide</a> ·
  <a href="docs/design.md">Design notes</a>
</p>

---

## Why this exists

Smart plugs that watch power draw need one plug per machine and a guess at
the thresholds. Vibration sensors fall off. But every machine already
announces the end of its cycle with a beep. One small microphone between two
machines can hear both, and tell them apart by pitch and rhythm.

## Features

<table>
  <tr>
    <td width="50%" valign="top">
      <h3>🎯 Knows which machine</h3>
      Each machine gets a profile: beep frequency, length, gap and count.
      The washer and the dryer can stand side by side, and the other
      machine's beeps do not break a match in progress.
    </td>
    <td width="50%" valign="top">
      <h3>🎵 Plain beeps and melodies</h3>
      A plain beep is a profile with <code>beeps: 3</code>. A melody is a
      list of notes. Both use the same matcher.
    </td>
  </tr>
  <tr>
    <td valign="top">
      <h3>👂 Learns your machines</h3>
      Turn on <b>Learn mode</b>, let the machine beep twice, and press
      <b>Save</b>. The profile is kept on the device, no reflash needed. Or
      record the beep with a phone and let <code>tools/beep_analyze.py</code>
      write the profile for you.
    </td>
    <td valign="top">
      <h3>🛟 Does not miss the end</h3>
      If no beep is heard, a fallback reports when the room goes quiet
      after a long, noisy run. It stays silent when a beep already
      reported the same cycle.
    </td>
  </tr>
  <tr>
    <td valign="top">
      <h3>📣 Notifies anywhere</h3>
      Home Assistant events and entities, <a href="https://ntfy.sh">ntfy</a>
      push and Telegram messages. ntfy and Telegram work without Home
      Assistant.
    </td>
    <td valign="top">
      <h3>🪶 Tiny and cheap</h3>
      About 4 USD of parts, no PCB, five wires. The parametric case closes
      with a stepped, snap-fit lid, prints without supports or a brim, and
      mounts with magnets, an M3 screw or tape. Mount it upright with the
      USB-C end down, and the cable hangs straight down.
    </td>
  </tr>
</table>

## The case

<table>
  <tr>
    <td align="center" width="50%"><img src="docs/images/render-closed.png" alt="Closed case with sound port and USB-C port"><br><sub>Closed. Sound port in the lid, a receptacle-sized USB-C hole at the end.</sub></td>
    <td align="center" width="50%"><img src="docs/images/render-exploded.png" alt="Exploded view of base, board, microphone and lid"><br><sub>Exploded. The board sits in the base, the microphone in the lid.</sub></td>
  </tr>
  <tr>
    <td align="center" colspan="2"><img src="docs/images/case-section-mic.svg" alt="Section through the sound port" width="60%"><br><sub>Section. Stepped lid joint, funnel port, gasket, microphone, magnets.</sub></td>
  </tr>
</table>

The model is a [CadQuery](https://cadquery.readthedocs.io) script: every size
is a commented number at the top of [`cad/case.py`](cad/case.py). Change a
number, run the script, and new STEP and STL files appear in `cad/out/`. A
check script proves that the boards still fit, and `cad/render.py` redraws
these pictures. See
[the case guide](cad/README.md).

## Build one

### 1. Get the parts

| Part | Approx. price |
|---|---|
| ESP32-C3 SuperMini | 2.00 USD |
| INMP441 I2S microphone module | 1.50 USD |
| Thin silicone wire, about 30 cm | 0.10 USD |
| PLA or PETG, about 6 g | 0.15 USD |
| *Optional:* two 8 × 4 mm magnets, an M3 screw, foam tape | |

Details in the [bill of materials](docs/bom.md).

### 2. Wire it

<img align="right" src="docs/images/wiring.svg" alt="Wiring diagram" width="420">

| INMP441 | SuperMini |
|---|---|
| VDD | 3V3 |
| GND | GND |
| SCK | GPIO4 |
| WS | GPIO3 |
| SD | GPIO1 |
| L/R | GND (jumper) |

All five wires land on one header row. Soldering tips are in
[the wiring guide](docs/wiring.md).

<br clear="right">

### 3. Print the case

Slice `cad/out/case_base.stl` and `cad/out/case_lid.stl`. No supports are
needed: the lid is already flipped. Measure your boards first, because some
sizes in `cad/case.py` are marked `guess`.

### 4. Flash and teach

```sh
python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
cp firmware/secrets.example.yaml firmware/secrets.yaml   # then fill it in
.venv/bin/esphome run firmware/laundry-listener.yaml
```

Open `http://laundry-listener.local` and teach it each machine:

1. Turn on **Learn mode**.
2. Let the washer play its signal twice. **Learned signal** shows the profile
   once two plays agree, for example `3 x 2734 Hz, 250-570 ms`.
3. Press **Save learned as Washer**. **Washer profile** now ends in
   `(learned)`.
4. Repeat for the dryer, then turn **Learn mode** off.

The profiles are kept in flash, so they survive reboots and firmware updates.

The [setup guide](docs/setup.md) covers each step, including melody
profiles and tuning the fallback.

### 5. Get notified

Turn on any mix of channels:

| Channel | How |
|---|---|
| **Home Assistant** | Add the device, allow it to perform actions, and import the blueprint below. |
| **ntfy** | Set `ntfy_url` in `secrets.yaml` and `ntfy_enabled: "true"`. |
| **Telegram** | Set `telegram_url` and `telegram_chat_id`, and `telegram_enabled: "true"`. |

[![Open your Home Assistant instance and import the blueprint.](https://my.home-assistant.io/badges/blueprint_import.svg)](https://my.home-assistant.io/redirect/blueprint_import/?blueprint_url=https%3A%2F%2Fgithub.com%2Fhozdemir%2Flaundry-listener%2Fblob%2Fmain%2Fblueprints%2Flaundry_finished.yaml)

The blueprint notifies the phones you pick. Its message is a template, so you
can change the wording or the language.

## How it works

```mermaid
flowchart LR
    mic["🎙️ INMP441<br/>16 kHz audio"] --> frames["16 ms frames"]
    frames --> g1["Goertzel<br/>washer frequency"]
    frames --> g2["Goertzel<br/>dryer frequency"]
    g1 -- tone events --> m1["Washer<br/>pattern matcher"]
    g2 -- tone events --> m2["Dryer<br/>pattern matcher"]
    m1 -- match --> notify(["notify"])
    m2 -- match --> notify
    frames --> level["Sound level"] --> fb["Fallback:<br/>loud, then quiet"] --> notify
    notify --> ha["Home Assistant"]
    notify --> ntfy["ntfy"]
    notify --> tg["Telegram"]
```

1. **Tone tracking.** For each profile frequency, a Goertzel filter measures
   how much of each 16 ms frame's energy sits at that frequency. A Goertzel
   filter is a one-bin DFT. It is fixed-point, so it runs well on the
   ESP32-C3, which has no FPU.
2. **Pattern matching.** Each profile has a small state machine
   (`Idle → InProgress → Cooldown`). A tone of the right length moves it
   forward. A wrong tone or a long gap resets it.
3. **Notify.** One ESPHome script sends every message, so all channels say
   the same thing.

The detector core is plain C++ with no ESPHome dependency, so it is tested
on your computer with synthesized audio. The [design notes](docs/design.md)
cover the data shapes, the state table and the trade-offs.

### Tested

| Check | Result |
|---|---|
| Host tests (`tests/run.sh`) | Beeps found at 0 dB SNR (6 dB louder noise with the experimental `min_snr`). No false matches in 60 s of noise and drum sound, 3 min of loud noise right around the beep frequencies, a steady whine at the beep frequency or bursts of loud noise. Interleaved washer and dryer beeps are kept apart. Phone recordings of real machines are detected from -20 to +30 dB. |
| Firmware build for ESP32-C3 | RAM 14 %, flash 64 % |
| Case fit checks (`cad/check_case.py`) | Pass on the defaults and on seven parameter variants |

### Tested machines

The prototype runs next to these machines. Their recordings are in
[`tests/recordings`](tests/recordings) and the host tests play them.

| Machine | Model | End-of-cycle signal | Learned profile |
|---|---|---|---|
| Washer | Bosch WGB256A9NL | Ding-dong: 1857 Hz, then 2568 Hz ringing out | `2 notes: 1857 2569 Hz` |
| Dryer | Bosch WTR85V00 | Three beeps of about 1 s at 2395 Hz | `3 x 2395 Hz, 470-2110 ms` |

Got another model working? A pull request with its profile, or a short
recording, helps the next person.

## Repository layout

```
firmware/
  laundry-listener.yaml        device config, start here
  secrets.example.yaml         copy to secrets.yaml
  components/beep_detector/    ESPHome component; beep_core.* is the detector
blueprints/                    Home Assistant notification blueprint
tools/beep_analyze.py          find beeps in a WAV, print a profile
tests/                         host tests; run tests/run.sh
  recordings/                  phone recordings of real machines
cad/
  case.py                      parametric case model
  check_case.py                fit checks
  render.py                    shaded renders for the docs
  out/                         STEP and STL files
docs/                          BOM, wiring, setup, design notes
```

## Contributing

Issues and pull requests are welcome, especially:

- profiles for specific washer and dryer models,
- measured board dimensions that replace the `guess` values in `cad/case.py`,
- photos of a finished build.

Before you open a pull request, run `tests/run.sh`. If you changed the case,
also run `.venv/bin/python cad/check_case.py`.

## License

- Firmware, tools and docs: [MIT](LICENSE)
- Case design (CAD, STEP, STL): [CERN-OHL-P v2](LICENSE-HARDWARE)

# Set up the device

This guide takes a wired, assembled device to working notifications. Wire it
first with [the wiring guide](wiring.md), and print the case from
[`cad/`](../cad/README.md).

## Set up the tools

You need Python 3.11 or newer. From the repository root, run:

```sh
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
```

This installs ESPHome, CadQuery and numpy into `.venv/`. If you already use
the ESPHome add-on in Home Assistant, you can skip this and copy the
`firmware/` folder into the add-on's config folder instead.

## Flash the firmware

1. Copy the secrets template and fill it in:

   ```sh
   cp firmware/secrets.example.yaml firmware/secrets.yaml
   ```

   Generate `api_encryption_key` with `openssl rand -base64 32`.
2. Connect the SuperMini to your computer with a USB-C data cable.
3. Build and flash:

   ```sh
   .venv/bin/esphome run firmware/laundry-listener.yaml
   ```

   Pick the USB serial port when ESPHome asks.
4. If the port does not appear, hold **BOOT**, plug in the cable, then release
   **BOOT**. This forces the download mode.

Later updates go over Wi-Fi with the same command.

If the device cannot join Wi-Fi, it opens an access point named
`Laundry Listener Setup`. Connect to it with your phone and enter the Wi-Fi
details in the page that opens.

## Teach it your machines

The `washer_*` and `dryer_*` values in `firmware/laundry-listener.yaml` are
placeholders. Replace them with your machines' real beeps.

### With learn mode

1. Place the device where it will live, next to the machines. Mount it
   upright with the USB-C end facing down and the lid facing into the room.
2. Open the device's page at `http://laundry-listener.local`. It shows the
   live log and the switches. You can also run
   `.venv/bin/esphome logs firmware/laundry-listener.yaml`.
3. Turn on the **Learn mode** switch, on the device's page or in Home
   Assistant.
4. Make the washer beep. Most machines beep when you press a button, but the
   end-of-cycle signal is often different, so wait for a real cycle end if you
   can.
5. Read the lines that learn mode logs:

   ```
   [beep_detector] learn: tone 2734 Hz, 412 ms, gap 588 ms
   ```

6. Repeat for the dryer, then turn **Learn mode** off.

### With a phone recording

1. Record the end-of-cycle signal with a phone, close to the machine.
2. Save or convert the recording to WAV.
3. Run the analyzer:

   ```sh
   .venv/bin/python tools/beep_analyze.py recording.wav
   ```

The analyzer prints each tone and a ready-made profile.

### Enter the values

Set these substitutions for each machine at the top of
`firmware/laundry-listener.yaml`:

| Substitution | Value |
|---|---|
| `washer_frequency` | The logged frequency, for example `2734Hz`. |
| `washer_beeps` | How many beeps the signal has. |
| `washer_min_duration` | About 0.7 × the logged length. |
| `washer_max_duration` | About 1.3 × the logged length, plus 30 ms. |

The dryer uses the same keys with `dryer_`. Flash again after you edit them.

The two frequencies must be at least 62.5 Hz apart. If they are closer,
`esphome config` fails with a message that says so. In that case the device
cannot tell the machines apart by pitch. Delete one profile and rename the
other to something like `Laundry`.

### Melodies

For a machine that plays a melody, replace the shorthand with a list of notes
in the profile. The analyzer prints this form when it finds different
frequencies:

```yaml
    - name: Washer
      notes:
        - { frequency: 2093Hz, min_duration: 120ms, max_duration: 260ms }
        - { frequency: 2637Hz, min_duration: 120ms, max_duration: 260ms }
        - { frequency: 3136Hz, min_duration: 250ms, max_duration: 520ms }
      max_gap: 400ms
```

## Tune the fallback

The fallback sends "A machine finished" when the room was loud and then went
quiet, in case a beep was missed.

1. Watch the **Sound level** sensor through one cycle, on the device's page
   or in Home Assistant.
2. Set `run_level` between the idle level and the level during washing.
3. Set `quiet_time` longer than the longest pause in your machine's program,
   so a soak phase does not count as the end.

To turn the fallback off, set `run_level` to `"0"`.

## Turn on notifications

### Home Assistant

1. Add the device in **Settings > Devices & services**. Home Assistant finds
   it on the network. Enter the `api_encryption_key` when asked.
2. On the device page, open **Configure** and turn on **Allow the device to
   perform Home Assistant actions**.

Each machine appears as an event entity, and every message fires an
`esphome.laundry_finished` event. This automation sends it to your phone:

```yaml
alias: Laundry finished
triggers:
  - trigger: event
    event_type: esphome.laundry_finished
actions:
  - action: notify.mobile_app_your_phone
    data:
      title: Laundry
      message: "{{ trigger.event.data.machine }} finished"
```

Replace `notify.mobile_app_your_phone` with your phone's notify action.

### ntfy

1. Install the ntfy app and subscribe to a long, random topic name. Anyone who
   knows the name can read the messages.
2. Set `ntfy_url` in `firmware/secrets.yaml`, for example
   `https://ntfy.sh/laundry-k3j9x2m4q`.
3. Set `ntfy_enabled: "true"` in `firmware/laundry-listener.yaml` and flash.

### Telegram

1. Create a bot with [@BotFather](https://t.me/BotFather) and copy its token.
2. Send any message to your bot. Then open
   `https://api.telegram.org/bot<token>/getUpdates` and copy `chat.id`.
3. Set `telegram_url` to `https://api.telegram.org/bot<token>/sendMessage`
   and `telegram_chat_id` in `firmware/secrets.yaml`.
4. Set `telegram_enabled: "true"` in `firmware/laundry-listener.yaml` and
   flash.

ntfy and Telegram work without Home Assistant.

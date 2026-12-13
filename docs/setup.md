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
placeholders. Teach the device the real beeps with learn mode, or enter them
in the YAML from a phone recording.

### With learn mode

1. Place the device where it will live, next to the machines. Mount it
   upright with the USB-C end facing down and the lid facing into the room.
2. Open the device's page at `http://laundry-listener.local`. It shows the
   live log, the switches and the buttons. Everything below also works from
   Home Assistant. The page has no password by default; to add one, uncomment
   `auth` under `web_server` in `laundry-listener.yaml` and set `web_username`
   and `web_password` in `secrets.yaml`.
3. Turn on the **Learn mode** switch. The blue LED on the board blinks slowly
   while learn mode is on; it shows through a small hole in the lid.
4. Make the washer play its signal twice, for example by playing a phone
   recording of it twice. Most machines beep when you press a button, but the
   end-of-cycle signal is often different, so use a real cycle end if you can.
   The log shows one line per tone:

   ```
   [beep_detector] learn: tone 2734 Hz, 412 ms, gap 588 ms, -21 dB
   ```

5. Check **Learned signal**. After one play it shows
   `heard once: ...; play it again`. A profile is only made when the last play
   matches an earlier one, so one bad hearing cannot become the profile. Then
   it shows the profile, for example `3 x 2734 Hz, 250-570 ms` or
   `3 notes: 2093 2637 3136 Hz`. If it shows `plays differ: ...`, play the
   signal again. If it shows too many or too few beeps, check the log: a play
   is the run of beeps after a long pause.
6. Press **Save learned as Washer**. **Washer profile** now ends in
   `(learned)` and the device uses it at once.
7. Repeat for the dryer, then turn **Learn mode** off.

The learned profiles are kept in flash and survive reboots and firmware
updates. They replace the YAML values of the machine with the same name, so
renaming a machine in the YAML drops its learned profile. **Forget learned
Washer** brings the YAML values back.

To test a profile, turn on **Debug mode** and play the signal. Normally a
machine notifies once and then ignores its signal for `cooldown` (10
minutes); in debug mode every play is detected and notifies again. Debug
mode turns itself off on a reboot.

If a signal is missed, look at **Near miss**. It shows the last signal that
matched part of a profile and then broke off, and why, for example
`Washer: note 2 of 2 lasted 20 ms, expected at least 70 ms`. A note that is
too short or too long usually means the profile was learned from a
recording or in a different spot: learn it again from the machine itself.

If the save fails, the log says why. The most common reason is that the two
machines beep less than 62.5 Hz apart, so the device cannot tell them apart.
In that case, keep one profile and give it a name like `Laundry`.

### With a phone recording

1. Record the end-of-cycle signal with a phone, close to the machine.
2. Save or convert the recording to WAV.
3. Run the analyzer:

   ```sh
   .venv/bin/python tools/beep_analyze.py recording.wav
   ```

The analyzer prints each tone and a ready-made profile.

### Enter the values by hand

To put a profile in the YAML instead, for example from a phone recording or
to share it, set these substitutions for each machine at the top of
`firmware/laundry-listener.yaml`:

| Substitution | Value |
|---|---|
| `washer_frequency` | The frequency, for example `2734Hz`. |
| `washer_beeps` | How many beeps the signal has. |
| `washer_min_duration` | About 0.5 × the beep length. |
| `washer_max_duration` | About 2 × the beep length, plus 30 ms. |

The dryer uses the same keys with `dryer_`. Flash again after you edit them.
A learned profile wins over these values: press **Forget learned ...** to use
them.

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
   The quiet parts of the wash count, not only the spin. In one room the
   idle level was -84 dB and washing was -56 to -65 dB, so `run_level` is
   `"-70"`. A TV or a conversation that stays above it for `run_min_time`
   and then stops also counts as a machine finishing.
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
`esphome.laundry_finished` event with the machine's name in `machine`.

The easiest way to get a push notification is the blueprint:

[![Open your Home Assistant instance and import the blueprint.](https://my.home-assistant.io/badges/blueprint_import.svg)](https://my.home-assistant.io/redirect/blueprint_import/?blueprint_url=https%3A%2F%2Fgithub.com%2Fhozdemir%2Flaundry-listener%2Fblob%2Fmain%2Fblueprints%2Flaundry_finished.yaml)

1. Click the button, or go to **Settings > Automations & scenes >
   Blueprints**, choose **Import blueprint** and paste
   `https://github.com/hozdemir/laundry-listener/blob/main/blueprints/laundry_finished.yaml`.
2. Choose **Create automation** on the blueprint, pick your phones and save.

The message is a template where `{{ machine }}` is the machine's name. To
write it in another language, map the names, for example:

```jinja
{{ {'Washer': 'Çamaşır makinesi', 'Dryer': 'Kurutma makinesi'}.get(machine, machine) }} bitti
```

Keep the names in the firmware as they are: the learned profiles are stored
under them.

To write the automation yourself instead:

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

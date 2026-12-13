# How the detector works

This page explains how the device turns microphone audio into a "the washer
finished" notification, and why it is built this way. For wiring and setup, see
the [README](../README.md).

## The problem

Most washing machines and dryers play a short signal when a cycle ends. Some
play a melody. Many, including cheap ones, play a plain beep: one frequency,
repeated a few times. The two machines often stand next to each other, so one
microphone hears both. The device must say which machine finished, and it must
ignore speech, music, the spin cycle and the other machine.

A plain beep carries three things that tell machines apart:

- its **frequency**, such as 2.7 kHz or 4 kHz,
- the **length** of each beep and of the gaps between beeps,
- the **number** of beeps.

The detector matches all three. Two machines that beep at the same frequency,
with the same timing, cannot be told apart by sound. In that case the device
still reports that a machine finished.

## Pipeline

Audio flows through four stages. Each stage has one job and one data type.

```
I2S mic ──► frames ──► ToneTracker (one per frequency) ──► ToneEvent
                                                            │
                         PatternMatcher (one per profile) ◄─┘
                                       │
                                       ▼
                              on_detected trigger ──► notify script
```

1. **Frames.** The microphone delivers 16 kHz mono samples. The detector cuts
   them into frames of 256 samples (16 ms).
2. **ToneTracker.** For each distinct profile frequency, a Goertzel filter
   measures how much of the frame's energy sits at that frequency. A Goertzel
   filter is a single-bin DFT: it costs a few multiply-adds per sample, which
   fits the ESP32-C3's lack of a floating-point unit. A frame counts as "tone
   on" when the frame is loud enough (`min_level`, in dBFS) and the tonal ratio
   is above `tonality`. In a loud room, for example with the dryer running
   while the washer beeps, the beep holds too small a share of the frame for
   that. An experimental second test, off by default, helps there: with
   `min_snr` set (10 dB, say), a frame also counts when the tone stands that far above
   that frequency's own noise floor and still holds 5% of the frame. The floor
   follows the quietest recent power at that frequency, smoothed over four
   frames: it drops at once and rises 3 dB per second, so a running machine or
   a steady whine raises it while a beep is too short to. Without the
   smoothing the floor would sit in the deepest dips of the noise, and loud
   noise around the beep frequency would pass for beeps. At 10 dB, simulated
   noise concentrated around 2.2 kHz gave no false match in two hours. The 5% keeps bursts of broadband noise out:
   white noise puts about 1% in one bin. It is off by default because next to
   a real Bosch washer at 10 dB the splashing of the wash came in bursts: the
   floor dropped in each pause, and the next splash stood 10 dB above it at
   1857 Hz, the washer's first note. That made many near misses and one false
   match within an hour. The tracker bridges dropouts of up to
   `release_frames` frames. When a tone ends, the tracker emits a `ToneEvent`.
3. **PatternMatcher.** Each profile owns a small state machine that walks
   through the profile's notes. A matching tone advances it. A wrong tone or
   a gap longer than `max_gap` resets it. When the last note matches, the
   profile fires and then ignores further matches for `cooldown`. In a
   profile of two or more notes, the last note only needs its minimum length:
   a chime's final note rings out for as long as the room lets it, which in a
   quiet room is far longer than when it was learned from a phone.
4. **Notify.** The ESPHome YAML turns each match into Home Assistant, ntfy and
   Telegram messages.

Time comes from the sample count, not from the wall clock. The same audio
always gives the same events, so the host tests are deterministic.

## Data shapes

The core is plain C++ in `firmware/components/beep_detector/beep_core.h`. It
has no ESPHome dependency, so the tests compile it on a laptop.

```cpp
namespace beep {

struct Note {            // one expected tone
  float freq_hz;
  uint32_t min_ms;
  uint32_t max_ms;
};

struct Profile {         // one machine
  std::string name;
  std::vector<Note> notes;
  uint32_t max_gap_ms;   // longest silence allowed between two notes
  uint32_t cooldown_ms;  // ignore repeats after a match
};

struct ToneEvent {       // one finished tone on one frequency channel
  uint8_t channel;
  uint32_t start_ms;
  uint32_t duration_ms;
};

struct LearnedTone {     // one tone heard in learn mode
  float freq_hz;
  uint32_t start_ms;
  uint32_t duration_ms;
  uint32_t gap_ms;       // since the previous learned tone ended
};

struct DetectorConfig {  // sample_rate, frame_size, min_level, tonality, min_snr, release_frames
  ...
};

}  // namespace beep
```

A plain-beep profile and a melody profile are the same type. In YAML,
`beeps: 3` with one `frequency` expands into three identical notes. A melody
lists its notes one by one. The expansion happens once, in the ESPHome config
validation, so the C++ only knows about notes.

Profiles that share a frequency share one `ToneTracker` channel. Frequencies
closer than one Goertzel bin (`sample_rate / frame_size`, 62.5 Hz at the
defaults) are rejected at config time, because the trackers could not tell
them apart.

### Matcher states

| State | Event | Next state |
|---|---|---|
| `Idle` | tone matches note 0 | `InProgress(1)`, or fire if the profile has one note |
| `Idle` | anything else | `Idle` |
| `InProgress(k)` | no tone on the profile's channels for `max_gap` after the last note ended | reset, near miss |
| `InProgress(k)` | tone starts more than `max_gap` after the last note ended | reset, near miss, then handle the tone from `Idle` |
| `InProgress(k)` | tone matches note k | `InProgress(k+1)`, or fire at the last note |
| `InProgress(k)` | tone shorter than half of note k's minimum: an echo or a blip | `InProgress(k)`, tone ignored |
| `InProgress(k)` | tone on one of the profile's channels that does not match note k | reset, near miss, then handle the tone from `Idle` |
| any | tone on a channel the profile does not use | unchanged |
| `Cooldown` | until `cooldown` passes (at once in debug mode) | `Cooldown` |

The row for other channels keeps the other machine's beeps from breaking a
match in progress, as long as the two machines beep at different frequencies.

A near miss is a match that got at least one note and then broke off. The
detector reports it with the reason, such as `Washer: note 2 of 2 lasted
20 ms, expected at least 70 ms` or `Dryer: note 3 of 3 did not come within
1500 ms`. It changes nothing in the matching: it only tells you why a signal
was missed. A lone tone at a profile's first frequency, such as a button
beep, also shows up as one, so near misses alone are no sign of a problem.

## Learn mode

You do not know your machine's beep frequency up front. Learn mode finds it.
While learn mode is on, the detector finds every loud, stable tone in the
spectrum and logs one line per tone:

```
[beep_detector] learn: tone 2734 Hz, 412 ms, gap 588 ms, -21 dB
```

Learn mode runs a bank of Goertzel filters, one per 62.5 Hz bin from 62.5 Hz to
7750 Hz, on the same windowed frames as detection. That is the frame's
spectrum. It costs about 15% of the ESP32-C3 while learn mode is on, and
nothing when it is off.

- **A new tone** starts at a clear peak: the peak bin and its two neighbours
  hold at least 35% of the power from 200 Hz up, and at least 60 times the
  mean bin power 3 to 6 bins away on each side (about 13 dB). Noise has no such
  peak. The drum's low rumble fails on its louder, lower side.
- **The frequency** is refined between bins by a parabola through the log
  power of the peak and its neighbours, then averaged over the tone, weighted
  by power. It is accurate to a few hertz.
- **A tone goes on** by detection's own test: its bins hold the `tonality`
  share of the frame's power, with the same `release_frames`. So a learned
  length is what detection will measure. A frame where only an overtone (2x or
  3x) wins keeps the tone on. Real chime notes warble, and their overtones or a
  side tone often win single frames.
- **A new note** starts when another clear peak, more than 3% away and not an
  overtone, takes over while the current tone's share is gone. A melody
  without pauses still logs one line per note.
- **A tone counts** only if it was a clear peak in at least two frames. Its
  first and last frame are trimmed by how much of the frame the tone fills,
  judged from their power against the tone's loudest frame.

The level is the tone's loudest frame against a full-scale sine. When you save
a profile, tones more than 20 dB below the loudest one are dropped, so faint
room sounds between and after the signal do not end up in it. Before that, a
tone at 2x or 3x the next one that ends at most three frames before it and is
shorter is folded into that note as its attack: a click at the start of a beep
can make the overtone win for a frame or two before the fundamental settles. A
Bosch dryer heard close up was learned as "4788 2394 2394 2394 Hz" without
this. The log still shows the attack as its own line.

The first version counted zero crossings. That was cheap and exact for a clean
beep, but a real chime note with overtones and a second component crossed zero
irregularly and was skipped or split.

### Saving a learned profile

The component keeps the tones of the current learn session. **Save learned as
...** turns the last play of the signal into a profile, using the same rules
as `tools/beep_analyze.py`:

- Pauses longer than the profile's `max_gap` split the tones into plays. The
  last play must agree with an earlier one: the same number of notes, each
  less than one bin from the other's frequency and at most 2x (plus 32 ms)
  its length. A key beep between the two plays does not matter, because any
  earlier play can confirm the last one. The profile uses the mean frequency
  and a duration window that fits both plays. Without this, one bad hearing,
  such as a 26 ms overtone or a dropout that split a note, became the
  profile. Two plays through the same bad speaker still agree, so learn from
  the real machine when you can.
- Tones less than one bin apart get their mean frequency. If all tones share
  one frequency, every note gets one duration window that fits them all, like
  the `beeps` shorthand. A melody keeps one window per note.
- The duration window runs from 0.5x the length minus 32 ms (at least 30 ms)
  to 2x plus 32 ms. It is wide on purpose: a ringing note stays above the
  threshold longer in a room than in a clean recording, and the order of the
  notes is what tells signals apart. The 32 ms are two frames of slack for the frame-based
  measurement.
- `max_gap` becomes 1.5x the longest gap, if that is more than the YAML value.

The profile must pass the same checks as the YAML: notes between 200 Hz and
7750 Hz, at most 16 notes, and no two frequencies closer than one bin across
all profiles. A save that fails logs why and changes nothing.

A learned profile is stored in flash (NVS) under a key hashed from the profile
name and replaces the YAML profile of that name. Name and cooldown still come
from YAML. **Forget learned ...** brings the YAML values back. At boot, a
stored profile that clashes with the current YAML is skipped with a warning
and stays in flash. Saving or forgetting rebuilds the detector, so a signal
that is half heard at that moment is lost.

You can also record the beep with a phone and run
`tools/beep_analyze.py recording.wav`. The script prints the tones it finds and
a ready-to-paste profile.

## Fallback: running, then silent

A missed beep must not mean a missed notification. The firmware also uses
ESPHome's `sound_level` sensor. When the room stays loud for
`run_min_time` and then stays quiet for `quiet_time`, the device sends "a
machine finished". It cannot say which machine. If a beep profile fired within
`fallback_suppress_minutes` (longer than `quiet_time`, because the beep comes
before the quiet period), the fallback stays silent, so you get one message,
not two.

## Notifications

One ESPHome script, `notify`, sends every message. Each channel is a
substitution flag, so you turn channels on in your YAML without editing the
script:

- **Home Assistant:** an `event` entity per machine, plus a
  `esphome.laundry_finished` event for automations.
- **ntfy:** an HTTP POST to your topic.
- **Telegram:** a `sendMessage` call to your bot.

## Hardware choices

- **ESP32-C3 SuperMini.** 22.5 × 18 mm, USB-C, about 2 USD.
- **INMP441.** A digital I2S MEMS microphone. It sends samples as bits, so the
  analog noise of the ESP32's ADC never reaches the audio. Analog modules such
  as the MAX4466 are cheaper by cents and much noisier.
- **No PCB.** Five wires connect the two boards, and a jumper on the
  microphone ties L/R to GND. All five wires land on the same header row of
  the SuperMini. See [the wiring guide](wiring.md).

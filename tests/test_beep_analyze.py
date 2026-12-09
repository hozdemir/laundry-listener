"""Tests for tools/beep_analyze.py: synthesize WAVs, run the tool, check what it prints."""

from pathlib import Path
import re
import subprocess
import sys
import tempfile
import wave

import numpy as np

ROOT = Path(__file__).resolve().parent.parent
TOOL = ROOT / "tools" / "beep_analyze.py"
ROW = re.compile(r"^\s*\d+\s+([\d.]+)\s+([\d.]+)\s+(\d+)\s+(-|\d+)\s*$")

failures = 0


def check(cond: bool, what: str) -> None:
    global failures
    if not cond:
        failures += 1
        print(f"  FAIL {what}")


def synth(rate: int, segments: list[tuple[float, float]], noise: float = 0.0, seed: int = 0) -> np.ndarray:
    """segments: (freq_hz or 0 for silence, seconds). Amplitude 0.3 full scale."""
    parts = []
    for freq, seconds in segments:
        t = np.arange(round(seconds * rate)) / rate
        parts.append(0.3 * np.sin(2 * np.pi * freq * t) if freq else np.zeros_like(t))
    x = np.concatenate(parts)
    return x + np.random.default_rng(seed).normal(0, noise, len(x)) if noise else x


def write_wav(path: Path, x: np.ndarray, rate: int, width: int, channels: int = 1) -> None:
    pcm = np.repeat(np.clip(x, -1, 1 - 1e-9)[:, None], channels, axis=1).ravel()
    ints = np.round(pcm * (1 << (8 * width - 1))).astype(np.int64)
    if width == 2:
        data = ints.astype("<i2").tobytes()
    elif width == 4:
        data = ints.astype("<i4").tobytes()
    else:  # 24-bit little endian
        data = ints.astype("<i4").view(np.uint8).reshape(-1, 4)[:, :3].tobytes()
    with wave.open(str(path), "wb") as w:
        w.setnchannels(channels)
        w.setsampwidth(width)
        w.setframerate(rate)
        w.writeframes(data)


def analyze(path: Path) -> tuple[list[tuple[float, float, float, str]], str]:
    out = subprocess.run([sys.executable, str(TOOL), str(path)], capture_output=True, text=True, check=True).stdout
    rows = [m.groups() for line in out.splitlines() if (m := ROW.match(line))]
    return [(float(f), float(s), float(d), g) for f, s, d, g in rows], out


def plain_beeps(tmp: Path, rate: int, width: int, channels: int, name: str) -> None:
    print(f"{name}: 3 x 2700 Hz, {rate} Hz, {width * 8}-bit, {channels} ch")
    segments = [(0, 0.5)] + [(2700, 0.3), (0, 0.3)] * 3 + [(0, 0.5)]
    path = tmp / f"{name}.wav"
    write_wav(path, synth(rate, segments, noise=0.003), rate, width, channels)
    tones, out = analyze(path)
    check(len(tones) == 3, f"{name}: 3 tones, got {len(tones)}\n{out}")
    for i, (freq, start, dur, gap) in enumerate(tones):
        check(abs(freq - 2700) <= 0.01 * 2700, f"{name}: tone {i} freq {freq}")
        check(abs(start - (0.5 + 0.6 * i)) <= 0.01, f"{name}: tone {i} start {start}")
        check(abs(dur - 300) <= 10, f"{name}: tone {i} duration {dur}")
        check(gap == "-" if i == 0 else abs(int(gap) - 300) <= 10, f"{name}: tone {i} gap {gap}")
    check("frequency: 2700Hz" in out and "beeps: 3" in out, f"{name}: shorthand profile\n{out}")


def melody(tmp: Path) -> None:
    print("melody: 2000/2500/3000 Hz, 44100 Hz, 16-bit, stereo")
    rate = 44100
    notes = [(2000, 0.25), (2500, 0.25), (3000, 0.4)]
    segments = [(0, 0.4), notes[0], (0, 0.1), notes[1], (0, 0.1), notes[2], (0, 0.5)]
    path = tmp / "melody.wav"
    write_wav(path, synth(rate, segments, noise=0.01), rate, 2, channels=2)
    tones, out = analyze(path)
    check(len(tones) == 3, f"melody: 3 tones, got {len(tones)}\n{out}")
    for (freq, _, dur, _), (want_f, want_s) in zip(tones, notes):
        check(abs(freq - want_f) <= 0.01 * want_f, f"melody: freq {freq} vs {want_f}")
        check(abs(dur - want_s * 1000) <= 10, f"melody: duration {dur} vs {want_s * 1000}")
    check("notes:" in out and out.index("2000Hz") < out.index("2500Hz") < out.index("3000Hz"),
          f"melody: notes profile in order\n{out}")


def silence_has_no_tones(tmp: Path) -> None:
    print("noise only: no tones")
    rate = 16000
    path = tmp / "noise.wav"
    write_wav(path, synth(rate, [(0, 3.0)], noise=0.1), rate, 2)
    tones, out = analyze(path)
    check(tones == [], f"noise: expected no tones\n{out}")


def close_frequencies_stay_a_bin_apart() -> None:
    """Grouping chains on the nearest tone, so group means never end up closer
    than one bin, which the firmware would reject."""
    print("close frequencies")
    sys.path.insert(0, str(TOOL.parent))
    import beep_analyze as ba

    tones = [ba.Tone(f, i * 0.6, 0.3) for i, f in enumerate([1000.0, 1060.0, 1063.0])]
    text = ba.profile_yaml(tones, "Washer")
    freqs = sorted({int(f) for f in re.findall(r"(\d+)Hz", text)})
    gaps_ok = all(b - a >= ba.DEVICE_BIN_HZ for a, b in zip(freqs, freqs[1:]))
    check(gaps_ok, f"printed frequencies {freqs} are at least one bin apart")
    check(freqs == [1041], f"the three tones merge into one frequency, got {freqs}")


def harmonic_attack_folds_into_note() -> None:
    """A short 2x harmonic just before a beep is that beep's attack, not a
    note of its own (a Bosch dryer heard close up did this)."""
    print("harmonic attack")
    sys.path.insert(0, str(TOOL.parent))
    import beep_analyze as ba

    tones = [ba.Tone(4790.0, 1.0, 0.13), ba.Tone(2395.0, 1.024, 1.0), ba.Tone(2395.0, 3.0, 1.0)]
    folded = ba.fold_attacks(tones)
    check(len(folded) == 2 and all(t.freq_hz == 2395.0 for t in folded), f"attack folded, got {folded}")
    check(abs(folded[0].start_s - 1.0) < 1e-9 and abs(folded[0].duration_s - 1.024) < 1e-9, "note starts at the attack")
    melody = [ba.Tone(4790.0, 1.0, 0.3), ba.Tone(2395.0, 1.5, 0.3)]
    check(ba.fold_attacks(melody) == melody, "a harmonic after a real pause stays a note")


def help_works() -> None:
    print("--help")
    out = subprocess.run([sys.executable, str(TOOL), "--help"], capture_output=True, text=True)
    check(out.returncode == 0 and "usage:" in out.stdout, "--help exits 0 and prints usage")


def main() -> int:
    with tempfile.TemporaryDirectory() as d:
        tmp = Path(d)
        plain_beeps(tmp, 16000, 2, 1, "mono16k16")
        plain_beeps(tmp, 44100, 2, 2, "stereo44k16")
        plain_beeps(tmp, 48000, 3, 1, "mono48k24")
        plain_beeps(tmp, 22050, 4, 2, "stereo22k32")
        melody(tmp)
        silence_has_no_tones(tmp)
        close_frequencies_stay_a_bin_apart()
        harmonic_attack_folds_into_note()
        help_works()
    print(f"{failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

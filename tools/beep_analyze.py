#!/usr/bin/env python3
"""Find the beeps in a recording and print a beep_detector profile for them.

Record the end-of-cycle signal with a phone, save it as WAV, then run:

    python tools/beep_analyze.py recording.wav

The script lists every tonal segment (frequency, start, duration, gap to the
previous one) and prints a profile you can paste under `beep_detector:
profiles:` in firmware/laundry-listener.yaml. Needs only numpy.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import sys
import wave

import numpy as np

DEVICE_BIN_HZ = 16000 / 256  # the firmware's Goertzel bin width at its defaults
FRAME_S = 0.032  # analysis window, rounded up to a power of two in samples
HOP_S = 0.004  # time step between windows
MAX_DRIFT = 0.03  # relative frequency change that starts a new tone
BRIDGE_HOPS = 2  # dropouts bridged inside one tone
MIN_TONE_S = 0.03
MAX_HARMONIC = 3  # a tone at 2x or 3x the next one, just before it, may be its attack
ATTACK_S = 0.048  # how close before the next tone such an attack ends (the firmware's 3 frames)


@dataclass
class Tone:
    freq_hz: float
    start_s: float
    duration_s: float


def read_wav(path: str) -> tuple[np.ndarray, int]:
    """Returns mono float samples in [-1, 1) and the sample rate."""
    with wave.open(path, "rb") as w:
        rate, channels, width = w.getframerate(), w.getnchannels(), w.getsampwidth()
        raw = w.readframes(w.getnframes())
    if width == 1:
        x = (np.frombuffer(raw, np.uint8).astype(np.float64) - 128) / 128
    elif width == 2:
        x = np.frombuffer(raw, "<i2") / 32768.0
    elif width == 3:
        b = np.frombuffer(raw, np.uint8).reshape(-1, 3).astype(np.int32)
        v = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
        x = np.where(v >= 1 << 23, v - (1 << 24), v) / float(1 << 23)
    elif width == 4:
        x = np.frombuffer(raw, "<i4") / float(1 << 31)
    else:
        raise ValueError(f"unsupported sample width: {width} bytes")
    return x.reshape(-1, channels).mean(axis=1), rate


def frame_features(x: np.ndarray, rate: int):
    """Per hop: level (dBFS RMS), tonality (share of power in the peak), peak
    frequency, and the full magnitude spectrum for edge refinement."""
    n = 1 << int(np.ceil(np.log2(FRAME_S * rate)))
    hop = max(1, round(HOP_S * rate))
    x = np.concatenate([np.zeros(n // 2), x, np.zeros(n // 2)])  # frame t is centred on t * hop
    count = max(0, (len(x) - n) // hop + 1)
    window = np.hanning(n)
    lo = max(2, int(150 * n / rate))  # ignore hum and DC

    level, tonality, freq = (np.empty(count) for _ in range(3))
    mags = np.empty((count, n // 2 + 1), dtype=np.float32)
    for begin in range(0, count, 512):  # blocks keep memory flat on long files
        idx = np.arange(begin, min(count, begin + 512))
        frames = x[idx[:, None] * hop + np.arange(n)]
        power = np.abs(np.fft.rfft(frames * window, axis=1)) ** 2
        mags[idx] = np.sqrt(power)
        k = lo + np.argmax(power[:, lo:-1], axis=1)
        rows = np.arange(len(idx))
        left, mid, right = power[rows, k - 1], power[rows, k], power[rows, k + 1]
        tonality[idx] = (left + mid + right) / np.maximum(power.sum(axis=1), 1e-30)
        a, b, c = (np.log(np.maximum(v, 1e-30)) for v in (left, mid, right))
        offset = 0.5 * (a - c) / np.where(a - 2 * b + c == 0, -1e-12, a - 2 * b + c)
        freq[idx] = (k + np.clip(offset, -0.5, 0.5)) * rate / n
        level[idx] = 10 * np.log10(np.maximum(np.mean(frames**2, axis=1), 1e-20) * 2)
    return level, tonality, freq, mags, n, hop


def find_tones(x: np.ndarray, rate: int, min_level: float, min_tonality: float) -> list[Tone]:
    level, tonality, freq, mags, n, hop = frame_features(x, rate)
    tonal = (level >= min_level) & (tonality >= min_tonality)

    groups: list[list[int]] = []  # frame indices of each tone
    for t in np.flatnonzero(tonal):
        g = groups[-1] if groups else None
        if g and t - g[-1] <= BRIDGE_HOPS + 1 and abs(freq[t] - np.median(freq[g])) <= MAX_DRIFT * freq[g[-1]]:
            g.append(t)
        else:
            groups.append([t])

    tones = []
    for g in groups:
        f = float(np.median(freq[g]))
        start, end = _edges(mags[:, round(f * n / rate)], g, n // hop)
        if (end - start) * hop / rate >= MIN_TONE_S:
            tones.append(Tone(f, start * hop / rate, (end - start) * hop / rate))
    return fold_attacks(tones)


def _edges(amp: np.ndarray, frames: list[int], reach: int) -> tuple[float, float]:
    """Tone start and end in hops. A Hann window centred on an edge sees half
    the tone's amplitude, so the edges are where the bin amplitude crosses half
    its median inside the tone, interpolated between hops."""
    half = 0.5 * float(np.median(amp[frames]))
    first, last = frames[0], frames[-1]

    t = first  # first hop at or above half
    if amp[t] >= half:
        while t > max(first - reach, 1) and amp[t - 1] >= half:
            t -= 1
    else:
        while t < last and amp[t] < half:
            t += 1
    start = t - (amp[t] - half) / (amp[t] - amp[t - 1]) if t > 0 and amp[t] > amp[t - 1] else float(t)

    t = last  # last hop at or above half
    if amp[t] >= half:
        while t < min(last + reach, len(amp) - 2) and amp[t + 1] >= half:
            t += 1
    else:
        while t > first and amp[t] < half:
            t -= 1
    end = t + (amp[t] - half) / (amp[t] - amp[t + 1]) if t + 1 < len(amp) and amp[t] > amp[t + 1] else float(t)
    return start, end


def fold_attacks(tones: list[Tone]) -> list[Tone]:
    """Fold a short harmonic that starts just before a note into that note.

    A click at a note's start can make its 2nd or 3rd harmonic the loudest
    peak for a moment, before the fundamental settles. Same rule as
    fold_attacks in the firmware.
    """
    out: list[Tone] = []
    i = 0
    while i < len(tones):
        t = tones[i]
        if i + 1 < len(tones):
            n = tones[i + 1]
            harmonic = any(abs(t.freq_hz - h * n.freq_hz) <= MAX_DRIFT * h * n.freq_hz for h in range(2, MAX_HARMONIC + 1))
            if harmonic and t.start_s <= n.start_s and n.start_s - _end(t) <= ATTACK_S and t.duration_s < n.duration_s:
                out.append(Tone(n.freq_hz, t.start_s, max(_end(t), _end(n)) - t.start_s))
                i += 2
                continue
        out.append(t)
        i += 1
    return out


def split_signals(tones: list[Tone], split_s: float) -> list[list[Tone]]:
    signals: list[list[Tone]] = []
    for tone in tones:
        if signals and tone.start_s - _end(signals[-1][-1]) <= split_s:
            signals[-1].append(tone)
        else:
            signals.append([tone])
    return signals


def _end(t: Tone) -> float:
    return t.start_s + t.duration_s


def _ms(seconds: float, step: int = 10, up: bool = False) -> int:
    v = seconds * 1000 / step
    return int(np.ceil(v) if up else np.floor(v)) * step


def profile_yaml(tones: list[Tone], name: str) -> str:
    """Duration window: 0.5x to 2x the measured length, plus two device
    frames of slack because the firmware measures in 16 ms frames."""
    # Frequencies closer than one device bin are the same channel there.
    # Chaining on the previous frequency, not the group's first, keeps the
    # means of two groups at least one bin apart, as the firmware requires.
    groups: list[list[float]] = []
    for f in sorted(t.freq_hz for t in tones):
        if groups and f - groups[-1][-1] < DEVICE_BIN_HZ:
            groups[-1].append(f)
        else:
            groups.append([f])
    canon = {f: round(float(np.mean(g))) for g in groups for f in g}

    def window(t: Tone) -> tuple[int, int]:
        return max(30, _ms(0.5 * t.duration_s - 0.032)), _ms(2.0 * t.duration_s + 0.032, up=True)

    gaps = [b.start_s - _end(a) for a, b in zip(tones, tones[1:])]
    max_gap = max(1500, _ms(1.5 * max(gaps), 100, up=True)) if gaps else 1500
    lines = [f"    - name: {name}"]
    if len(groups) == 1:
        lo = min(window(t)[0] for t in tones)
        hi = max(window(t)[1] for t in tones)
        lines += [
            f"      frequency: {canon[tones[0].freq_hz]}Hz",
            f"      beeps: {len(tones)}",
            f"      min_duration: {lo}ms",
            f"      max_duration: {hi}ms",
        ]
    else:
        lines.append("      notes:")
        for t in tones:
            lo, hi = window(t)
            lines.append(f"        - {{frequency: {canon[t.freq_hz]}Hz, min_duration: {lo}ms, max_duration: {hi}ms}}")
    lines.append(f"      max_gap: {max_gap}ms")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("wav", help="WAV file: any sample rate, mono or stereo, 8/16/24/32-bit PCM")
    parser.add_argument("--min-level", type=float, default=-60.0, help="ignore frames below this dBFS RMS (default -60)")
    parser.add_argument("--tonality", type=float, default=0.4, help="minimum share of power at the peak, 0..1 (default 0.4)")
    parser.add_argument("--split", type=float, default=2.0, help="a pause longer than this many seconds starts a new signal (default 2)")
    args = parser.parse_args(argv)

    try:
        x, rate = read_wav(args.wav)
    except (OSError, wave.Error, ValueError) as err:
        print(f"error: {args.wav}: {err}", file=sys.stderr)
        return 1

    tones = find_tones(x, rate, args.min_level, args.tonality)
    print(f"# {args.wav}: {rate} Hz, {len(x) / rate:.2f} s, {len(tones)} tones")
    if not tones:
        print("# No tones found. Try a lower --min-level or --tonality.")
        return 0

    print("#  n  freq_hz  start_s  dur_ms  gap_ms")
    prev = None
    for i, t in enumerate(tones, 1):
        gap = f"{(t.start_s - _end(prev)) * 1000:6.0f}" if prev else "     -"
        print(f"{i:4d}  {t.freq_hz:7.1f}  {t.start_s:7.3f}  {t.duration_s * 1000:6.0f}  {gap}")
        prev = t

    signals = split_signals(tones, args.split)
    print("\n# Paste under beep_detector: profiles:")
    for i, signal in enumerate(signals, 1):
        print(profile_yaml(signal, f"Machine {i}" if len(signals) > 1 else "Machine"))
    return 0


if __name__ == "__main__":
    sys.exit(main())

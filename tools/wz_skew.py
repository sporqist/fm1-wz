#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Measure two local outputs on one stereo PCM recorder. See docs/experiments/skew.md."""
import argparse
import json
import math
import statistics
import struct
import sys
import wave


def frames(wav):
    """Stream signed sample pairs, including packed little-endian 24-bit PCM."""
    width = wav.getsampwidth()
    pair = struct.Struct({1: "<BB", 2: "<hh", 3: "<3s3s", 4: "<ii"}[width])
    wav.rewind()
    left = wav.getnframes()
    while left:
        count = min(left, 16384)
        data = wav.readframes(count)
        if len(data) != count * pair.size:
            raise ValueError("truncated PCM data")
        pairs = pair.iter_unpack(data)
        if width == 1:
            for a, b in pairs:
                yield a - 128, b - 128
        elif width == 3:
            for a, b in pairs:
                yield int.from_bytes(a, "little", signed=True), int.from_bytes(b, "little", signed=True)
        else:
            yield from pairs
        left -= count


def detect(wav):
    rate, width, n = wav.getframerate(), wav.getsampwidth(), wav.getnframes()
    if wav.getnchannels() != 2 or width not in (1, 2, 3, 4) or wav.getcomptype() != "NONE":
        raise ValueError("expected stereo 8/16/24/32-bit integer PCM WAV")
    if not 8000 <= rate <= 192000 or not 0 < n <= 50_000_000:
        raise ValueError("expected 8–192 kHz, 1 to 50 million stereo frames")
    rail = 1 << (8 * width - 1)
    peak = [0, 0]
    for a, b in frames(wav):
        if a in (-rail, rail - 1) or b in (-rail, rail - 1):
            raise ValueError("clipped input (sample at a digital rail)")
        if abs(a) > peak[0]:
            peak[0] = abs(a)
        if abs(b) > peak[1]:
            peak[1] = abs(b)
    if min(peak) < rail / 100:
        raise ValueError("silent or too quiet on at least one channel")
    hits = [[], []]
    busy = [0, 0]
    last = [-rate, -rate]
    for i, pair in enumerate(frames(wav)):
        for ch, sample in enumerate(pair):
            if abs(sample) * 4 < peak[ch]:
                continue
            busy[ch] += 1
            if i - last[ch] >= rate / 20:  # require 50 ms of quiet between clicks
                if len(hits[ch]) >= 16384:
                    raise ValueError("too many transients")
                hits[ch].append(i)
            last[ch] = i
    if max(busy) > n / 10 or min(map(len, hits)) < 3:
        raise ValueError("need at least three isolated clicks per channel")
    return hits


def marked(hits, period):
    # A unique extra click halfway between beats one and two.
    return all(abs(hits[i] - hits[i - 1] - period / 2) < period / 10 for i in (1, 2))


def grid(hits, period, marker):
    """Advance by whole beats locally, so a long run of drift never wraps the skew."""
    beats = {0: hits[0]}
    if marker:
        beats[0.5] = hits[1]
    previous, beat, extra = hits[0], 0, 0
    for sample in hits[2 if marker else 1:]:
        intervals = (sample - previous) / period
        step = round(intervals)
        if step < 1 or abs(intervals - step) > 0.2:
            extra += 1
            continue
        beat += step
        beats[beat] = previous = sample
    return beats, extra


def analyze(path, bpm, expected=None, first_pair=False):
    if not 30 <= bpm <= 300 or (expected is not None and not 3 <= expected <= 16384):
        raise ValueError("use 30–300 BPM and 3–16384 expected beats")
    with wave.open(str(path), "rb") as wav:
        rate = wav.getframerate()
        hits = detect(wav)
    period = rate * 60 / bpm
    markers = [marked(channel, period) for channel in hits]
    if markers[0] != markers[1]:
        raise ValueError("only one channel has the opening half-beat marker")
    marker = markers[0]
    (a, extra_a), (b, extra_b) = [grid(channel, period, marker) for channel in hits]
    common = sorted(a.keys() & b.keys())
    if len(common) - marker < 3:
        raise ValueError("fewer than three matching beats")
    count = int(max(max(a), max(b))) + 1
    total = max(count, expected or 0) + marker
    missing = [total - len(a), total - len(b)]
    unmatched = [len(h) - len(common) for h in hits]
    delta = [b[k] - a[k] for k in common]
    x = [a[k] - a[0] for k in common]
    # Keep both sums exact through the regression, even for long captures.
    samples = len(common)
    slope = ((samples * sum(t * d for t, d in zip(x, delta)) - sum(x) * sum(delta))
             / (samples * sum(t * t for t in x) - sum(x)**2))
    absolute = sorted(map(abs, delta))
    scale = 1000 / rate
    reasons = []
    if not marker and not first_pair:
        reasons.append("ambiguous periodic alignment")
    if any(missing) or any(unmatched) or extra_a or extra_b or (expected and count != expected):
        reasons.append("missing, unmatched or unexpected clicks")
    if absolute[-1] * 1000 >= rate * 2:
        reasons.append("worst absolute skew is at least 2 ms")
    return {
        "pass": not reasons, "reasons": reasons, "rate_hz": rate,
        "anchor": "half-beat" if marker else "confirmed first pair" if first_pair else "unverified",
        "matched": len(common), "missed_lr": missing, "unmatched_lr": unmatched,
        "off_grid_lr": [extra_a, extra_b], "span_s": x[-1] / rate,
        "first_ms": delta[0] * scale, "last_ms": delta[-1] * scale, "drift_ppm": slope * 1e6,
        "median_abs_ms": statistics.median(absolute) * scale,
        "p95_abs_ms": absolute[math.ceil(len(common) * 0.95) - 1] * scale,
        "worst_abs_ms": absolute[-1] * scale,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wav")
    parser.add_argument("--bpm", required=True, type=float, help="one click per beat")
    parser.add_argument("--beats", type=int, help="expected regular beats, excluding opening extra click")
    parser.add_argument("--first-pair", action="store_true", help="independently confirmed both first hits are the same beat")
    args = parser.parse_args()
    try:
        result = analyze(args.wav, args.bpm, args.beats, args.first_pair)
    except (EOFError, OSError, ValueError, struct.error, wave.Error) as exc:
        print(f"Invalid capture: {exc}", file=sys.stderr)
        return 2
    print(json.dumps(result, indent=2))
    return int(not result["pass"])


if __name__ == "__main__":
    sys.exit(main())

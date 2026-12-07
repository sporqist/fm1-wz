# Measuring playback skew on a common recorder

**Synthetic tests only.** The Stage 1 physical target remains unverified.
The [clock simulation](clock.md) measures sequencer state. This tool measures
the recorded output, including the DAC and analog signal path.

## Capture

1. Route one equivalent wired output from each FM-1 into separate channels
   of one stereo recorder, first unit left and second right. Disable latency
   calibration, per-channel effects, automatic gain and noise gates. Check
   simultaneous channel timing with a split reference pulse first. Measure
   headset delay separately. Two independent USB recordings can drift or
   start at different times.
2. Use identical isolated, constant-level short clicks on both units. Set
   one click per beat at a fixed tempo. Add one extra click halfway between
   beats 1 and 2 **once**, using a one-shot count-in. For example, at
   120 BPM the onsets in seconds are 0, 0.25, 0.50, 1.00, 1.50, 2.00 and so
   on. The extra click identifies the opening beat. Leave quiet before and
   after the take. Avoid swing, probability, accents and long tails.
3. Record a known number of beats. For example, 240 beats at 120 BPM
   cover about two minutes. Export one ordinary uncompressed stereo PCM
   WAV, ideally 48 kHz at 16 or 24 bits. Do not trim channels separately.
   Store the recording outside version control.

```sh
python3 tools/wz_skew.py take.wav --bpm 120 --beats 240
```

Without the marker, the report is provisional and fails by default. A
periodic train alone cannot distinguish a one-beat slip from perfect sync.
Use `--first-pair` only if an independent cue confirms the first click on
each channel belongs to the same beat. A one-sided marker is rejected.
`--beats` excludes the extra click. Omitting it prevents detection of
simultaneous loss at the end. The tool cannot detect a missing lead-in
before the first observed pair or identify events hidden by crosstalk.

## Read the JSON

Positive signed skew means right arrives later. The drift slope in ppm is
the least-squares change in right-minus-left delay over elapsed left time.
The tool never subtracts that slope or the starting offset for grading.
It reports median, nearest-rank p95 and worst absolute skew, including the
marker. The result passes only if every observed pair is **strictly under
2 ms**, alignment is confirmed and all clicks are accounted for.

- `missed_lr` counts absent grid positions on each input. A gap in both
  channels counts on both sides.
- `unmatched_lr` counts detected clicks with no corresponding partner.
  `off_grid_lr` is the subset outside the accepted beat grid.
- Exit 0 indicates a passing capture, 1 indicates failed or ambiguous
  measurements, and 2 indicates unusable input or command arguments.

The detector uses the first crossing of 25% of each channel's peak and
requires 50 ms below threshold before another onset. It counts whole beat
intervals between accepted events on each channel, allowing deviations up
to 20% of a beat. Rapid tempo changes, noise or dense music invalidate
this method. Check suspect hits against the waveform. At 48 kHz one
frame is 20.83 µs. Threshold crossing and channel mismatch add uncertainty.

Supported input is standard integer PCM WAV readable by Python's `wave`
module, unsigned 8-bit or signed little-endian 16/24/32-bit, 8–192 kHz,
up to 50 million stereo frames and 16,384 onsets per channel. Use
30–300 BPM. The tool rejects a digital rail hit, peaks under 1% of full
scale, over 10% above threshold, or fewer than three matching regular
beats. Analog clipping below the digital rails requires manual inspection.

## Synthetic checks

`python3 tests/wz_skew_test.py` passed six tests with generated WAVs.
They covered all four sample widths, swapped polarity and unequal gain,
±1,000 ppm drift, one-sided and simultaneous losses, extra clicks,
ambiguous trains, a full-beat offset, silent and clipped channels, mono
and truncated files. At 44.1 kHz, 88 frames passed and 89 failed. At
8 kHz, exactly 16 frames (2 ms) failed. None of these figures measures
a physical FM-1.

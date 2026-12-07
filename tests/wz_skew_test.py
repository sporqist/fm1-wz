#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Synthetic PCM only. No device, audio API or recording is used."""
from pathlib import Path
import sys
import tempfile
import unittest
import wave

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from wz_skew import analyze


class Skew(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.file = Path(tmp.name) / "pair.wav"

    def fixture(self, delay=8, drift=0, rate=8000, width=2, beats=6, marker=True,
                omit=(), extra=(), channels=2, muted=None, clip=None):
        rail = 1 << (width * 8 - 1)
        period = rate // 2
        n = (beats + 2) * period
        pcm = bytearray([128 if width == 1 else 0]) * (n * width * channels)
        clicks = list(range(beats)) + ([0.5] if marker else [])
        for ch in range(channels):
            if ch == muted:
                continue
            level = -rail // 2 if ch else rail // 4  # different levels and polarity
            for beat in clicks + [b for c, b in extra if ch == c]:
                if (ch, beat) in omit:
                    continue
                pos = round(period * (beat + 0.5) + (delay + drift * beat if ch else 0))
                for offset, sample in [(0, level), (1, -level), (rate // 100, level)]:
                    if clip == ch:
                        sample = -rail if ch else rail - 1
                    i = ((pos + offset) * channels + ch) * width
                    pcm[i:i + width] = (sample + (128 if width == 1 else 0)).to_bytes(
                        width, "little", signed=width != 1)
        with wave.open(str(self.file), "wb") as wav:
            wav.setparams((channels, width, rate, n, "NONE", ""))
            wav.writeframes(pcm)
        return self.file

    def test_integer_formats_and_signed_offset(self):
        for width in (1, 2, 3, 4):
            with self.subTest(width=width):
                r = analyze(self.fixture(width=width, delay=-48, rate=48000), 120, 6)
                self.assertTrue(r["pass"])
                self.assertEqual((r["matched"], r["first_ms"], r["worst_abs_ms"]), (7, -1, 1))
                self.assertEqual(r["drift_ppm"], 0)

    def test_strict_limit(self):
        self.assertTrue(analyze(self.fixture(delay=15), 120)["pass"])
        self.assertFalse(analyze(self.fixture(delay=16), 120)["pass"])
        r = analyze(self.fixture(delay=88, rate=44100), 120)
        self.assertTrue(r["pass"])
        self.assertFalse(analyze(self.fixture(delay=89, rate=44100), 120)["pass"])

    def test_drift_uses_unadjusted_worst(self):
        for direction in (1, -1):
            r = analyze(self.fixture(delay=0, drift=4 * direction), 120)
            self.assertAlmostEqual(r["drift_ppm"], direction * 1000)
            self.assertEqual(r["last_ms"], direction * 2.5)
            self.assertFalse(r["pass"])

    def test_click_loss_no_slip(self):
        path = self.fixture(omit=((0, 3), (1, 2), (0, 4), (1, 4)), extra=((0, 1.25),))
        r = analyze(path, 120, 6)
        self.assertEqual(r["missed_lr"], [2, 2])
        self.assertEqual(r["unmatched_lr"], [2, 1])
        self.assertEqual(r["off_grid_lr"], [1, 0])
        self.assertEqual(r["worst_abs_ms"], 1)
        self.assertFalse(r["pass"])
        self.assertEqual(analyze(self.fixture(), 120, 7)["missed_lr"], [1, 1])

    def test_ambiguous_period_and_marker(self):
        path = self.fixture(marker=False)
        self.assertFalse(analyze(path, 120)["pass"])
        self.assertTrue(analyze(path, 120, first_pair=True)["pass"])
        self.assertFalse(analyze(self.fixture(delay=4000), 120)["pass"])
        with self.assertRaisesRegex(ValueError, "marker"):
            analyze(self.fixture(omit=((1, 0.5),)), 120, first_pair=True)

    def test_reject_invalid_signals(self):
        for arg in ({"muted": 1}, {"clip": 0}, {"clip": 1}, {"channels": 1}, {"beats": 2}):
            with self.subTest(arg=arg), self.assertRaises(ValueError):
                analyze(self.fixture(**arg), 120)
        path = self.fixture()
        path.write_bytes(path.read_bytes()[:-4])
        with self.assertRaisesRegex(ValueError, "truncated"):
            analyze(path, 120)


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Negative and positive checks for the Stage 0 package comparison."""
from pathlib import Path
import struct
import sys
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from wz_compare import compare_pcm
from wz_compare_project import HEADER, decode, requests, unpack


def fixture():
    record = bytearray(3840)
    record[:4] = b"FDRG"
    for i in range(8):
        index = 232 + i * 398
        record[index:index + 3] = bytes((1, 0, i))
    crc = zlib.crc32(record)
    replies = []
    for seq, (_, cmd, args) in enumerate(requests(), 1):
        data = bytes((cmd, seq, 0))
        if cmd == 17:
            data += bytes([13] + [0] * 15 + [1, 1, 0, 30] + [(crc >> (7 * i)) & 127 for i in range(5)])
        elif cmd == 18:
            start = args[2] * 128
            piece = record[start:start + 256]
            data += bytes([*args[:3], 0, 2])
            for i in range(0, len(piece), 7):
                data += b"\x00" + piece[i:i + 7]
        replies.append(data)
    replies.extend(bytes([65, 127, play, slot] + [0] * 15) for play, slot in ((1, 127), (0, 127), (0, 0)))
    return b"".join(b"[  1250 ms] usb in:  " + (HEADER + r + b"\xf7").hex(" ").encode() + b"\n"
                    for r in replies)


class ComparisonTest(unittest.TestCase):
    def test_exact_silence(self):
        r = compare_pcm(bytes(8), bytes(8))
        self.assertTrue(r["exact"])
        self.assertIsNone(r["reference_onset"])

    def test_shift_is_failure_even_if_aligned(self):
        sound = struct.pack("<hh", -32768, 127)
        r = compare_pcm(bytes(4) + sound, sound + bytes(4))
        self.assertFalse(r["exact"])
        self.assertEqual(r["onset_delta_frames"], -1)
        self.assertEqual(r["aligned_changed_samples"], 0)

    def test_one_channel_change_and_length(self):
        r = compare_pcm(struct.pack("<hh", -32768, 1), struct.pack("<hhhh", 32767, 1, 0, 0))
        self.assertEqual(r["aligned_max_abs_delta"], 65535)
        self.assertEqual(r["aligned_changed_samples"], 1)
        self.assertEqual(r["length_delta_frames"], 1)
        self.assertEqual(compare_pcm(bytes(4), bytes(8))["first_difference_frame"], 1)

    def test_malformed_data(self):
        for raw in (b"", bytes(2)):
            with self.assertRaises(ValueError):
                compare_pcm(raw, bytes(4))
        self.assertEqual(unpack(bytes([5, 0, 1, 2])), bytes([128, 1, 130]))
        for data in (bytes([0]), bytes([0, 128])):
            with self.assertRaises(ValueError):
                unpack(data)

    def test_saved_project(self):
        trace = fixture()
        self.assertEqual(len(decode(trace)[0]), 3840)
        with self.assertRaisesRegex(ValueError, "CRC"):
            decode(trace.replace(b"46 44 52 47 00", b"46 44 52 47 05", 1))
        with self.assertRaisesRegex(ValueError, "missing"):
            decode(trace.split(b"\n", 1)[1])
        with self.assertRaisesRegex(ValueError, "transitions"):
            decode(trace.replace(b"41 7f 01 7f", b"41 7f 00 7f", 1))


if __name__ == "__main__":
    unittest.main()

# SPDX-License-Identifier: GPL-3.0-only
"""Synthetic console traces. No USB endpoint is opened."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from wz_soak import FIELDS, summarize


def poll(t, **override):
    values = dict(boots=1, session=1, playing=1, session_ready=1, source=1, headset=1,
                  ui_frames=t * 60, uptime_ms=t * 1000, packets=10 * t, speaker_mode=2,
                  local_dac_muted=1, dma_gap_us=5805, mix_us=2000)
    values.update(override)
    lines = []
    for cmd, keys in FIELDS.items():
        lines.append("> " + cmd)
        for k in keys.split():
            v = values.get(k, 0)
            lines.append(f"{k} {hex(v) if cmd == 'dbg' else v}")
    return ["20:32:14 .008 " + s + "\r\n" for s in lines]


class Soak(unittest.TestCase):
    def test_flow(self):
        r = summarize(poll(0) + poll(5, drops=3, packets=0) + poll(10, drops=3), 5)
        self.assertEqual(r["counter_increases"]["drops"], 3)
        self.assertEqual(r["observations"]["no_packet_progress"], 1)
        self.assertEqual(r["ui_loops_per_second"], 60)
        self.assertEqual(r["longest_headset_segment_seconds"], 10)
        self.assertNotIn("20:32", str(r))

    def test_gaps(self):
        r = summarize(poll(0) + poll(5) + poll(20) + poll(25)[:-1] +
                      poll(30) + poll(2, boots=2) + poll(7, boots=2, local_dac_muted=0), 5)
        self.assertEqual(r["observed_seconds"], 10)
        for key in ("incomplete", "gaps", "restarts", "digital_only_violations"):
            self.assertEqual(r["observations"][key], 1)
        self.assertEqual(r["longest_headset_segment_seconds"], 5)

    def test_quiet_and_reconnect(self):
        r = summarize(poll(0, drops=3) + poll(5, packets=0, source=0, drops=3) +
                      poll(10, packets=0, starts=1) + poll(15, headset=0), 5)
        self.assertEqual(r["observations"]["media_resets"], 1)
        self.assertEqual(r["observations"]["no_packet_progress"], 0)
        self.assertEqual(r["counter_increases"]["drops"], 0)
        self.assertEqual(r["headset_play_seconds"], 10)

    def test_partial(self):
        with self.assertRaises(ValueError):
            summarize(poll(0)[:-3] + poll(5) + ["00:00:00 .000 == disconnected"] + poll(10), 5)


if __name__ == "__main__":
    unittest.main()

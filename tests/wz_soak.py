#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Soak: a linked guest streaming headphones for 10 simulated minutes (hardware, 2026-12-08, main 8fc8802: the JOIN
unit, linked and streaming, restarted every 1 to 3 minutes; the host did not).

Two Wi-Fi edition cores on the raw link (tests/wz_modes_device.c) share a session, the guest EDITING, both playing.
The guest's mix feeds the Wi-Fi edition's headphone encoder (tests/wz_soak_phones.c: the 8 KiB SBC queue, the bitpool
rate match, packet shedding), and a radio pulls it: clean stretches, a link at 0.65 x the throughput needed, pull
gaps of 150 to 400 ms, a stalled radio past the queue's cap, and a headset that reconnects. On the panels: edits on
both units, and PLAY / STOP from both. Checked throughout: every packet within the room offered, of whole equal
frames no larger than the negotiated ones, the same count every time, decodable; the guest stays EDITING, linked
and playing with the host. With WZ_SAN set (as tests/wz_leave_sync.py) the cores and the encoder run under ASan and
UBSan: run with LD_PRELOAD=$(cc -print-file-name=libasan.so)."""
import ctypes as C
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import wz_bulk  # noqa: E402
from session_pair import PLAY  # noqa: E402
from wz_session_modes import MS, Modes  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
MINUTES = float(os.environ.get("WZ_SOAK_MINUTES", "10"))
HZ = 44100
PACKET_MS = 4 * 128 * 1000 / HZ                     # four 128-sample frames: 11.6 ms of audio per pull


class Radio:
    """the guest's headphone link: pulls on a schedule that changes every few seconds"""
    PHASES = ("clean", "starved", "gaps", "clean", "stall", "gaps", "starved", "reconnect")

    def __init__(self, lib):
        self.lib, self.t, self.next_pull, self.phase_at, self.phase = lib, 0.0, 0.0, 0.0, 0
        self.pulled = self.pulls = self.reconnects = 0
        self.longest = 0.0
        self.lib.soak_headset(1)

    def service(self, block, pcm):
        self.t = block * MS
        self.lib.soak_time(int(self.t))
        self.lib.soak_tap(pcm)
        if block % 7 == 0:                          # the main loop's encoder pass (ble_media_service, ~5 ms)
            self.lib.soak_service()
        if self.t - self.phase_at >= 7000:
            self.phase_at, self.phase = self.t, (self.phase + 1) % len(self.PHASES)
            if self.PHASES[self.phase] == "reconnect":
                self.lib.soak_headset(0)
                self.lib.soak_headset(1)
                self.reconnects += 1
        if self.t < self.next_pull:
            return
        kind = self.PHASES[self.phase]
        period = PACKET_MS / (0.65 if kind == "starved" else 1.04)
        k = int(self.t / period)
        if kind == "gaps" and k % 37 == 0:
            period = 150 + 250 * ((k // 37) % 2)
        if kind == "stall" and 2000 <= self.t - self.phase_at < 2600:
            period = 600
        room = (1021, 512, 700, 1001)[k % 4]
        if self.lib.soak_pull(room):
            self.pulled += 1
        self.pulls += 1
        self.longest = max(self.longest, period)
        self.next_pull = self.t + period


def build(root):
    wz_bulk.build(root, "tests/wz_modes_device.c")
    subprocess.run([os.getenv("CC", "cc"), "-O2", "-shared", "-fPIC", "-Wl,-Bsymbolic", *os.getenv("WZ_SAN", "").split(),
                    "-Ifirmware/third_party/libsbc/include", "tests/wz_soak_phones.c",
                    "firmware/third_party/libsbc/src/sbc.c", "firmware/third_party/libsbc/src/bits.c",
                    "-o", root / "soak_phones.so"], cwd=ROOT, check=True)
    lib = C.CDLL(str(root / "soak_phones.so"))
    lib.soak_tap.argtypes = [C.c_void_p]
    return lib


def main():
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        phones = build(root)
        m = Modes(root, "soak")
        m.share()
        h, g = m.h, m.g
        radio = Radio(phones)
        m.link.sinks[1] = radio                     # the guest's headphones
        m.press(h, "host PLAY", lambda: h.modes_heard() and g.modes_heard())
        minute = int(60000 / MS)
        end = int(MINUTES * minute)
        checks = 0
        for block in range(end):
            m.link.tick()
            if block % 1379 == 0:                   # about once a second
                checks += 1
                assert m.editing() and h.modes_heard() and g.modes_heard(), (block * MS, m.state())
                assert not phones.soak_stuck() and not phones.soak_bad(), (block * MS, radio.PHASES[radio.phase])
            if block % (minute // 4) == minute // 8:
                (g if block // (minute // 4) % 2 else h).device_step(block % 16)   # an edit, both units in turn
            if block % (2 * minute) == minute:      # STOP and PLAY again, from the guest and then the host
                unit = g if block // (2 * minute) % 2 == 0 else h
                m.press(unit, "STOP", lambda: not h.playing() and not g.playing())
                m.press(unit, "PLAY", lambda: h.modes_heard() and g.modes_heard())
        result = (C.c_uint * 5)()
        phones.soak_result(result)
        stats = dict(zip(("shed_packets", "rejected_taps", "queue_stalls", "lowest_bitpool", "longest_queue_ms"), result))
        assert radio.pulled > 0.8 * radio.pulls * 0.9 and phones.soak_packets() == radio.pulled
        print(f"ok  {MINUTES:g} simulated minutes linked and streaming: the guest stayed EDITING and playing ({checks} "
              f"checks); {radio.pulled} packets in {radio.pulls} pulls, all within the room offered and decodable; "
              f"{radio.reconnects} headset reconnects; longest pull gap {radio.longest:.0f} ms; {stats}")


if __name__ == "__main__":
    main()

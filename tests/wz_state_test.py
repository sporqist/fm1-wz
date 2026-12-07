#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Deterministic loss, replay and authority changes across a real session."""
import ctypes as C
import os
from pathlib import Path
import subprocess
import tempfile
from session_pair import HOME, OK, PLAY, ROOT, device, take
from session_replica_test import choose


class Session:
    def __init__(self, folder, lib, name):
        self.h, self.g = self.pair = [device(folder, lib, f"{name}-{i}") for i in range(2)]
        self.stamp = 24000000
        self.pcm = (C.c_int32 * 64)()
        self.queries = []
        self.drop = False
        self.lost = 0
        for i, d in enumerate(self.pair):
            choose(d, bool(i))
            d.device_known_peer()
            d.device_open_session_row()
            d.replica_test_patch(47 if not i else 22)
        self.until(self.g.replica_test_clock)
        for d in self.pair:
            d.device_button(OK)
        self.until(self.ready)
        for d in self.pair:
            d.device_button(HOME)
        self.h.device_button(PLAY)
        self.until(lambda: self.h.playing() and self.g.playing())

    def ready(self):
        return self.h.state_ready() and self.g.state_ready()

    def tick(self):
        self.stamp += 32 * 544
        for d, offset in zip(self.pair, (0, 120000)):
            d.replica_test_time(self.stamp, offset)
            d.replica_test_render(self.pcm, 32)
            d.replica_test_wire()
        for src, dst in (self.pair, self.pair[::-1]):
            p = take(src)
            if p[:1] == b"\xb0":
                self.queries.append(p)
            if self.drop and p[:1] == b"\xb4":
                self.lost += 1
                continue
            if p:
                dst.device_rx(p, len(p))

    def until(self, check, limit=14000):
        for i in range(limit):
            if check():
                return
            self.tick()
        raise AssertionError((self.stamp, [(d.mode(), d.bulk_part(), d.bulk_epoch(), d.mixer_level(0))
                                           for d in self.pair]))

    def repair(self):
        h, g = self.pair
        self.until(lambda: g.bulk_part() == 1 and not h.state_queued())
        old = h.mixer_level(0)
        assert g.mixer_level(0) == old
        new = 61 if old != 61 else 62
        assert h.state_set(0, new) == 1
        self.until(lambda: h.mixer_level(0) == g.mixer_level(0) == new)
        assert g.bulk_part() != 0
        self.drop = True
        assert h.state_set(0, old) == 1
        self.until(lambda: h.mixer_level(0) == old)
        assert self.lost and g.mixer_level(0) == new
        self.queries.clear()
        self.until(lambda: sum(q[1] == 0 for q in self.queries) >= 3)
        assert h.mixer_level(0) == g.mixer_level(0) == old, (h.mixer_level(0), g.mixer_level(0))
        print("PASS A-B-A recovery after losing every publication of the return edit")

    def replay(self):
        h, g = self.pair
        old = self.queries[0], self.queries[-1]
        epoch = h.bulk_epoch()
        for d in self.pair:
            d.state_disconnect()
        for d in self.pair:
            d.device_link(1)
        self.until(g.replica_test_clock)
        for d in self.pair:
            d.state_join()
        self.until(self.ready)
        new_epoch = h.bulk_epoch()
        assert new_epoch != epoch and g.bulk_epoch() == new_epoch
        self.until(lambda: h.playing() and g.playing())
        assert h.state_set(0, 60) == 1
        for q in old:
            h.device_rx(q, len(q))
            assert h.bulk_epoch() == new_epoch and h.state_queued(), (h.bulk_epoch(), new_epoch, h.state_queued())
        self.until(lambda: h.mixer_level(0) == g.mixer_level(0) == 60)
        print("PASS delayed opening and steady queries cannot roll back a new session")

    def disconnect(self):
        h, g = self.pair
        assert h.state_set(0, 71) == 1
        assert h.live_level(0) == 71 and h.mixer_level(0) != 71
        for i in range(1, 80):
            assert h.state_set(1 + i % 7, i) == 1
        assert h.state_queued() == 80
        h.state_disconnect()
        for _ in range(240):
            self.tick()
        assert h.mixer_level(0) == 71, h.mixer_level(0)
        assert not h.state_queued()
        for i in range(73, 80):
            assert h.mixer_level(1 + i % 7) == i
        print("PASS all 80 accepted edits survive link loss in order before presentation")


def run(folder, lib):
    for name in ("repair", "replay", "disconnect"):
        getattr(Session(folder, lib, name), name)()


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Tests require Python assertions")
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work)
        lib = folder / "state.so"
        subprocess.run([os.environ.get("CC", "cc"), "-O2", "-shared", "-fPIC", "-Wl,-Bsymbolic",
                        "-Wno-int-to-pointer-cast", "-DSESSION_WIRE_CLOCK", "-DFELUCCA_BLE=1",
                        "-DFELUCCA_HEADPHONE_AUDIO=1", "-DWZ_WIFI_SESSION=1", "-Ibuild/gen",
                        "-Ifirmware/src", "tests/wz_state_device.c", "-o", lib, "-lm"], cwd=ROOT, check=True)
        run(folder, lib)

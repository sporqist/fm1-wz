#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Deterministic FM-Link timings with two independent mixers and SBC receivers."""
import argparse
from collections import deque
import ctypes as C
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from headphone_pair import PCM
from session_pair import HOME, K1, OK, PRESETS, ROOT, device, take
from session_replica_test import choose

TICKS = 32 * 544


def ms(blocks):
    return round(blocks * TICKS / 24000, 2)


class Sink:
    def __init__(self, folder, index):
        path = folder / f"receiver-{index}.so"
        shutil.copyfile(folder / "phones.so", path)
        self.lib = C.CDLL(str(path))
        self.rate = (44100, 48000)[index]
        self.lib.endpoint_headset(self.rate)
        self.output = PCM()
        self.frames = self.high = self.peak = self.last = self.gap = 0

    def service(self, block, pcm):
        self.lib.pair_render(pcm)
        self.high = max(self.high, self.lib.pair_pcm())
        # Unequal service schedules. Model a periodic local foreground stall.
        if block % 1379 < (21 if self.rate == 44100 else 33):
            return
        self.lib.headphone_audio_service()
        if block % (5 if self.rate == 44100 else 6) == 0:
            frames = self.lib.endpoint_listen(self.output)
            if frames:
                self.gap = max(self.gap, block - self.last)
                self.last = block
                self.frames += frames
                self.peak = max(self.peak, max(map(abs, self.output[:2*frames])))

    def report(self):
        assert self.peak and self.lib.pair_dropped() == 0
        return dict(hz=self.rate, decoded=self.frames, peak=self.peak, max_pcm=self.high,
                    max_pull_gap_ms=ms(self.gap), dropped=self.lib.pair_dropped(),
                    encoded_stalls=self.lib.pair_stalls())


class Pair:
    def __init__(self, folder, reverse, missing=False, delay=11, loss=True):
        units = [device(folder, folder / "local.so", f"unit-{i}") for i in range(2)]
        sinks = [Sink(folder, i) for i in range(2)]
        self.h, self.g = self.units = units[::-1] if reverse else units
        self.sinks = sinks[::-1] if reverse else sinks
        self.mix = [(C.c_int32 * 64)() for _ in units]
        self.queue = deque()
        self.block = self.sent = self.lost = self.copies = self.payload = self.asset_packets = 0
        self.asset_first = self.asset_last = None
        self.delay = 0
        self.transit = delay
        self.missing = missing
        self.loss = loss
        self.inject = self.guard = False
        self.connected = True
        self.trace = {}
        for i, dev in enumerate(self.units):
            choose(dev, bool(i))
            dev.replica_test_patch((47, 22)[i])
        self.h.device_set_layout(1)     # SPLIT 1-4, as these measurements always ran (new settings start SHARED)
        self.h.replica_test_sample_install(0, 32)
        self.h.replica_test_kit_sample()
        self.g.replica_test_sample_install(2, 77)
        self.personal = self.g.replica_test_sample(2)
        if not missing:
            self.g.replica_test_sample_install(0, 32)
        for k in range(8):
            for step in range(16):
                gate = ((5*step + 3*k) % 16) < 9
                if self.h.gate(k, step) != gate:
                    self.h.replica_test_toggle(k, step)
        self.h.replica_test_song()

    def tick(self):
        self.block += 1
        if self.guard:
            before = self.h.rejoin_end()
        for i, dev in enumerate(self.units):
            dev.replica_test_time(24000000 + self.block * TICKS, i * 120000)
            dev.replica_test_render(self.mix[i], 32)
            self.sinks[i].service(self.block, self.mix[i])
            dev.replica_test_wire()
        if self.guard:
            assert self.h.playing() and 0 < self.h.rejoin_end() - before < 512
        for src, dst in ((self.h, self.g), (self.g, self.h)):
            p = take(src)
            if not p or not self.connected:
                continue
            self.sent += 1
            self.payload += len(p)
            if p[:2] == b"\xb3\x0a" and len(p) > 12:
                self.asset_first = self.asset_first or self.block
                self.asset_last = self.block
                self.asset_packets += 1
            if self.inject and self.sent % 97 == 0:
                self.lost += 1
                continue
            self.queue.append((self.block + self.delay, dst, p))
            if self.inject and self.sent % 43 == 0:
                self.copies += 1
                self.queue.append(self.queue[-1])
        while self.queue and self.queue[0][0] <= self.block:
            _, dst, p = self.queue.popleft()
            dst.device_rx(p, len(p))

    def wait(self, label, condition, limit=80000):
        start = self.block
        for _ in range(limit):
            self.tick()
            if condition():
                delta = ms(self.block - start)
                self.trace[label] = delta
                return
        raise AssertionError((label, self.block, self.h.mode(), self.g.mode(), self.g.replica_test_blocked(),
                              self.h.playing(), self.g.playing(), self.g.rejoin_warming(), self.trace))

    def ready(self):
        return self.h.replica_test_live() and self.g.replica_test_ready() and self.g.replica_test_clock()

    def tracks(self):
        return all(self.h.device_track_hash(k) == self.g.device_track_hash(k) for k in range(8))

    def run(self):
        h, g = self.units
        self.wait("clock", g.replica_test_clock)
        self.delay = self.transit
        start = self.block
        self.inject = self.loss
        h.device_button(OK)
        g.device_button(OK)
        h.device_button(HOME)
        old = self.payload
        if self.missing:
            assert not g.replica_test_sample(0)
            self.wait("edit_during_transfer", lambda: self.asset_packets > 5)
            h.local_knob(1, 71)
            h.replica_test_toggle(2, 7)
        self.wait("remaining_join", self.ready)
        self.trace.update(join_ms=ms(self.block-start), join_payload=self.payload-old,
                          sample_packets=self.asset_packets,
                          sample_span_ms=ms((self.asset_last or 0)-(self.asset_first or 0)))
        assert h.replica_test_sample(0) == g.replica_test_sample(0) != 0
        assert self.personal == g.replica_test_sample(2) != 0
        if self.missing:
            assert h.knob(1) == g.knob(1) == 71 and h.gate(2, 7) == g.gate(2, 7)
        self.wait("all_tracks", self.tracks)
        g.device_button(HOME)
        assert h.track() == 0 and g.track() == 4
        h.replica_test_start()
        self.wait("play", lambda: h.playing() and g.playing())
        for i in range(8):
            for _ in range(180):
                self.tick()
            user = h if i % 2 == 0 else g
            track = i//2 + (0 if user is h else 4)
            user.device_turn(K1, track - user.track())
            assert user.track() == track
            step = (3 + 5*i) % 16
            target = 1 - h.gate(track, step)
            full = hasattr(g, "device_full_control") and g.device_full_control()   # (bt_edit.c: writes at once)
            if user is g and not full and not g.pair_grid_writable():
                user.device_step(step)
                assert g.detail() == b"WAIT FOR GRID"
                self.wait(f"grid{track}", g.pair_grid_writable, 4000)
                assert h.gate(track, step) == g.gate(track, step) != target
            peer = g if user is h else h
            start = self.block
            user.device_step(step)
            self.wait(f"peer_queue{track}", lambda: peer.pair_step_queued(track), 4000)
            self.wait(f"after_queue{track}", lambda: h.gate(track, step) == g.gate(track, step) == target, 4000)
            self.trace[f"step{track}"] = ms(self.block - start)
        before = h.preset(6)
        g.device_turn(K1, -1)
        if not (hasattr(g, "device_full_control") and g.device_full_control()):
            self.wait("preset_grid", g.pair_grid_writable, 4000)
        g.device_turn(PRESETS, 1)
        if hasattr(g, "core_wifi_code"):
            g.device_button(HOME)  # Close the browser before K1 navigates tracks.
        g.device_turn(K1, 1)
        if hasattr(g, "core_wifi_code") and not hasattr(h, "core_wifi_code"):
            self.wait("preset_unsupported", lambda: g.detail() == b"UPDATE BOTH DEVICES", 8000)
            assert h.preset(6) == before
        else:
            self.wait("preset_host", lambda: h.preset(6) != before, 8000)
        self.wait("preset_return", self.tracks, 8000)
        assert g.track() == 7 and h.track() == 3
        h.replica_test_stop()
        self.wait("stop", lambda: not h.playing() and not g.playing())
        for _ in range(500):
            self.tick()
        assert h.replica_test_play_song() == 0
        self.wait("song", lambda: h.replica_test_row() == g.replica_test_row() == 1 and g.playing())
        self.guard = True
        self.connected = False
        self.queue.clear()
        for dev in self.units:
            dev.device_link(0)
            dev.replica_test_service(0)
        assert h.mode() == g.mode() == 0
        assert g.replica_test_sample(2) == self.personal
        for _ in range(400):
            self.tick()
        self.connected = True
        for dev in self.units:
            dev.device_link(1)
            dev.device_open_session_row()
            dev.device_button(OK)
        start = self.block
        self.wait("warm_project", self.ready)
        self.wait("position", g.rejoin_warming)
        self.trace["validated_ms"] = ms(self.block-start)
        self.wait("bar_wait", lambda: g.playing() and not g.replica_test_quiet())
        self.trace["entry_ms"] = ms(self.block-start)
        self.trace["bar_error"] = h.rejoin_end() & 0x3ffff
        first_signal = None
        rows = set()
        for index in range(6000):
            rows.add(h.replica_test_row())
            if first_signal is None and any(self.mix[1]):
                first_signal = ms(index)
            assert h.replica_test_row() == g.replica_test_row() and h.rejoin_repeat() == g.rejoin_repeat()
            for k in range(8):
                assert h.rejoin_step(k) == g.rejoin_step(k) and h.rejoin_rng(k) == g.rejoin_rng(k)
            self.tick()
        assert {0, 1} <= rows and self.trace["bar_error"] < 256
        assert first_signal is not None
        self.trace["first_guest_pcm_after_entry_ms"] = first_signal
        assert not self.inject or (self.lost and self.copies)
        assert self.block * TICKS < 0xffffffff - 24120000
        return dict(timings=self.trace, elapsed_ms=ms(self.block), sent=self.sent, lost=self.lost,
                    duplicate=self.copies, receivers=[s.report() for s in self.sinks])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json", type=Path)
    args = parser.parse_args()
    if not __debug__:
        parser.error("Use Python without -O, fixture assertions must run")
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        subprocess.run([sys.executable, "tools/pack_factory_samples.py", "build/gen/felucca_samples.h",
                        folder / "felucca_samples.h"], cwd=ROOT, check=True)
        subprocess.run([os.environ.get("CC", "cc"), "-O2", "-shared", "-fPIC", "-Wl,-Bsymbolic",
                        "-Wno-int-to-pointer-cast", "-DSESSION_WIRE_CLOCK", "-DFELUCCA_BLE=1",
                        "-DFELUCCA_HEADPHONE_AUDIO=1", "-I" + str(folder), "-Ibuild/gen", "-Ifirmware/src",
                        "tests/wz_pair_device.c", "-o", folder / "local.so", "-lm"], cwd=ROOT, check=True)
        subprocess.run([os.environ.get("CC", "cc"), "-O2", "-fPIC", "-shared", "-Wl,-Bsymbolic",
                        "-Ifirmware/third_party/libsbc/include", "tests/wz_pair_audio.c",
                        "firmware/third_party/libsbc/src/sbc.c", "firmware/third_party/libsbc/src/bits.c",
                        "-o", folder / "phones.so"], cwd=ROOT, check=True)
        results = {}
        for name, settings in (("ideal", (False, False, 0, False)), ("delay", (False, False, 11, False)),
                               ("cached", (False,)), ("cached_reverse", (True,)),
                               ("missing", (False, True)), ("missing_reverse", (True, True))):
            case = folder / name
            case.mkdir()
            for lib in ("local.so", "phones.so"):
                shutil.copyfile(folder / lib, case / lib)
            results[name] = Pair(case, *settings).run()
            print(name, json.dumps(results[name]), flush=True)
        for name in ("cached", "missing"):
            assert results[name]["timings"] == results[name + "_reverse"]["timings"]
        if args.json:
            args.json.write_text(json.dumps(results, indent=2) + "\n")


if __name__ == "__main__":
    main()

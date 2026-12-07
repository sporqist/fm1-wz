#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Deterministic loss, replay and authority changes across a real session."""
import ctypes as C
import os
from pathlib import Path
import struct
import subprocess
import tempfile
from session_pair import HOME, OK, PLAY, LOCK, PRESET, SOUND, ROOT, device, take
from session_replica_test import choose


class Session:
    def __init__(self, folder, lib, name):
        self.h, self.g = self.pair = [device(folder, lib, f"{name}-{i}") for i in range(2)]
        self.stamp = 24000000
        self.pcm = (C.c_int32 * 64)()
        self.queries = []
        self.hold = {}
        self.beacon = None
        self.drop = False
        self.lost = 0
        for i, d in enumerate(self.pair):
            choose(d, bool(i))
            d.device_known_peer()
            d.device_open_session_row()
            d.replica_test_patch(47 if not i else 22)
        if name == "scope":
            assert self.h.device_shared_save_fixture(0, 47)
        if name == "assets":
            self.h.state_banks()
            self.g.replica_test_sample_install(0, 69)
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
            if p[:1] == b"S" and len(p) == 20:
                self.beacon = p
            if (p[:1], len(p)) in self.hold:
                self.hold[p[:1], len(p)] = p
                continue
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

    def scope(self):
        h, g = self.pair
        start = h.state_scope()
        assert self.beacon and start and start == g.state_scope()
        old = self.beacon
        self.hold = {(b"P", 14): None, (b"\xb4", 19): None}
        assert g.state_turn(7) and h.state_hit() == 1
        self.until(lambda: all(self.hold.values()), 48)
        ping, note = self.hold.values()
        tempo = h.state_tempo()
        h.replica_test_stop()
        self.until(lambda: not h.playing() and not g.playing() and
                   start != h.state_scope() == g.state_scope())
        # Reject a live operation even though its epoch, deadline and
        # unused serial would be valid without the run boundary.
        assert g.state_accepts_time(int.from_bytes(note[7:11], "little"))
        assert not g.state_queued()
        g.device_rx(note, len(note))
        assert not g.state_queued()
        play = ping[:7] + b"\x01\x00\x00" + ping[10:]
        for p in (ping, ping[:10], play, play[:10]):
            h.device_rx(p, len(p))
            assert h.state_tempo() == tempo and not h.state_due()
        # Give the delayed beacon an otherwise valid new sequence number.
        seq = g.state_seq()
        late = old[:1] + bytes([(seq + 1) & 255]) + old[2:]
        for p in (late, late[:17]):
            g.device_rx(p, len(p))
            assert g.state_seq() == seq and not g.playing()
        self.hold.clear()
        self.until(lambda: not h.state_queued())
        for _ in range(40):
            self.tick()
        assert h.state_tempo() == tempo

        def send(p):
            h.device_rx(p, len(p))
            return take(h)

        # Reload the very same named slot, with unchanged values and mask.
        # Grants remain within their one second lifetime in both cases.
        read = struct.pack("<cBBI", b"g", 4, 0, 801)
        result = send(read)
        assert result[0:1] == b"v" and result[11]
        edit = b"e" + read[1:] + result[7:11] + b"\x01\x00"
        before = h.gate(4, 0)
        scope = h.state_scope()
        assert h.device_load_saved_slot(0)
        assert send(edit)[:1] == b"v"
        assert h.gate(4, 0) == before and h.state_scope() >> 8 != scope >> 8
        query = struct.pack("<c4BIIBh", b"j", 4, 2, 0, 0, 802, 0, 1, 1)
        result = send(query)
        assert result[:1] == b"k" and result[9] & 1
        edit = query[:9] + result[5:9] + b"\x02\x01\x00"
        level = h.mixer_level(4)
        assert h.device_load_saved_slot(0)
        assert send(edit)[9] >> 4 == 1
        assert h.mixer_level(4) == level and not h.state_queued()
        self.until(lambda: g.state_scope() == h.state_scope())
        # Current-scope control remains available after the refusals.
        assert g.state_turn(1)
        self.until(lambda: h.state_tempo() == tempo + 1)
        assert g.state_turn(0)
        self.until(lambda: h.playing() and g.playing())
        assert g.state_scope() == h.state_scope()
        print("PASS scoped STATE, hit, transport, tempo, menu and grid across STOP and identical slot reload")

    def assets(self):
        h, g = self.pair
        original = g.replica_test_sample(0)
        assert original != h.replica_test_sample(0)
        self.until(lambda: not h.state_queued())
        request = 0

        def edit(track, section, field, target=0, turn=1):
            nonlocal request
            token = 0
            for op in (1, 2 if turn else 3):  # VALUE, then TURN or APPLY
                request += 1
                packet = struct.pack("<c4BIIBh", b"j", track, section, field, target,
                                     request, token, op, turn)
                h.device_rx(packet, len(packet))
                reply = take(h)
                assert reply[:5] == b"k" + struct.pack("<I", request), reply
                token = int.from_bytes(reply[5:9], "little")
                assert token and (op != 1 or reply[9] & (1 if turn else 2)), reply
            return reply[9] >> 4 & 7

        before = h.state_locks()
        assert edit(4, SOUND, 5) == 3  # sampler SET
        assert edit(4, LOCK, h.state_set_id()) == 3
        assert edit(4, SOUND, 9) == 3  # layer SET
        assert edit(5, SOUND, 11) == 3  # activate a latent user layer
        assert edit(4, PRESET, 0, h.state_user(), 0) == 3
        assert h.state_local_bank() < 0
        assert not h.state_queued() and h.state_locks() == before and not h.state_bank()
        assert edit(4, SOUND, 11) == 0  # layer on a factory set
        assert h.state_queued()
        h.replica_test_stop()
        self.until(lambda: not h.playing() and not g.playing() and not h.state_queued())
        assert edit(4, SOUND, 5) == 0
        self.until(lambda: h.state_bank() == g.state_bank() == 1)
        self.until(lambda: g.state_mapped() == h.replica_test_sample(0))
        assert original == g.replica_test_sample(0)
        print("PASS guest SET, layer, step lock and legacy preset obey the asset gate")


def run(folder, lib):
    for name in ("repair", "replay", "disconnect", "assets", "scope"):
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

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
        self.h.device_set_layout(1)   # (authority changes need SPLIT; new settings start SHARED, bt_set.c)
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
        if name in ("scope", "cue"):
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
            if "yes" in self.hold and p[:2] == b"g\xff" and p[3] == 3:
                self.hold["yes"] = p
                continue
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

    def exchange(self, p):
        # Deliver a survey response already in the one-packet outbox first.
        prior = take(self.h)
        if prior:
            self.g.device_rx(prior, len(prior))
        self.h.device_rx(p, len(p))
        return take(self.h)

    def delay_acceptance(self):
        h, g = self.pair
        rev = h.state_rev()
        assert h.state_mask() == g.state_mask() == 15 and h.state_offer()
        self.until(lambda: g.state_phase() == 2)
        self.hold["yes"] = None
        assert g.state_answer()
        self.until(lambda: self.hold["yes"] is not None)
        for _ in range(320):
            self.tick()
            assert h.state_rev() == g.state_rev() == rev
        answer = self.hold.pop("yes")
        h.device_rx(answer, len(answer))
        self.until(lambda: h.state_phase() == g.state_phase() == 4 and h.state_wait() <= 42)
        return answer

    def fill_at_boundary(self):
        h = self.h
        def control(track, request, turn=0, token=0):
            return struct.pack("<c4BIIBh", b"j", track, 2, 0, 0, request, token,
                               2 if turn else 1, turn)
        assert not h.state_queued()
        for i in range(79):
            assert h.state_set_local(i % 4, 16 + i)
        assert h.state_queued() == 79
        grant = self.exchange(control(4, 340))
        assert grant[:1] == b"k" and grant[9] & 1, grant
        before = h.mixer_level(4)
        reply = self.exchange(control(4, 341, 3, int.from_bytes(grant[5:9], "little")))
        assert reply[9] >> 4 == 0 and h.state_queued() == 80
        expected = h.live_level(4)
        assert expected != before
        busy = self.exchange(control(5, 342))
        refused = self.exchange(control(5, 343, 1, int.from_bytes(busy[5:9], "little")))
        assert refused[9] >> 4 == 2 and h.state_queued() == 80
        last = self.exchange(control(4, 344))
        stale = control(4, 345, 7, int.from_bytes(last[5:9], "little"))
        return expected, stale

    def saturated(self, stop=False):
        h, g = self.pair
        rev = h.state_rev()
        ack = self.delay_acceptance()
        accepted, stale = self.fill_at_boundary()
        self.until(lambda: h.state_mask() == g.state_mask() == 31)
        assert 16 < h.state_queued() < 80
        assert h.state_rev() == g.state_rev() == rev + 1
        assert h.live_level(4) == accepted and h.mixer_level(4) != accepted
        h.device_rx(ack, len(ack))
        assert self.exchange(stale)[9] >> 4 == 3
        if stop:
            assert h.state_capture() == 1 and h.state_hit() == 1
            old_pan, locks = h.state_pan(), h.state_locks()
            h.replica_test_stop()
            self.until(lambda: not h.playing() and not g.playing())
        age = h.state_age()
        assert h.state_set_local(4, 89)
        assert h.live_level(4) == 89
        self.until(lambda: not h.state_queued())
        assert h.mixer_level(4) == 89, (stop, accepted, h.mixer_level(4))
        self.until(lambda: g.mixer_level(4) == 89)
        if stop:
            for _ in range(600):
                self.tick()
            assert h.state_pan() == old_pan and h.state_locks() == locks and h.state_age() == age
        assert self.ready() and h.state_rev() == g.state_rev() == rev + 1
        for i in range(75, 79):
            assert h.mixer_level(i % 4) == i + 16
        print("PASS saturated handover, stopped" if stop else "PASS saturated handover, playing")

    def stopped(self):
        self.saturated(True)

    def cue(self):
        h, g = self.pair
        assert h.state_offer()
        self.until(lambda: g.state_phase() == 2)
        self.hold["yes"] = None
        assert g.state_answer()
        self.until(lambda: self.hold["yes"] is not None)
        now = h.state_scope()
        bpm = h.state_tempo()
        assert g.state_turn(3) and not h.state_queue_variation()
        self.until(lambda: h.state_tempo() == g.state_tempo() == bpm + 3)
        self.until(lambda: h.state_cue_ready() and g.state_cue_ready())
        assert h.state_mask() == g.state_mask() == 15
        self.until(lambda: h.state_variation() == 3)
        self.until(lambda: now != h.state_scope() == g.state_scope())
        assert h.gate(0, 2) == g.gate(0, 2) == 0 and h.gate(0, 5) == g.gate(0, 5) == 1
        late = self.hold.pop("yes")
        h.device_rx(late, len(late))
        self.until(lambda: h.state_mask() == g.state_mask() == 31 and self.ready())
        assert h.playing() and g.playing() and h.state_tempo() == g.state_tempo() == bpm + 3
        print("PASS tempo and cued variation while handover acceptance is in flight")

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

        # Reload the very same named slot, with unchanged values and mask.
        # Grants remain within their one second lifetime in both cases.
        read = struct.pack("<cBBI", b"g", 4, 0, 801)
        result = self.exchange(read)
        assert result[0:1] == b"v" and result[11]
        edit = b"e" + read[1:] + result[7:11] + b"\x01\x00"
        before = h.gate(4, 0)
        scope = h.state_scope()
        assert h.device_load_saved_slot(0)
        assert self.exchange(edit)[:1] == b"v"
        assert h.gate(4, 0) == before and h.state_scope() >> 8 != scope >> 8
        query = struct.pack("<c4BIIBh", b"j", 4, 2, 0, 0, 802, 0, 1, 1)
        result = self.exchange(query)
        assert result[:1] == b"k" and result[9] & 1
        edit = query[:9] + result[5:9] + b"\x02\x01\x00"
        level = h.mixer_level(4)
        assert h.device_load_saved_slot(0)
        assert self.exchange(edit)[9] >> 4 == 1
        assert h.mixer_level(4) == level and not h.state_queued()
        self.until(lambda: g.state_scope() == h.state_scope())
        # Current-scope control remains available after the refusals.
        assert g.state_turn(1)
        self.until(lambda: h.state_tempo() == tempo + 1)
        assert g.state_turn(0)
        self.until(lambda: h.playing() and g.playing())
        assert g.state_scope() == h.state_scope()
        # This time the guest has the future hit in RAM at STOP.
        self.until(lambda: not h.state_queued() and not g.state_queued())
        assert h.state_hit() == 1
        self.until(lambda: g.state_queued())
        h.replica_test_stop()
        self.until(lambda: not h.playing() and not g.playing())
        ages = h.state_age(), g.state_age()
        for _ in range(180):
            self.tick()
        assert not h.state_queued() and not g.state_queued()
        assert ages == (h.state_age(), g.state_age())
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
                reply = self.exchange(packet)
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
    for name in ("repair", "replay", "disconnect", "assets", "scope", "saturated", "stopped", "cue"):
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

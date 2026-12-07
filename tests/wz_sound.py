#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise both sound browsers, the isolated headset bus and staged patch switches."""
import ctypes as C
import os
from pathlib import Path
import tempfile
from unittest.mock import patch

from session_pair import device, EDIT, PRESETS, HOME, K1, K2, K3, OK, BACK, ROOT
import wz_bulk
import wz_pair


def shoot(d, name):
    assert d.session_draw_pixels() >= 0
    d.device_screen(os.fsencode(ROOT / "build" / ("sounds-" + name + ".ppm")))


def hold(d):
    d.device_button_state(EDIT, 1)
    d.replica_test_time(24000000 + 24000000, 0)
    d.device_panel()
    d.device_button_state(EDIT, 0)
    assert d.sound_open() and d.sound_preview()


def solo(folder):
    d = device(folder, folder / "wifi.so", "solo")
    d.sound_notice.restype = C.c_char_p
    d.device_restore_boot()
    assert not d.panel_menu()
    d.replica_test_time(24000000, 0)
    track = d.track()
    before, original = d.sound_hash(track), d.page()
    hold(d)
    d.device_turn(PRESETS, 2)
    assert d.sound_notice() == b"CONNECT BT HEADPHONES" and not d.sound_tap()
    d.device_media(1)
    d.sound_master(1024)
    d.device_turn(K1, 1)
    assert d.sound_private() and any(d.sound_tap() for _ in range(150))
    d.sound_master(0)
    assert not d.sound_tap()
    d.sound_load(221)
    assert not d.sound_tap() and not d.sound_private()
    d.sound_load(0)
    d.sound_master(1024)
    d.device_turn(K3, 1)
    assert d.sound_filter()
    d.device_turn(K1, 1)
    shoot(d, "private")
    d.device_button(BACK)
    assert not d.sound_open() and d.sound_hash(track) == before and d.page() == original
    d.device_turn(PRESETS, -1)
    want = d.sound_step(-1)
    assert d.sound_open() and d.sound_cursor() == want
    d.replica_test_wire()
    assert d.preset(track) == want
    shoot(d, "live")
    d.device_button(EDIT)
    d.device_turn(K1, 1)
    d.sound_patch(track)
    partner = d.sound_hash(track)
    d.device_button(OK)
    assert d.sound_armed() and d.sound_hash(track) == partner
    d.device_button(BACK)
    assert d.sound_hash(track) == partner
    d.sound_sample()
    d.device_turn(PRESETS, 1)
    d.device_turn(K3 + 1, 1)
    d.device_turn(K1, 1)
    d.replica_test_wire()
    assert d.sound_slot() == 1
    shoot(d, "samples")
    d.device_button(HOME)
    assert d.sound_capacity()
    for which in range(3):
        for busy in range(2):
            stats = (C.c_uint32 * 6)()
            d.sound_transition(which, busy, stats)
            print("model", which, "fallback", busy, list(stats))
            assert stats[0] == (0 if busy else 256) and stats[5] == 256


class SoundLink(wz_bulk.Link):
    def packet(self, dev):
        p = super().packet(dev)
        if p[:1] in (b"\xbd", b"\xbc") and p[1] & 64:
            if p[0] not in self.seen:
                self.seen.add(p[0])
                return b""
            if dev is self.h:
                self.previous = p
        return p

    def exercise(self):
        h, g = self.units
        g.sound_notice.restype = C.c_char_p
        self.seen = set()
        h.sound_seed(1, 0)
        g.sound_seed(2, 0)
        local = g.sound_bank()
        assert local != h.sound_bank()
        self.wait("clock", g.replica_test_clock)
        self.delay = self.transit
        for d in self.units:
            d.device_button(OK)
        h.device_button(HOME)
        self.wait("ready", self.ready)
        self.wait("tracks", self.tracks)
        g.device_button(HOME)
        h.replica_test_start()
        self.wait("start", lambda: g.playing() and h.playing())
        g.device_media(1)
        g.sound_master(1024)
        g.device_button_state(EDIT, 1)
        for _ in range(1200):
            self.tick()
        g.device_panel()
        g.device_button_state(EDIT, 0)
        assert g.sound_open() and g.sound_preview() and not h.sound_open()
        self.wait("first", g.sound_known)
        original = h.sound_hash(4)
        for _ in range(4):
            if g.sound_cursor() == g.first_user():
                break
            g.device_turn(K2, -1)
        self.wait("bank", lambda: g.sound_ready() and g.sound_private())
        assert g.sound_cursor() == g.first_user() and g.sound_bank() == local, (g.sound_cursor(), g.first_user(), g.sound_bank(), local)
        assert any(g.sound_tap() for _ in range(200))
        assert h.sound_hash(4) == original and self.tracks()
        shoot(g, "host-user")
        g.device_button(OK)
        self.wait("user", lambda: h.preset(4) == g.first_user() and g.sound_ready())
        self.wait("matching", self.tracks)
        assert g.sound_bank() == local and self.seen == {0xbc, 0xbd}
        g.device_turn(K2, 1)
        g.device_turn(PRESETS, 1)
        g.device_turn(PRESETS, 2)
        want = g.sound_cursor()
        self.wait("sweep", lambda: g.sound_ready() and h.preset(4) == want)
        self.wait("same", self.tracks)
        # Change the accepted patch after its metadata has arrived. Even
        # before the next poll, the grant must catch this newer revision.
        for _ in range(90):
            self.tick()
        g.device_button(EDIT)
        g.device_turn(K1, 1)
        for _ in range(70):
            self.tick()
        assert g.sound_preview()
        assert g.sound_snapshot() == g.sound_stamp() == h.sound_hash(4)
        h.sound_patch(4)
        changed = h.sound_hash(4)
        g.device_button(OK)
        assert g.sound_snapshot() != changed
        for _ in range(250):
            self.tick()
        assert g.sound_preview() and g.sound_notice() == b"PATCH CHANGED - RETRY", (g.sound_notice(), g.sound_preview(), g.sound_armed(), changed, h.sound_hash(4))
        for _ in range(100):
            self.tick()
        g.device_button(OK)
        assert g.sound_armed() and h.sound_hash(4) == changed, (g.sound_armed(), h.sound_hash(4), changed, g.sound_notice(), g.sound_preview(), g.sound_ready())
        g.device_button(HOME)
        self.wait("partner_edit", self.tracks, 4000)
        assert not g.sound_open() and not g.sound_private() and h.sound_hash(4) == changed
        h.device_turn(PRESETS, 1)
        target = h.sound_cursor()
        self.wait("host", lambda: h.sound_ready() and h.preset(0) == g.preset(0) == target)
        self.wait("pair", self.tracks)
        assert not g.sound_open() and g.sound_bank() == local
        for s in self.sinks:
            s.report()
        print("paired", self.trace)


def main():
    if not __debug__:
        raise SystemExit("Run tests without -O")
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        wz_bulk.build(root, "tests/wz_sound_device.c")
        solo(root)
        for reverse in (False, True):
            link = SoundLink(root, "pair" + str(reverse), reverse=reverse)
            with patch.object(wz_pair, "take", link.packet):
                link.exercise()


if __name__ == "__main__":
    main()

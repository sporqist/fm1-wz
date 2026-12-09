#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Measure panel-to-peer acceptance and audible-state application by direction."""
from math import ceil
from pathlib import Path
from statistics import median
import tempfile
from unittest.mock import patch

from session_pair import K1, K2, OK, HOME
import wz_bulk
import wz_pair
from wz_pair import ms


def summary(data):
    return dict(median=round(median(data), 2), p95=sorted(data)[ceil(.95 * len(data)) - 1],
                worst=max(data), misses=sum(d >= 20 for d in data))


class Trial(wz_bulk.Link):
    def start(self):
        h, g = self.units
        self.drop = None
        self.query = 0
        self.wait("clock", g.replica_test_clock)
        self.delay = self.transit
        h.device_button(OK)
        g.device_button(OK)
        h.device_button(HOME)
        self.wait("ready", self.ready)
        self.wait("tracks", self.tracks)
        g.device_button(HOME)
        h.replica_test_start()
        self.wait("start", lambda: h.playing() and g.playing())
        self.wait("grid", g.pair_grid_writable)
        self.inject = self.loss

    def packet(self, dev):
        p = super().packet(dev)
        if self.old_host and p[:1] == b"\xb8":
            return b""                  # a host without guest full control never answers EDIT (bt_edit.c)
        if p[:1] == b"j":
            if p[13] == 1:
                self.query += 1
            else:
                self.last_turn = p
        if p and self.drop == p[0]:
            self.drop = None
            return b""
        return p

    def measure(self, guest, knob):
        h, g = self.units
        user, peer = (g, h) if guest else (h, g)
        track = user.track()
        accepted, applied, skew = [], [], []
        for i in range(32):
            step = (5 * i + 3) % 16
            value = (lambda dev: dev.mixer_level(track)) if knob else (lambda dev: dev.live_gate(track, step))
            old = value(h)
            assert old == value(g), (i, track, step, old, value(g), h.gate(track, step), g.gate(track, step), g.bulk_part())
            start = self.block
            if knob:
                user.device_turn(K2, -1 if old > 65 else 1)
                self.wait("accepted", lambda: peer.live_level(track) != old, 400)
            else:
                user.device_step(step)
                self.wait("accepted", lambda: peer.pair_step_queued(track), 400)
            accepted.append(ms(self.block - start))
            self.wait("first", lambda: value(h) != old or value(g) != old, 400)
            first = self.block
            self.wait("both", lambda: value(h) == value(g) != old, 400)
            applied.append(ms(self.block - start))
            skew.append(ms(self.block - first))
            if guest and knob:
                self.wait("ack", lambda: not g.live_turns(), 400)
        print("guest" if guest else "host", "knob" if knob else "step", summary(accepted),
              "engine", summary(applied), "skew", max(skew), "reads", self.query)
        assert max(skew) <= 1.46
        return median(accepted), median(applied)

    def mixer(self):
        h, g = self.units
        h.live_desk(0)
        g.live_desk(1)
        self.wait("partner labels", lambda: h.live_named(0) & g.live_named(1), 500)
        for user in (h, g):
            track = user.track()
            old = h.mixer_level(track)
            user.device_turn(K1, -1 if old > 65 else 1)
            self.wait("mixer level", lambda: h.mixer_level(track) == g.mixer_level(track) != old, 500)
            self.wait("ack", lambda: not g.live_turns(), 500)

    def conflict(self):
        h, g = self.units
        track = g.track()
        self.wait("grid", g.pair_grid_writable)
        # A retried relative TURN must commit once even if its reply is lost.
        for _ in range(250):
            self.tick()
        self.wait("fresh", g.live_fresh_grid, 400)
        old = h.mixer_level(track)
        previous = self.last_turn[5:9]
        g.device_turn(K2, 1)
        self.wait("grant", lambda: self.last_turn[5:9] != previous, 400)
        self.drop = ord("k")
        self.wait("turn", lambda: h.live_level(track) != old, 400)
        expected = h.live_level(track)
        self.wait("ack", lambda: not g.live_turns(), 400)
        self.wait("both", lambda: h.mixer_level(track) == g.mixer_level(track) != old, 400)
        assert self.drop is None and h.mixer_level(track) == expected
        old = h.mixer_level(track)
        reads = self.query
        h.live_revoke()
        g.device_turn(K2, -1)
        self.wait("refused", lambda: not g.live_turns(), 400)
        assert self.query == reads and g.detail() == b"CHECK TRACKS VALUE", (self.query, reads, g.detail())
        stale = self.last_turn
        h.device_rx(stale, len(stale))
        for _ in range(100):
            self.tick()
        assert h.live_level(track) == g.live_level(track) == old
        # Lose the first publication of a note and exercise scheduled retry.
        self.drop = 0xb4
        old = h.live_gate(0, 3)
        h.device_step(3)
        self.wait("note_retry", lambda: g.pair_step_queued(0), 400)
        assert self.drop is None
        self.wait("both", lambda: h.live_gate(0, 3) == g.live_gate(0, 3) != old, 400)


def main():
    if not __debug__:
        raise SystemExit("Tests require Python without -O")
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        wz_bulk.build(root, "tests/wz_live_device.c")
        for model, loss, reverse, old in (("legacy", False, False, False), ("wifi", False, False, False),
                                          ("wifi", True, False, False), ("wifi", True, True, False),
                                          ("wifi", False, False, True)):
            print(model, loss, reverse, "older host" if old else "")
            pair = Trial(root, f"{model}-{loss}-{reverse}-{old}", host=model, guest=model,
                         reverse=reverse, loss=loss)
            pair.old_host = old
            with patch.object(wz_pair, "take", pair.packet):
                pair.start()
                for knob in (False, True):
                    for guest in (False, True):
                        accepted, applied = pair.measure(guest, knob)
                        if model == "wifi":
                            assert accepted < 20 and applied < 45
                        else:
                            assert applied >= 48
                if old:
                    pair.conflict()     # (the guest's TRACKS turns and grid: the older host's native path)
                if model == "wifi" and not loss:
                    pair.mixer()
                assert pair.tracks()
                for sink in pair.sinks:
                    sink.report()
                assert not pair.h.live_rejected()


if __name__ == "__main__":
    main()

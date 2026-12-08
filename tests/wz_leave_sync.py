#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""LEAVE on the guest while it is SYNCING PROJECT (hardware, 2026-12-08: the guest restarted when it confirmed LEAVE
after about two minutes of a stuck project sync).

Two Wi-Fi edition cores (tests/wz_bulk_device.c) join; the guest leaves at several points of the replica transfer:
during the samples, during the project, and after every host packet has stopped reaching it (the stuck sync). The
host keeps sending its bulk replies after the leave, as a host does until the link times out. The guest must
restore its own project and sample, stay out of the session and keep running. Build with WZ_SAN to run the cores
under AddressSanitizer and UBSan (WZ_SAN="-fsanitize=address,undefined -fno-sanitize-recover=all")."""
import os
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import wz_bulk  # noqa: E402
import wz_pair  # noqa: E402
from session_pair import HOME, OK  # noqa: E402


def leave_during(root, name, when, stuck=False):
    link = wz_bulk.Link(root, name)
    link.starve = False

    def take(dev):                                  # a stuck sync: the host's replica replies never arrive
        p = link.packet(dev)
        return b"" if link.starve and dev is link.h and p[:1] == bytes([0xB3]) else p
    with patch.object(wz_pair, "take", take):
        run(link, name, when, stuck)


def run(link, name, when, stuck):
    h, g = link.units
    link.wait("clock", g.replica_test_clock)
    link.delay = link.transit
    h.device_button(OK)
    g.device_button(OK)
    h.device_button(HOME)
    link.wait(name, lambda: g.mode() and when(link, g))
    if stuck:                                       # the link stays up, the replica replies are lost
        link.starve = True
        for _ in range(12000):
            link.tick()
        assert g.mode() and not g.bulk_ready(), "the stuck sync finished by itself"
        link.starve = False
    part = g.bulk_part()
    assert not g.bulk_ready(), "left after the sync, not during it"
    assert g.device_leave(), "LEAVE refused"
    assert not g.mode()
    for _ in range(4000):                           # the host keeps answering until it notices
        link.tick()
        assert not g.mode(), "the guest rejoined after LEAVE"
    assert g.replica_test_sample(2) == link.personal
    print(f"ok  Guest LEAVE during sync ({name}, replica part {part}{', after a stuck sync' if stuck else ''}): "
          f"own project and sample restored, stays out, keeps running")


def main():
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        wz_bulk.build(root)
        # (wz_bulk_device.c: the guest validates parts 10..22, the sample side, then takes the project, 0..9)
        samples = lambda link, g: 14 <= g.bulk_part() <= 22                              # noqa: E731
        project = lambda link, g: 3 <= g.bulk_part() <= 9                                # noqa: E731
        leave_during(root, "samples", samples)
        leave_during(root, "project", project)
        leave_during(root, "stuck", project, stuck=True)
    print("Guest LEAVE during a project sync passed")


if __name__ == "__main__":
    main()

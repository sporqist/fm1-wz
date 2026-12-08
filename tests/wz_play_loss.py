#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""PLAY and STOP from both panels of a linked Wi-Fi session while control frames are lost (hardware, 2026-12-08:
after linking, PLAY/STOP did nothing on a link that lost and corrupted many frames).

The guest's PLAY is a request to the host: bt_transport.c link_control() refuses it with SYNCING until the replica is
ready and the clock offset known (bt_fml.off_ok), then every FM-Link ping ('P', every 100..150 ms) carries it until the
host's acknowledgement ('Q' with the serial) arrives, for up to three seconds. The host's PLAY waits for a guest
query that proves the guest holds the same project (bt_replica.c release_start). Here the first request pings and the
first acknowledgements are lost, and one frame in seven of everything else; both transports must still start and stop
together from either panel."""
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import wz_bulk  # noqa: E402
import wz_pair  # noqa: E402
from session_pair import HOME, OK, PLAY  # noqa: E402


def main():
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        wz_bulk.build(root)
        link = wz_bulk.Link(root, "play")
        h, g = link.units
        lost = {"request": 0, "ack": 0, "other": 0}
        budget = {"request": 0, "ack": 0}
        n = [0]

        def take(dev):
            p = link.packet(dev)
            if not p:
                return p
            if dev is g and p[:1] == b"P" and len(p) >= 10 and p[6] and p[7] in (1, 2) and budget["request"]:
                budget["request"] -= 1
                lost["request"] += 1
                return b""
            if dev is h and p[:1] == b"Q" and len(p) >= 11 and p[10] and budget["ack"]:
                budget["ack"] -= 1
                lost["ack"] += 1
                return b""
            n[0] += 1
            if budget.get("lossy") and n[0] % 7 == 0 and p[:1] in (b"P", b"Q", b"T", b"S"):
                lost["other"] += 1
                return b""
            return p

        def press(dev, label, want):
            dev.device_button(PLAY)
            link.wait(label, lambda: bool(h.playing()) == want and bool(g.playing()) == want, 8000)
            return link.trace[label]

        with patch.object(wz_pair, "take", take):
            link.wait("clock", g.replica_test_clock)
            link.delay = link.transit
            h.device_button(OK)
            g.device_button(OK)
            h.device_button(HOME)
            link.wait("ready", link.ready)
            g.device_button(HOME)
            budget.update(request=4, ack=3, lossy=1)
            times = [press(g, "guest_play", True)]
            assert lost["request"] == 4, lost
            budget.update(request=4, ack=3)
            times.append(press(g, "guest_stop", False))
            times.append(press(h, "host_play", True))
            times.append(press(h, "host_stop", False))
    print(f"ok  PLAY/STOP from the guest and the host took effect on both units with {lost['request']} request "
          f"pings, {lost['ack']} acknowledgements and {lost['other']} other control frames lost "
          f"(ms: {', '.join(f'{t:.0f}' for t in times)})")


if __name__ == "__main__":
    main()

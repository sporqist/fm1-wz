#!/usr/bin/env python3
"""The arpeggiators in a shared session (firmware/src/bt_arp.c, seq.c arp_*), two Wi-Fi edition panel cores and a
simulated link (wz_fullctl_test.Link).

Each player's arp plays on both units from its inputs only: the settings (ARP ids as knobs, through EDIT / ACK and the
replica) and the chord, stamped by the host and applied at its tick on both. Checked: the host's arp (track 0, UP) and the
guest's (track 1, RND with random accents at 1/32) play the same steps on both units (each step's track, note and accent, by its arp
step N), stopped and playing, through chord changes; a host chord lost on the air is repaired by the refresh. (Outside
a session each unit's arp is its own: arp_test.c.)"""
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from session_pair import PLAY  # noqa: E402
from session_replica_test import compile_pair  # noqa: E402
from wz_fullctl_test import Link  # noqa: E402

MODE, RATE, OCT, GATE, LATCH, ACC, SLIDE = range(7)
UP, RND = 1, 5
RP_NOTE = 0xB4
LIVE_ARP_HI, LIVE_ARP = 18, 19
BLOCKS_A_SECOND = 1380                       # (32 samples a block)


def same_steps(link, o, label, window=24, need=6):
    """player o's last window steps, played by both units alike (and some played)"""
    h, g = link.units
    end = min(h.device_arp_next(o), g.device_arp_next(o)) - 2
    played = 0
    for n in range(max(end - window, 0), end):
        a, b = h.device_arp_log(o, n), g.device_arp_log(o, n)
        assert a == b, (label, o, n, hex(a), hex(b))
        played += a != 0
    assert played >= need, (label, o, played, end)
    return played


def run(folder, lib):
    link = Link(folder, lib)
    h, g = link.units
    done = []

    link.join()
    # the settings: the host's on track 0, the guest's on track 1 (through EDIT and the host's echo)
    h.device_arp_edit(0, MODE, UP)
    for i, v in ((MODE, RND), (RATE, 5), (OCT, 2), (ACC, 5)):
        g.device_arp_edit(1, i, v)
    link.until(lambda: all(h.device_arp_get(k, i) == g.device_arp_get(k, i) for k in (0, 1) for i in range(7)) and
               h.device_arp_get(1, MODE) == RND and h.device_arp_get(1, ACC) == 5 and h.device_arp_get(0, MODE) == UP,
               "arp settings")
    link.converged("arp settings")
    done.append("settings")

    # both players' chords, stopped
    h.device_arp_keys(0, 0b10010001)
    g.device_arp_keys(1, 0b1001001)
    link.pump(3 * BLOCKS_A_SECOND)
    for dev in (h, g):
        assert dev.device_arp_notes(0) == 3 and dev.device_arp_track(0) == 0
        assert dev.device_arp_notes(1) == 3 and dev.device_arp_track(1) == 1
    same_steps(link, 0, "stopped host")
    same_steps(link, 1, "stopped guest")
    done.append("stopped")

    # playing
    h.device_button(PLAY)
    link.until(lambda: h.playing() and g.playing(), "play")
    link.pump(3 * BLOCKS_A_SECOND)
    same_steps(link, 0, "playing host")
    same_steps(link, 1, "playing guest")
    # chord changes on both
    g.device_arp_keys(1, 0b11)
    h.device_arp_keys(0, 0b1000000001)
    link.pump(2 * BLOCKS_A_SECOND)
    for dev in (h, g):
        assert dev.device_arp_notes(0) == 2 and dev.device_arp_notes(1) == 2
    same_steps(link, 0, "host chord changed", window=12, need=4)
    same_steps(link, 1, "guest chord changed", window=12, need=4)
    done.append("playing, chords changed")

    # a host chord lost on the air: the guest plays the old one until the refresh
    link.drop = lambda src, p: p[0] == RP_NOTE and len(p) == 19 and p[11] in (LIVE_ARP_HI, LIVE_ARP)
    h.device_arp_keys(0, 0b100100100)
    link.pump(BLOCKS_A_SECOND // 2)
    assert h.device_arp_notes(0) == 3 and g.device_arp_notes(0) == 2
    link.drop = None
    link.until(lambda: g.device_arp_notes(0) == 3, "refresh")
    link.pump(2 * BLOCKS_A_SECOND)
    same_steps(link, 0, "after the refresh", window=12, need=4)
    same_steps(link, 1, "guest during the loss", window=12, need=4)
    done.append("a lost chord repaired")

    # keys let go: both arps end on both units
    h.device_arp_keys(0, 0)
    g.device_arp_keys(1, 0)
    link.until(lambda: not any(d.device_arp_notes(o) for d in (h, g) for o in (0, 1)), "chords end")
    link.converged("arps ended")
    done.append("ended")
    return done


def main():
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        lib = compile_pair(folder, True)[0]
        done = run(folder, lib)
        print(f"ok  Arpeggiators in a session (simulated): {', '.join(done)}; each player's steps alike on both units")


if __name__ == "__main__":
    main()

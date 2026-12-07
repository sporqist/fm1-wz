#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Two virtual panels, real track assignments, clock packets and LCD blits."""
import ctypes as C
import os
from pathlib import Path
import subprocess
import tempfile

from session_pair import OK, ROOT, device, take
from session_replica_test import choose
from wz_handover_test import IDLE, IN, OUT


def run(folder, so):
    host, guest = [device(folder, so, f"ov-{i}") for i in range(2)]
    for i, d in enumerate((host, guest)):
        choose(d, bool(i))
        d.device_known_peer()
        d.device_open_session_row()
        d.replica_test_patch(47 if not i else 22)
    stamp = 24000000
    pcm = (C.c_int32 * 64)()

    def until(check, limit=16000):
        nonlocal stamp
        for _ in range(limit):
            if check():
                return
            stamp += 32 * 544
            for d, offset in ((host, 0), (guest, 120000)):
                d.replica_test_time(stamp, offset)
                d.replica_test_render(pcm, 32)
                d.replica_test_wire()
            for src, dst in ((host, guest), (guest, host)):
                p = take(src)
                if p:
                    dst.device_rx(p, len(p))
        raise AssertionError((stamp, host.wh_state(), guest.wh_state()))

    def draw(d, label):
        file = os.fsencode(folder / (label + ".ppm"))
        pixels = d.ov_draw(file)
        assert pixels >= 0 and d.ov_draw(None) == 0, label
        return pixels

    def ready():
        return host.wh_ready() and guest.wh_ready()

    until(guest.replica_test_clock)
    host.device_button(OK)
    guest.device_button(OK)
    until(ready)
    for i, d in enumerate((host, guest)):
        d.device_colour(i)
        d.ov_open()
        assert draw(d, f"split{i}") == 240 * 240
    host.ov_step(-8, 0)
    host.ov_step(1, 0)
    assert host.ov_sel() == 1
    assert 0 < draw(host, "browse") < 240 * 120
    host.ov_step(0, 1)
    assert host.ov_review() == 1 and host.wh_state() == IDLE
    draw(host, "offer")
    host.ov_step(0, -1)
    assert not host.ov_review() and ready()
    host.ov_step(0, 1)
    host.ov_step(0, 1)
    assert host.wh_state() == OUT
    draw(host, "pending")
    before = guest.ov_sel()
    until(lambda: guest.wh_state() == IN)
    assert guest.ov_sel() == before and not guest.ov_review()
    draw(guest, "incoming")
    guest.ov_step(0, 1)
    assert guest.ov_sel() == 1 and guest.ov_review() == 2 and guest.wh_state() == IN
    draw(guest, "accept")
    guest.ov_step(0, 1)
    until(ready)
    assert guest.wh_mask() == host.wh_mask() == 13
    draw(guest, "return")
    host.wh_note(0, 1)
    until(lambda: guest.wh_other() == 0)
    draw(guest, "presence")
    until(lambda: guest.wh_other() < 0)
    draw(guest, "expired")

    # A crossing offer invalidates the earlier dialog. Even an immediate
    # confirmation key may not respond to the newly arrived proposal.
    guest.ov_step(0, 1)
    assert guest.ov_review() == 1
    assert host.wh_start(4)
    until(lambda: guest.wh_state() == IN)
    guest.ov_step(0, 1)
    assert guest.wh_state() == IN and not guest.ov_review()
    guest.ov_step(0, 1)
    guest.ov_step(0, -1)
    until(ready)
    assert guest.wh_mask() == host.wh_mask() == 13

    for d in (host, guest):
        d.wh_leave()
        d.ov_time(1)
        d.ov_open()
    until(lambda: host.ov_play() == guest.ov_play() == 1)
    draw(host, "time")
    host.ov_step(0, 1)
    assert not host.ov_review()
    host.ov_play_press()
    until(lambda: host.ov_play() == guest.ov_play() == 2)
    assert host.playing() and guest.playing()
    draw(host, "playing")
    guest.ov_mono()
    draw(guest, "mono")
    for packet in (b"H\1\2", b"H\1\2\x4c"):
        host.device_rx(packet, len(packet))
        assert host.ov_play() == 0
    draw(host, "legacy")
    print("PASS overview redraws, confirmation, conflict, presence and Time Sync")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work)
        so = folder / "overview.so"
        subprocess.run([os.environ.get("CC", "cc"), "-O2", "-shared", "-fPIC", "-Wl,-Bsymbolic",
                        "-Wno-int-to-pointer-cast", "-DSESSION_WIRE_CLOCK", "-DFELUCCA_BLE=1",
                        "-DFELUCCA_HEADPHONE_AUDIO=1", "-DWZ_HANDOVER=1",
                        "-Ibuild/gen", "-Ifirmware/src", "tests/wz_overview_device.c",
                        "-o", so, "-lm"], check=True, cwd=ROOT)
        run(folder, so)

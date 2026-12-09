#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Two simulated panels. Radio events and the FM-Link wire are injected."""
import ctypes as C
import os
from pathlib import Path
import subprocess
import tempfile

from session_pair import FLASH, HOME, K1, OK, PLAY, ROOT, device, select_shared, take
from session_replica_test import choose


def run(folder, lib, scan):
    pair = host, guest = [device(folder, lib, f"unit-{scan}-{i}") for i in range(2)]
    phones, editor = pair[scan], pair[1 - scan]
    for i, d in enumerate(pair):
        choose(d, bool(i))
        d.device_known_peer()
        d.device_open_session_row()
        d.replica_test_patch(22 if i else 47)
        assert d.concurrent_setup(i == scan)
    select_shared(host)
    block = stage = 0
    monitor = paired = False
    pcm = (C.c_int32 * 64)()

    def view():
        return editor.panel_menu(), editor.device_native_page(), editor.page(), editor.track()

    def intact():
        for i, d in enumerate(pair):
            assert d.concurrent_intact(i + 1, int(paired) if i == scan else 2), (block, i, stage)

    def tick():
        nonlocal block
        block += 1
        before = host.rejoin_end()
        for i, d in enumerate(pair):
            d.replica_test_time(24000000 + block * 32 * 544, i * 120000)
            d.replica_test_render(pcm, 32)
            d.replica_test_wire()
            if block % 23 == 0:
                d.concurrent_frame()
        for src, dst in (pair, pair[::-1]):
            packet = take(src)
            if packet:
                dst.device_rx(packet, len(packet))
        if monitor:
            assert host.playing() and 0 < host.rejoin_end() - before < 512, block
            intact()
            assert view() == original, (block, view(), original)
            if stage:
                assert phones.concurrent_page() == stage, (block, stage, phones.concurrent_page())

    def until(check, label, limit=16000):
        for _ in range(limit):
            if check():
                return
            tick()
        raise AssertionError((label, block, [(d.mode(), d.playing(), d.panel_menu()) for d in pair]))

    def ready():
        return host.replica_test_live() and guest.replica_test_ready() and guest.replica_test_clock()

    def edit(step):
        track = editor.track()
        value = 1 - editor.gate(track, step)
        editor.device_step(step)
        until(lambda: all(d.gate(track, step) == value for d in pair), f"partner edit {step}")

    until(guest.replica_test_clock, "clock")
    for d in pair:
        d.device_button(OK)
    until(ready, "shared project")
    for _ in range(24):
        tick()  # give both foreground loops time to remember the peer
    for d in pair:
        d.device_button(HOME)
        assert d.concurrent_flush()
    intact()
    host.device_button(PLAY)
    until(lambda: host.playing() and guest.playing(), "play")
    editor.device_turn(K1, 3 - editor.track())
    assert editor.track() == 3
    original = view()
    monitor = True
    phones.concurrent_scan()
    stage = 1
    for _ in range(450):
        tick()
    edit(5)
    phones.concurrent_choose()
    stage = 2
    edit(9)
    phones.concurrent_connect()
    paired = True
    stage = 0
    until(lambda: phones.concurrent_page() == 3, "paired")
    phones.concurrent_retry()
    stage = 2
    editor.device_button(HOME)
    original = view()
    assert original[1] == b"HOME", original
    for d in pair:
        d.device_link(0)
    until(lambda: not host.mode() and not guest.mode(), "session lost")
    for _ in range(500):
        tick()
    for d in pair:
        d.device_link(1)
    until(ready, "remembered session while reconnecting audio")
    until(guest.rejoin_warming, "bar scheduled")
    phones.concurrent_resume()
    stage = 0
    until(lambda: phones.concurrent_page() == 3, "headset reconnected")
    stage = 3
    until(lambda: guest.playing() and not guest.replica_test_quiet(), "guest audible")
    assert all(host.device_track_hash(k) == guest.device_track_hash(k) for k in range(8))
    editor.device_button(HOME)
    original = view()
    until(guest.device_full_control, "guest full control")   # a guest shows SYNCING, and cannot edit, until it has it
    edit(12)
    monitor = False
    host.replica_test_stop()
    until(lambda: not host.playing() and not guest.playing(), "stop after checks")
    for i, d in enumerate(pair):
        assert d.concurrent_flush()
        flash = FLASH()
        d.device_flash(flash)
        cold = device(folder, lib, f"boot-{scan}-{i}", saved=flash)
        assert cold.concurrent_intact(i + 1, 1 if i == scan else 2)
        cold.concurrent_routes()
    print(f"PASS {'guest' if scan else 'host'} headset scan and reconnect during peer edits and automatic rejoin")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Tests require assertions")
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work)
        lib = folder / "concurrent.so"
        subprocess.run([os.environ.get("CC", "cc"), "-O1", "-shared", "-fPIC", "-Wl,-Bsymbolic",
                        "-Wno-int-to-pointer-cast", "-DSESSION_WIRE_CLOCK", "-Ibuild/gen",
                        "-Ifirmware/src", "tests/wz_concurrent_device.c", "-o", lib, "-lm"],
                       cwd=ROOT, check=True)
        for side in (0, 1):
            run(folder, lib, side)

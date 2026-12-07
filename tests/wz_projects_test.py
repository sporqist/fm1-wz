#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Real flash layout, project records and panel input. Headphone hits are counted by a stub."""
import ctypes as C
import os
from pathlib import Path
import subprocess
import tempfile

from session_pair import FLASH, ROOT, device
from session_replica_test import project_objects


def run(folder, lib):
    def source(label):
        d = device(folder, lib, label)
        d.device_colour(1)
        d.pj_message.restype = C.c_char_p
        d.pj_fixture()
        assert d.device_recovery_checkpoint()
        return d

    def screen(d, label):
        d.pj_screen(os.fsencode(folder / (label + ".ppm")))

    def action(d, sel=0, act=0):
        d.pj_input(sel, act, 0, 0)
        d.pj_input(0, 0, 1, 0)

    for guest in (False, True):
        d = source("hear-" + str(guest))
        d.local_knob(0, 77)
        if guest:
            d.pj_guest()
        d.pj_open()
        assert d.pj_used(0) == d.pj_used(4) == 0xc5, d.pj_used(0)
        assert d.pj_mute(0) == 4 and not d.pj_bad()
        screen(d, "browser")
        before = FLASH()
        d.device_flash(before)
        original = d.pj_hash()
        for slot in (0, 4):
            count = d.pj_hits()
            action(d, slot)
            assert d.pj_playing() and d.pj_hits() > count, d.pj_message()
            screen(d, "preview")
            for _ in range(17):
                d.pj_tick()
                d.pj_input(0, 0, 0, 125)
            assert not d.pj_playing() and d.pj_hits() > count + 1
        assert d.pj_stops() == 2 and original == d.pj_hash()
        after = FLASH()
        d.device_flash(after)
        assert bytes(before) == bytes(after)
        action(d, -4)
        d.pj_input(0, 0, -1, 0)
        assert d.pj_stops() == 3 and not d.pj_playing()
        d.pj_available(0)
        action(d)
        assert not d.pj_playing() and d.pj_message() == b"BT PREVIEW UNAVAILABLE"
        d.pj_play(1)
        d.pj_cue()
        d.pj_open()
        action(d)
        assert not d.pj_playing() and d.pj_cue_ok() and d.pj_message() == b"STOP TO USE"
        d.pj_play(0)
        if guest:
            action(d, act=1)
            assert not d.pj_confirm() and d.pj_message() == b"USE SESSION EDITOR"

    d = source("orphan")
    d.pj_unslot()
    d.local_knob(0, 89)
    d.pj_open()
    action(d, act=1)
    assert not d.pj_confirm() and d.pj_message() == b"SAVE EDITS FIRST"
    action(d, 1, 1)
    d.pj_input(0, 0, 1, 0)
    assert d.pj_message() == b"SAVED" and d.pj_slot() == 1 and d.knob(0) == 89
    d = source("load-save")
    d.pj_open()
    before = project_objects(d)
    action(d, 1, 1)
    assert not d.pj_confirm() and d.pj_message() == b"EMPTY"
    action(d, act=1)
    screen(d, "confirm")
    assert d.pj_confirm() and project_objects(d) == before
    d.local_knob(0, 63)
    d.pj_input(0, 0, 1, 0)
    assert not d.pj_confirm() and project_objects(d) == before
    action(d)
    d.pj_input(0, 0, 1, 0)
    assert d.pj_message() == b"SAVED", d.pj_message()
    assert project_objects(d)[1] != before[1] and project_objects(d)[0] == before[0]
    action(d, act=-1)
    assert not d.pj_confirm() and d.pj_message() == b"SAVE EDITS FIRST"
    action(d, -1, 1)
    assert d.pj_confirm()
    d.pj_input(0, 0, -1, 0)
    assert not d.pj_confirm() and project_objects(d)[0] == before[0]
    action(d)
    d.pj_input(0, 0, 1, 0)
    assert d.pj_message() == b"SAVED" and project_objects(d)[0] != before[0]
    action(d, 1, -1)
    assert d.pj_confirm() and d.pj_slot() == 0
    d.pj_input(0, 0, 1, 0)
    assert d.pj_message() == b"LOADED" and d.pj_slot() == 1
    d.pj_missing()
    d.pj_open()
    action(d, 2)
    assert d.pj_bad() & 4 and not d.pj_playing()
    screen(d, "missing")
    print("PASS project browser, event masks, solo/guest audition calls, overwrite, dirty guard and confirmed load")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work)
        lib = folder / "projects.so"
        subprocess.run([os.environ.get("CC", "cc"), "-O2", "-shared", "-fPIC", "-Wl,-Bsymbolic",
                        "-Wno-int-to-pointer-cast", "-DSESSION_WIRE_CLOCK", "-DFELUCCA_BLE=1",
                        "-DFELUCCA_HEADPHONE_AUDIO=1", "-DWZ_WIFI_SESSION=1", "-Ibuild/gen",
                        "-Ifirmware/src", "tests/wz_projects_device.c", "-o", lib, "-lm"], cwd=ROOT, check=True)
        run(folder, lib)

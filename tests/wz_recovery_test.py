#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Cold boots and cut points on actual WCR1 stores in emulated 1 MiB flash."""
import ctypes as C
import os
from pathlib import Path
import subprocess
import tempfile

from session_pair import FLASH, HOME, OK, ROOT, device, take
from session_replica_test import choose, project_objects, recovery_checkpoint_storage


def flash(d):
    result = FLASH()
    d.device_flash(result)
    return result


def settle(d):
    for _ in range(3):
        d.resume_tick(710)


def rejoin(folder, lib):
    # Only the radio and flash are faked. Both cores run their actual
    # controllers, sequencer blocks and packet handlers.
    host = device(folder, lib, "pair-host")
    guest = device(folder, lib, "pair-guest")
    host.device_set_layout(1)   # (the handover needs SPLIT; new settings start SHARED, bt_set.c)
    for i, d in enumerate((host, guest)):
        assert d.device_shared_save_fixture(i, 34 + i)
        if i:
            d.local_knob(0, 83)
            assert d.device_recovery_checkpoint()
        choose(d, bool(i))
        d.device_known_peer()
        d.device_open_session_row()
    personal = project_objects(guest)
    previous = guest.device_recovery_stamp()
    stamp = 24000000
    audio = (C.c_int32 * 64)()

    def pump():
        nonlocal stamp
        stamp += 32 * 544
        for d, offset in ((host, 0), (guest, 120000)):
            d.replica_test_time(stamp, offset)
            d.replica_test_render(audio, 32)
            d.replica_test_wire()
        for src, dst in ((host, guest), (guest, host)):
            packet = take(src)
            if packet:
                dst.device_rx(packet, len(packet))

    def until(check, label):
        for _ in range(16000):
            if check():
                return
            pump()
        raise AssertionError((label, host.mode(), guest.mode(), host.wh_mask(), guest.wh_mask()))

    until(guest.replica_test_clock, "clock")
    host.device_button(OK)
    guest.device_button(OK)
    until(lambda: host.wh_ready() and guest.wh_ready(), "join")
    host.device_button(HOME)
    guest.device_button(HOME)
    assert guest.wh_start(0)
    until(lambda: host.wh_state() == 2, "request")
    assert host.wh_answer(1)
    until(lambda: host.wh_ready() and guest.wh_ready() and guest.wh_mask() == 14, "takeover")
    guest.wh_local(0)
    guest.device_panel()
    for _ in range(430):
        pump()
    gate = host.gate(0, 7)
    guest.device_step(7)
    until(lambda: host.gate(0, 7) != gate, "guest's edit")
    # Simulate an idle interval beyond the automatic write throttle.
    for _ in range(3):
        host.resume_tick(30000)
    assert host.device_recovery_stamp()
    for d in (host, guest):
        d.resume_remember()
    host = device(folder, lib, "pair-host-boot", saved=flash(host))
    guest = device(folder, lib, "pair-guest-boot", True, flash(guest))
    assert host.resume_pending() and host.resume_choice(1) and host.gate(0, 7) != gate
    assert not guest.resume_pending() and guest.knob(0) == 35
    for d in (host, guest):
        d.panel_restore()
        d.device_known_peer()
    until(lambda: host.wh_ready() and guest.wh_ready(), "automatic cold rejoin")
    assert host.wh_mask() == guest.wh_mask() == 15
    assert guest.gate(0, 7) == host.gate(0, 7) != gate
    assert all(host.device_track_hash(k) == guest.device_track_hash(k) for k in range(8))
    assert project_objects(guest) == personal and guest.device_recovery_stamp() == previous
    assert not host.playing() and not guest.playing()
    print("PASS guest takeover, accepted edit, stopped recovery and cold rejoin with personal copy intact")


def run(folder, lib):
    def cold(label, saved=None):
        return device(folder, lib, "resume-" + label, saved=saved)

    fresh = cold("fresh")
    settle(fresh)
    assert not fresh.device_recovery_stamp()
    assert not fresh.resume_unsafe() and not fresh.resume_glow()
    fresh.replica_test_patch(51)
    fresh.resume_select(7)
    fresh.resume_play(1)
    for _ in range(5):
        fresh.resume_tick(60000)
    assert not fresh.device_recovery_stamp()
    assert fresh.resume_unsafe() and not fresh.resume_glow()   # a power cut now loses the edit: the top bar's marker
    fresh.resume_play(0)
    settle(fresh)
    assert fresh.device_recovery_stamp()
    assert not fresh.resume_unsafe() and fresh.resume_glow()   # committed: the marker is gone, SAVE glows once
    fresh.resume_glow_clear()
    for _ in range(5):
        fresh.resume_tick(60000)
    assert not fresh.resume_unsafe() and not fresh.resume_glow()   # idle: no second glow
    blank = cold("unnamed", flash(fresh))
    assert blank.resume_pending() and blank.resume_slot() == 4 and blank.resume_track() == 7
    assert blank.resume_choice(1) and not blank.playing() and blank.slot() < 0 and blank.knob(0) == 51

    d = cold("fixture")
    for slot in (1, 2, 3, 0):
        assert d.device_shared_save_fixture(slot, 34 + slot)
    original = project_objects(d)
    assert all(all(row) for row in original)
    named = flash(d)
    d = cold("solo", named)
    assert not d.resume_pending()
    settle(d)
    assert not d.device_recovery_stamp()
    assert d.device_cue_saved_variation(3)
    d.local_knob(0, 55)
    d.resume_select(5)
    settle(d)
    first = d.device_recovery_stamp()
    assert first and project_objects(d) == original
    old = flash(d)
    for recover in (0, 1):
        boot = cold(f"choice-{recover}", old)
        assert boot.resume_pending() and boot.resume_slot() == 0 and boot.resume_track() == 5
        assert boot.resume_var() == 3 and not boot.playing()
        before = boot.flash_ops()
        assert boot.resume_panel_choice(recover) and not boot.resume_pending()
        assert boot.knob(0) == (55 if recover else 34)
        assert boot.resume_current() == (3 if recover else 0)
        assert boot.gate(0, 5 if recover else 2) and not boot.gate(0, 2 if recover else 5)
        assert boot.lock_value(0, 2) == 43 and not boot.playing()
        assert bool(boot.resume_dirty()) == bool(recover)
        settle(boot)
        assert boot.flash_ops() == before and bytes(flash(boot)) == bytes(old)
    busy = cold("busy", old)
    busy.resume_play(1)
    assert not busy.resume_choice(1)
    busy.resume_play(0)
    busy.local_knob(0, 91)
    assert not busy.resume_choice(1) and busy.knob(0) == 91
    assert busy.resume_choice(0)
    guest = cold("guest", old)
    guest.resume_guest(1)
    assert not guest.resume_choice(1)
    guest.resume_choice(0)
    guest.local_knob(0, 91)
    settle(guest)
    assert guest.device_recovery_stamp() == first
    manual = cold("manual", old)
    manual.resume_guest(1)
    manual.resume_solo_boot()
    solo = cold("manual-reboot", flash(manual))
    assert solo.resume_pending() and solo.resume_choice(1) and solo.knob(0) == 55
    solo.local_knob(0, 82)
    settle(solo)
    assert solo.device_recovery_stamp() != first and project_objects(solo) == original

    d.local_knob(0, 66)
    settle(d)
    assert first == d.device_recovery_stamp()
    d.resume_tick(30000)
    before = d.flash_ops()
    settle(d)
    new = d.device_recovery_stamp()
    ops = d.flash_ops() - before
    assert new and first != new and ops >= 3
    newer = flash(d)
    for i in range(3):
        bad = cold(f"bad-{i}", newer)
        bad.resume_corrupt(i)
        retry = cold(f"fallback-{i}", flash(bad))
        assert retry.device_recovery_stamp() == first and retry.resume_choice(1) and retry.knob(0) == 55

    for cut in range(ops + 1):
        torn = cold(f"cut-{cut}", old)
        assert torn.resume_choice(1)
        torn.local_knob(0, 66)
        torn.cut_flash_after(cut)
        settle(torn)
        reboot = cold(f"reboot-{cut}", flash(torn))
        assert project_objects(reboot) == original and reboot.device_recovery_stamp() in (first, new)
        assert reboot.resume_choice(1) and reboot.knob(0) == (66 if reboot.device_recovery_stamp() == new else 55)
        assert reboot.resume_current() == 3 and not reboot.playing()

    wear = cold("wear", newer)
    assert wear.resume_choice(1)
    wear.resume_guest(0)
    rotation = [[] for _ in range(3)]
    erases = wear.resume_erase_count()
    for j in range(16):
        wear.local_knob(0, 70 + j)
        wear.resume_tick(30000)
        settle(wear)
        for i in range(3):
            rotation[i].append(wear.resume_sector(i))
    assert wear.resume_erase_count() - erases == 48
    assert project_objects(wear) == original
    for seq in rotation:
        assert len(set(seq)) == 4 and all(seq.count(x) == 4 for x in set(seq)), seq
    print(f"PASS both choices, solo/host, active variation, full A-D, all {ops+1} write boundaries, "
          "3 corruptions, 16 checkpoints / 4 per free sector")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work)
        lib = folder / "resume.so"
        subprocess.run([os.environ.get("CC", "cc"), "-O2", "-shared", "-fPIC", "-Wl,-Bsymbolic",
                        "-Wno-int-to-pointer-cast", "-DSESSION_WIRE_CLOCK", "-DFELUCCA_BLE=1",
                        "-DFELUCCA_HEADPHONE_AUDIO=1", "-DWZ_WIFI_SESSION=1", "-Ibuild/gen",
                        "-Ifirmware/src", "tests/wz_recovery_device.c", "-o", lib, "-lm"], cwd=ROOT, check=True)
        run(folder, lib)
        rejoin(folder, lib)
        recovery_checkpoint_storage(folder, lib)

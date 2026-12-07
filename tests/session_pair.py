# SPDX-License-Identifier: GPL-3.0-only
"""Exercise two independent FM-1 firmware images at their panel and BLE boundaries."""
import argparse
import ctypes
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from PIL import Image


ROOT = Path(__file__).resolve().parents[1]
PACKET = ctypes.c_ubyte * 200
FLASH = ctypes.c_ubyte * 0x100000
SELECT, ALGO, PRESETS, K1, K2, K3 = range(6)
FX, SCL, ENV, LFO, EDIT, GLO, HOME, SAVE, ARP, SEQ, PLAY, REC, BACK, OK = range(14)
GRID, SOUND, MIX, EFFECT, MOD, PATTERN, STEP, LOCK, PRESET, VAR, PROJECT, MASTER, SONG, MOTION, GRIDS, TRANSPORT = range(16)


def device(folder, library, name, follower=False, saved=None):
    path = folder / (name + ".so")
    shutil.copyfile(library, path)
    dev = ctypes.CDLL(str(path))
    for fn in (dev.detail, dev.guest_label, dev.guest_value, dev.device_menu_row, dev.device_native_page):
        fn.restype = ctypes.c_char_p
    dev.device_init(follower, saved)
    return dev


def take(dev):
    data = PACKET()
    return bytes(data[:dev.device_take(data)])


def select_shared(host):
    # Conflict tests intentionally put both editors on the same eight tracks.
    host.device_open_session_row()
    for _ in range(12):
        if host.device_menu_row() == b"LAYOUT":
            host.device_turn(K1, -1)
            host.device_open_session_row()
            return
        host.device_turn(SELECT, 1)
    raise AssertionError("Missing session layout row")


def run(folder, library, follower_library=None, neon=False, transfer=None):
    leader = device(folder, library, "leader")
    guest = device(folder, follower_library or library, "guest", follower=True)
    if follower_library:
        select_shared(leader)
    for dev in (leader, guest):
        dev.device_colour(neon)

    prefix = "neon-" if neon else ""
    def screen(name):
        assert guest.session_draw_pixels() >= 0, f"incremental paint differed from full repaint on {name}"
        guest.device_screen(os.fsencode(ROOT / "build" / (prefix + name + ".ppm")))

    def rgb565(r, g, b):
        return (r >> 3) << 11 | (g >> 2) << 5 | b >> 3

    def check_initials(dev, x, y, ink):
        with Image.open(ROOT / "assets" / "palapa-wz.png") as initials:
            for row in range(initials.height):
                for col in range(initials.width):
                    assert (dev.pixel(x + col, y + row) == ink) == (initials.getpixel((col, row)) == 0)

    def seal_pixels():
        ink = rgb565(76, 36, 100) if neon else rgb565(44, 71, 79)
        return sum(guest.pixel(x, y) == ink for y in range(47, 143) for x in range(135, 231))

    coral, mint = rgb565(255, 142, 112), rgb565(105, 224, 192)
    amber, error = rgb565(255, 205, 100), rgb565(255, 148, 144)
    edge = rgb565(110, 135, 150)
    secondary = rgb565(176, 196, 209)
    if neon:
        coral, mint = rgb565(255, 56, 156), rgb565(106, 255, 110)
        amber, error = rgb565(255, 209, 40), rgb565(255, 94, 92)
        edge, secondary = rgb565(136, 100, 191), rgb565(48, 244, 240)

    def pump(frames=8):
        for _ in range(frames):
            for sender, receiver in ((guest, leader), (leader, guest)):
                sender.device_tick(30)
                data = take(sender)
                if data:
                    if transfer:
                        data = transfer(sender is leader, data)
                    receiver.device_rx(data, len(data))

    def go(section, field=0, target=0):
        guest.device_turn(K3, section - guest.section())
        guest.device_turn(SELECT, field - guest.field())
        if target:
            guest.device_turn(K2, target)
        pump()
        assert guest.section() == section and guest.ready(), (section, guest.guest_label())

    def confirm():
        guest.device_button(OK)
        assert guest.armed(), (guest.guest_label(), guest.guest_value(), guest.permissions(), guest.status())
        guest.device_button(OK)
        pump()
        assert guest.status() == 0, (guest.guest_label(), guest.status(), leader.detail())

    leader.device_screen(os.fsencode(ROOT / "build" / (prefix + "session-bluetooth.ppm")))
    check_initials(leader, 202, 25, secondary)
    leader.device_button(OK)
    guest.device_button(OK)
    if follower_library:
        leader.device_button(HOME)
    else:
        leader.device_button(BACK)
        leader.device_button(BACK)
    leader.device_button(SEQ)
    pump()
    assert (leader.mode(), guest.mode(), leader.panel_menu(), guest.panel_menu()) == (1, 2, 0, 4)
    leader_cursor = leader.track(), leader.page()
    screen("session-grid-track1")
    assert guest.pixel(230, 10) == coral
    check_initials(guest, 5, 9, coral)
    assert seal_pixels() == 0

    guest.device_button(EDIT)
    guest.device_turn(ALGO, 3)
    guest.device_turn(SELECT, 2)
    pump()
    assert guest.guest_track() == 3 and guest.ready()
    guest_original = guest.knob(3)
    leader.local_knob(3, 32)
    pump()
    guest.device_turn(K1, 3)
    old_kick = leader.gate(leader.track(), 3)
    leader.device_step(3)
    assert leader.gate(leader.track(), 3) != old_kick
    guest.device_tick(30)
    write = take(guest)
    assert write[13] == 2 and write[1:5] == bytes((3, SOUND, 2, 0))
    leader.device_rx(write, len(write))
    lost_ack = take(leader)
    assert lost_ack and leader.knob(3) == 35
    pump(12)
    # On Wi-Fi the checked track has arrived during these retry frames.
    # The Classic link is still transferring the earlier parts.
    wide = hasattr(leader, "core_wifi_code") and hasattr(guest, "core_wifi_code")
    assert leader.knob(3) == 35 and guest.knob(3) == (35 if wide else guest_original)
    assert (leader.track(), leader.page()) == leader_cursor
    print("ok  Independent sound menu on track 4; lost acknowledgement applies one turn")

    guest.device_turn(K1, 4)
    leader.local_knob(3, 21)
    pump()
    assert leader.knob(3) == 21 and guest.status() == 1
    screen("session-conflict")
    assert guest.pixel(0, 150) == error
    guest.device_rx(lost_ack, len(lost_ack))
    assert guest.status() == 1
    guest.device_turn(K1, 2)
    leader.local_knob(0, 43)
    pump()
    assert leader.knob(0) == 43 and leader.knob(3) == 23
    screen("session-screen")
    assert seal_pixels() > 2500
    assert guest.pixel(230, 10) == mint
    guest.device_turn(K1, 1)
    guest.device_turn(K1, 2)
    pump(1)  # Write is acknowledged; the refreshed label is still in flight.
    guest.device_turn(K1, 3)
    pump()
    assert leader.knob(3) == 29
    pixels = guest.session_draw_pixels()
    assert 0 < pixels < 240 * 240, f"shared parameter change transferred {pixels} pixels"
    print(f"ok  Shared parameter change transfers {pixels} pixels, matching a full repaint")
    leader.local_knob(3, 23)
    print("ok  Same-field conflict, late reply and simultaneous edits on different tracks")

    guest.device_button(FX)
    pump()
    before = leader.distortion(3)
    guest.device_turn(K1, 1 if before < 127 else -1)
    pump()
    assert leader.distortion(3) != before
    leader.local_modal(1)
    pump()
    assert guest.permissions() == 0
    guest.device_turn(K1, 5)
    leader.local_modal(0)
    pump()
    print("ok  Effects edit and leader confirmation protects the project")

    guest.device_button(SEQ)
    pump()
    previous_gate = leader.gate(3, 2)
    other_gate = leader.gate(3, 5)
    guest.device_step(2)
    screen("session-sending")
    assert guest.pixel(70, 82) == amber and guest.pixel(155, 82) != amber
    guest.device_step(5)
    screen("session-queued")
    assert guest.pixel(70, 82) == amber and guest.pixel(155, 82) == amber
    pump()
    assert leader.gate(3, 2) != previous_gate and leader.gate(3, 5) != other_gate
    screen("session-grid")
    assert guest.pixel(70, 82) != amber and guest.pixel(155, 82) != amber
    for step in range(16):
        col = step % 8
        x, y = 8 + col * 28 + (3 if col >= 4 else 0), 55 + step // 8 * 32
        assert guest.pixel(x, y) == (mint if leader.gate(3, step) else edge)
    go(STEP, 1, 2)
    previous_accent = leader.accent(3, 2)
    guest.device_turn(K1, -1 if previous_accent else 1)
    pump()
    assert leader.accent(3, 2) != previous_accent
    go(LOCK, guest.lock_field(), 2)
    assert leader.lock_value(3, 2) == -999
    guest.device_turn(K1, 1)
    pump()
    assert leader.lock_value(3, 2) == 24
    confirm()
    assert leader.lock_value(3, 2) == -999
    print("ok  Grid, step details, parameter-lock edit and confirmed clear")

    go(PRESET, 0, 1)
    confirm()
    assert leader.preset(3) == 1
    # Store in the first user slot and load it back.
    guest.device_turn(K2, guest.first_user() - 1)
    guest.device_turn(SELECT, 1)
    pump()
    leader.fail_flash()
    guest.device_button(OK)
    guest.device_button(OK)
    pump()
    assert guest.status() == 3 and guest.guest_value() == b"EMPTY"
    leader.allow_flash()
    confirm()
    guest.device_turn(SELECT, -1)
    pump()
    confirm()
    assert leader.preset(3) == guest.first_user()
    print("ok  Factory recall and user preset storage and recall")

    go(SONG, 3, leader.rows())
    old_rows = leader.rows()
    confirm()
    assert leader.rows() == old_rows + 1
    guest.device_turn(SELECT, -2)
    pump()
    guest.device_turn(K1, 2)
    pump()
    assert leader.repeats(old_rows) == 3
    for s in (MIX, MOD, PATTERN, MOTION, GRIDS, MASTER, TRANSPORT):
        go(s)
        assert guest.guest_label() and guest.guest_value()
    for s, f, observe in ((MOD, 4, lambda: leader.lfo_depth(3)),
                          (PATTERN, 0, lambda: leader.pattern_length(3)),
                          (GRIDS, 1, leader.grids_x), (MASTER, 0, leader.tempo)):
        go(s, f)
        old = observe()
        guest.device_turn(K1, 1)
        pump()
        assert observe() == old + 1
    go(TRANSPORT)
    confirm()
    leader.audio_block()
    assert leader.playing()
    go(PROJECT)
    assert not guest.permissions()
    go(TRANSPORT, 1)
    confirm()
    leader.audio_block()
    assert not leader.playing()
    print("ok  Song edits, LFO, track length, Grids, tempo, start/stop and save blocked during playback")

    guest.device_button(SAVE)
    pump()
    n = leader.flash_ops()
    previous_slot = leader.slot()
    guest.device_button(OK)
    guest.device_button(BACK)
    pump()
    assert not guest.armed() and leader.flash_ops() == n
    guest.device_button(OK)
    assert guest.armed()
    screen("session-confirm")
    assert guest.pixel(0, 150) == amber
    leader.local_knob(3, 57)
    guest.device_button(OK)
    pump()
    assert guest.status() == 1 and leader.flash_ops() == n
    confirm()
    assert leader.slot() == (previous_slot if follower_library else 0) and leader.flash_ops() > n
    saved = FLASH()
    if follower_library:
        key_record = (ctypes.c_ubyte * 32)(*range(32))
        assert leader.device_bond(10, key_record, 1) == 32
        if hasattr(guest, "device_bond"):
            guest_key = (ctypes.c_ubyte * 32)(*reversed(range(32)))
            assert guest.device_bond(10, guest_key, 1) == 32
            guest_saved = FLASH()
            guest.device_flash(guest_saved)
            guest_boot = device(folder, follower_library, "guest-reboot", follower=True, saved=guest_saved)
            restored = (ctypes.c_ubyte * 32)()
            assert guest_boot.device_bond(10, restored, 0) == 32 and bytes(restored) == bytes(guest_key)
            print("ok  The follower restores its own headset bond independently of the leader")
    leader.device_flash(saved)
    reboot = device(folder, library, "reboot", saved=saved)
    if follower_library:
        restored = (ctypes.c_ubyte * 32)()
        assert reboot.device_bond(10, restored, 0) == 32 and bytes(restored) == bytes(key_record)
        assert reboot.device_bond(21, restored, 1) == 0
        assert reboot.slot() == previous_slot and reboot.device_load_saved_slot(0)
        print("ok  Headphone bond survives a power cycle beside the leader's saved project")
    assert reboot.slot() == 0 and reboot.knob(0) == 43 and reboot.knob(3) == 57
    assert reboot.rows() == old_rows + 1 and reboot.repeats(old_rows) == 3
    assert reboot.gate(3, 2) == leader.gate(3, 2)
    leader.local_knob(3, 26)
    go(PROJECT, 1)
    confirm()
    assert leader.knob(3) == 57 and (leader.track(), leader.page()) == leader_cursor
    go(VAR, target=1)
    confirm()
    assert leader.variation() == 1 and guest.guest_value() == b"CURRENT"
    go(TRANSPORT)
    confirm()
    leader.audio_block()
    go(VAR, target=2)
    confirm()
    assert leader.variation() == 1 and guest.guest_value() == b"QUEUED"
    pump(100)  # Keep both audio engines and the session link running across the pattern boundary.
    assert leader.variation() == 2 and guest.guest_value() == b"CURRENT"
    go(TRANSPORT, 1)
    confirm()
    leader.audio_block()
    print("ok  Save/cancel, concurrent save conflict, cold boot, reload and variation recall")

    go(SOUND, 2)
    guest.device_turn(K1, 3)
    guest.device_tick(30)
    delayed = take(guest)
    assert delayed
    for dev in (leader, guest):
        dev.device_link(0)
        dev.device_tick(30)
        dev.device_link(1)
    assert not leader.mode() and not guest.mode()
    screen("session-offline")
    assert guest.pixel(0, 150) == error
    # Re-open the real Bluetooth page on the leader for explicit sharing.
    leader.device_open_session_row()
    leader.device_button(OK)
    guest.device_button(OK)
    pump()
    current = leader.knob(3)
    leader.device_rx(delayed, len(delayed))
    pump()
    assert leader.knob(3) == current and guest.section() == SOUND and guest.ready()
    guest.device_turn(K1, 1)
    pump()
    assert leader.knob(3) == current + 1
    print("ok  Link loss, rejoin at the previous cursor, stale write rejected, new write accepted")

    go(PATTERN)
    guest.device_turn(K1, 18 - leader.pattern_length(3))
    pump()
    guest.device_button(SEQ)
    pump()
    guest.device_turn(K2, 1)
    screen("session-grid-loading")
    assert guest.pixel(8, 55) not in (mint, edge)
    pump()
    screen("session-grid-short")
    assert guest.pixel(8, 55) in (mint, edge) and guest.pixel(36, 55) in (mint, edge)
    assert guest.pixel(73, 67) == edge and guest.pixel(64, 55) not in (mint, edge)
    leader.local_modal(1)
    pump()
    screen("session-grid-readonly")
    assert guest.pixel(8, 55) not in (mint, edge) and guest.pixel(73, 67) != edge
    print("ok  Colour grid clears stale pads while loading, beyond step 18 and on a read-only bank")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--headphone-leader", action="store_true")
    parser.add_argument("--headphone-pair", action="store_true")
    parser.add_argument("--neon", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        library = folder / "firmware.so"
        cc = [os.environ.get("CC", "cc"), "-O2", "-shared", "-fPIC", "-Wno-int-to-pointer-cast",
              "-DFELUCCA_BLE=1", "-Ibuild/gen", "-Ifirmware/src", "tests/session_device.c", "-lm"]
        subprocess.run([*cc, "-o", library], check=True, cwd=ROOT)
        if args.headphone_pair or args.headphone_leader:
            phones = folder / "headphones.so"
            subprocess.run([*cc, "-DFELUCCA_HEADPHONE_AUDIO=1", "-o", phones], check=True, cwd=ROOT)
            if args.headphone_pair:
                library = phones
            run(folder, phones, library, neon=args.neon)
            if args.headphone_pair:
                reverse = folder / "reverse"
                reverse.mkdir()
                run(reverse, library, phones, neon=args.neon)
        else:
            run(folder, library, neon=args.neon)

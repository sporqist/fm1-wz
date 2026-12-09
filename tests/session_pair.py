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
FX, SEL, ENV, LFO, EDIT, GLO, HOME, SAVE, ARP, SEQ, PLAY, REC, BACK, OK = range(14)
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


def run(folder, library, follower_library=None, transfer=None):
    leader = device(folder, library, "leader")
    guest = device(folder, follower_library or library, "guest", follower=True)
    if follower_library:
        select_shared(leader)
    for dev in (leader, guest):
        dev.device_colour()

    def screen(name):
        assert guest.session_draw_pixels() >= 0, f"incremental paint differed from full repaint on {name}"
        guest.device_screen(os.fsencode(ROOT / "build" / (name + ".ppm")))

    def rgb565(r, g, b):
        return (r >> 3) << 11 | (g >> 2) << 5 | b >> 3

    def check_initials(dev, x, y, ink):
        with Image.open(ROOT / "assets" / "palapa-wz.png") as initials:
            for row in range(initials.height):
                for col in range(initials.width):
                    assert (dev.pixel(x + col, y + row) == ink) == (initials.getpixel((col, row)) == 0)

    def seal_pixels():
        ink = rgb565(76, 36, 100)
        return sum(guest.pixel(x, y) == ink for y in range(47, 143) for x in range(135, 231))

    amber, error = rgb565(255, 209, 40), rgb565(255, 94, 92)
    secondary = rgb565(48, 244, 240)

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

    leader.device_screen(os.fsencode(ROOT / "build" / ("session-bluetooth.ppm")))
    if not hasattr(leader, "device_session_choose"):
        check_initials(leader, 202, 25, secondary)   # (the radio page's header; the Wi-Fi edition's SESSION menu has none)
    if hasattr(guest, "device_session_choose"):
        guest.device_open_session_row()   # (the Wi-Fi edition: its SESSION menu's SHARING row is the old SESSION row)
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
    pump()
    ink = guest.device_ink()
    screen("session-project")
    assert guest.section() == PROJECT and guest.ready(), (guest.section(), guest.ready(), guest.guest_label(), guest.status())
    assert guest.pixel(230, 10) == ink
    check_initials(guest, 5, 9, ink)
    assert seal_pixels() > 2500
    # The guest's own pages are not the old editor: its other buttons do not open a section.
    for button in (EDIT, FX, LFO, SEQ, GLO, ARP):
        guest.device_button(button)
        assert guest.section() == PROJECT and guest.panel_menu() == 4
    guest.device_turn(K3, 5)
    pump()
    assert guest.section() == PROJECT          # (SAVE and PROJECTS are the last page)
    guest.device_turn(K3, -5)
    pump()
    assert guest.section() == VAR and guest.ready()
    assert (leader.track(), leader.page()) == leader_cursor
    print("ok  The panel offers only PROJECTS and VARIATIONS")

    leader.device_button(PLAY)
    leader.audio_block()
    assert leader.playing()
    go(PROJECT)
    assert not guest.permissions()                # (no save while the leader plays)
    leader.device_button(PLAY)
    leader.audio_block()
    assert not leader.playing()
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
    assert reboot.slot() == 0 and reboot.knob(3) == 57
    leader.local_knob(3, 26)
    go(PROJECT, 1)
    confirm()
    assert leader.knob(3) == 57 and (leader.track(), leader.page()) == leader_cursor
    go(VAR, target=1)
    confirm()
    assert leader.variation() == 1 and guest.guest_value() == b"CURRENT"
    leader.device_button(PLAY)
    leader.audio_block()
    assert leader.playing()
    go(VAR, target=1)                   # (the target moves on from the one just recalled)
    confirm()
    assert leader.variation() == 1 and guest.guest_value() == b"QUEUED"
    pump(100)  # Keep both audio engines and the session link running across the pattern boundary.
    assert leader.variation() == 2 and guest.guest_value() == b"CURRENT"
    leader.device_button(PLAY)
    leader.audio_block()
    assert not leader.playing()
    print("ok  Save/cancel, concurrent save conflict, cold boot, reload and variation recall")

    go(VAR, target=2)
    guest.device_button(OK)
    guest.device_button(OK)
    guest.device_tick(30)
    delayed = take(guest)
    assert delayed and delayed[13] == 3 and delayed[2:5] == bytes((VAR, 0, 4)), delayed.hex()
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
    assert leader.variation() == 2
    leader.device_rx(delayed, len(delayed))
    pump()
    assert leader.variation() == 2 and guest.section() == VAR and guest.ready()
    confirm()
    assert leader.variation() == 4
    print("ok  Link loss, rejoin at the previous cursor, stale write rejected, new write accepted")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--headphone-leader", action="store_true")
    parser.add_argument("--headphone-pair", action="store_true")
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
            run(folder, phones, library)
            if args.headphone_pair:
                reverse = folder / "reverse"
                reverse.mkdir()
                run(reverse, library, phones)
        else:
            run(folder, library)

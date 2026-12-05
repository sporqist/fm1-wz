# SPDX-License-Identifier: GPL-3.0-only
"""Two complete firmware cores joined only at the 20-byte FM-Link boundary."""
import argparse
import base64
from collections import deque
import ctypes as C
import json
import os
import zlib
from pathlib import Path
import subprocess
import tempfile
from PIL import Image

from session_pair import (ALGO, BACK, EDIT, EFFECT, FLASH, FX, HOME, K1, OK, PLAY,
                          ROOT, SELECT, SEQ, SOUND, device, take)

def compile_pair(folder):
    lib = folder / "local.so"
    subprocess.run(["python3", "tools/pack_factory_samples.py", "build/gen/felucca_samples.h",
                    folder / "felucca_samples.h"], check=True, cwd=ROOT)
    subprocess.run(["cc", "-O2", "-shared", "-fPIC", "-Wl,-Bsymbolic", "-Wno-int-to-pointer-cast",
                    "-DSESSION_WIRE_CLOCK", "-DFELUCCA_BLE=1", "-DFELUCCA_HEADPHONE_AUDIO=1",
                    "-I" + str(folder), "-Ibuild/gen", "-Ifirmware/src", "tests/session_device.c", "-o", lib,
                    "-lm"], check=True, cwd=ROOT)
    return [lib, lib]


def choose(dev, join):
    dev.device_open_session_row()
    for _ in range(3):
        dev.device_turn(SELECT, -1)
    dev.device_turn(K1, 1 if join else -1)
    assert bool(dev.device_joins()) == join
    assert dev.device_radio_role() == int(not join)
    for _ in range(3):
        dev.device_turn(SELECT, 1)

def command(dev, text):
    dev.device_session.restype = C.c_char_p
    return dev.device_session(text.encode()).decode().strip()

def leave_session(dev):
    dev.device_open_session_row()
    dev.device_turn(K1, -1)


def select_row(dev, label, rows):
    for _ in range(rows):
        if dev.device_menu_row() == label:
            return
        dev.device_turn(SELECT, 1)
    raise AssertionError((label, dev.device_menu_row(), dev.panel_menu()))


def native_knob_conflict(folder, libs):
    host, guest = (device(folder, lib, f"knob-race-{i}", follower=bool(i)) for i, lib in enumerate(libs))
    for dev in (host, guest):
        dev.device_button(OK)
        dev.device_button(HOME)
    start = host.mixer_level(0)

    def transfer(change_after_grant):
        guest.device_turn(K1 + 1, -3)
        wrote = False
        for _ in range(250):
            for src, dst in ((guest, host), (host, guest)):
                src.device_tick(4)
                p = take(src)
                if not p:
                    continue
                write = src == guest and p[0] == ord("j") and p[4] == 1 and p[13] == 2
                dst.device_rx(p, len(p))
                if write:
                    wrote = True
                    # Re-delivery of this turn must produce the prior result.
                    dst.device_rx(p, len(p))
                if src == host and p[0] == ord("k") and p[9] & 128:
                    if wrote:
                        return (p[9] >> 4) & 7
                    if change_after_grant:
                        host.device_turn(K1 + 1, -5)
        raise AssertionError("Native knob write was not acknowledged")

    assert transfer(True) == 1  # WS_CHANGED
    assert host.mixer_level(0) == start - 5
    assert transfer(False) == 0
    assert host.mixer_level(0) == start - 8
    print("A stale guest TRACKS turn preserved the host's newer level; a retried fresh turn applied once.", flush=True)


def home_navigation(folder, libraries):
    host, guest = (device(folder, lib, f"navigation-{k}") for k, lib in enumerate(libraries))
    choose(host, False)
    choose(guest, True)
    host.replica_test_patch(47)
    guest.replica_test_patch(22)
    personal = [guest.device_track_hash(k) for k in range(8)]
    stamp = 24000000
    audio = [(C.c_int32 * 64)(), (C.c_int32 * 64)()]
    monitor = False
    sounding = False

    def pump(blocks=1):
        nonlocal stamp, sounding
        for _ in range(blocks):
            stamp += 32 * 544
            for dev, pcm, offset in zip((host, guest), audio, (0, 120000)):
                dev.replica_test_time(stamp, offset)
                dev.replica_test_render(pcm, 32)
                dev.replica_test_wire()
            for src, dst in ((host, guest), (guest, host)):
                packet = take(src)
                if packet:
                    dst.device_rx(packet, len(packet))
            if monitor:
                assert host.mode() == 1 and guest.mode() == 2
                assert guest.replica_test_ready() and host.replica_test_live()
                assert host.playing() and guest.playing()
                assert bytes(audio[0]) == bytes(audio[1]), ("navigation audio", stamp)
                sounding |= any(audio[0])

    def until(check):
        for _ in range(60000):
            pump()
            if check():
                return
        raise AssertionError(("navigation timeout", host.mode(), guest.mode(), host.panel_menu(), guest.panel_menu()))

    def hold_home(dev):
        dev.device_button_state(HOME, 1)
        pump(1000)
        dev.device_panel()
        dev.device_button_state(HOME, 0)
        assert dev.panel_menu() == 1

    def menu_pixels(dev):
        pixels = (C.c_uint16 * (240 * 240))()
        dev.device_framebuffer(pixels)
        return pixels[28 * 240:214 * 240]

    def session_row(dev):
        assert dev.panel_menu() == 1
        select_row(dev, b"BLUETOOTH", 11)
        dev.device_button(OK)
        assert dev.panel_menu() == 3
        select_row(dev, b"SESSION", 8)

    settings = []
    rows = (b"COLOR", b"SPEAKER EQ", b"USB LEVEL", b"PERFORM", b"ZOOM", b"ACCEL",
            b"BACKLIGHT", b"HARDWARE CALIBRATION", b"BLUETOOTH", b"ABOUT", b"BACK")
    for dev in (host, guest):
        dev.device_button(BACK)
        assert dev.panel_menu() == 1
        settings.append(menu_pixels(dev))
        for row in rows:
            assert dev.device_menu_row() == row
            dev.device_turn(SELECT, 1)
        assert dev.device_menu_row() == rows[0]
        session_row(dev)
    until(guest.replica_test_clock)
    host.device_button(OK)
    guest.device_button(OK)
    assert host.panel_menu() == guest.panel_menu() == 4
    until(lambda: host.replica_test_live() and guest.replica_test_ready())

    host.device_button(FX)
    guest.device_button(EDIT)
    assert host.section() == EFFECT and guest.section() == SOUND
    guest.device_turn(ALGO, 2)
    guest.device_turn(SELECT, 2)
    host_cursor = host.section(), host.field(), host.guest_track()
    guest_cursor = guest.section(), guest.field(), guest.guest_track()
    assert host_cursor != guest_cursor
    until(lambda: host.ready() and guest.ready())
    distortion, tone = host.distortion(0), host.knob(2)
    host.device_turn(K1, 1)
    guest.device_turn(K1, 1)
    # Navigate before the first write can reach the host. Both turns must count
    # and the in-flight SOUND edit must still address track 3.
    guest.device_turn(ALGO, 1)
    guest.device_turn(SELECT, 2)
    until(lambda: guest.ready() and guest.guest_track() == 3 and guest.field() == 4)
    guest_cursor = guest.section(), guest.field(), guest.guest_track()
    until(lambda: host.distortion(0) == guest.distortion(0) == distortion + 1 and
          host.knob(2) == guest.knob(2) == tone + 1)
    host.device_button(HOME)
    assert host.panel_menu() == 0 and host.device_native_page() == b"TRACKS"
    assert guest.panel_menu() == 4
    host.device_button(PLAY)
    until(lambda: host.playing() and guest.playing())
    for dev in (host, guest):
        writes = dev.flash_ops()
        assert not dev.device_save_digital_only() and dev.flash_ops() == writes
        assert dev.device_speaker_mode() == 0
    monitor = True

    guest.device_button(HOME)
    assert guest.panel_menu() == 0 and guest.device_native_page() == b"TRACKS"
    guest.device_button(HOME)
    assert guest.device_native_page() == b"HOME"
    guest.device_button(HOME)
    assert guest.device_native_page() == b"TRACKS"
    host.device_button(SEQ)
    host.device_turn(ALGO, 5)  # Multiple detents can accumulate while the LCD is painting.
    host.device_turn(SELECT, 3)
    assert host.device_native_page() == b"SONG"
    host.device_turn(SELECT, -3)
    guest.device_turn(ALGO, 3)
    assert host.device_native_page() == b"STEP" and host.track() == 5
    assert guest.device_native_page() == b"TRACKS" and guest.track() == 3
    pump(500)
    assert host.gate(3, 10) == guest.gate(3, 10) == 1
    assert guest.device_tracks_gate_pixel(3, 10)
    guest.device_step(10)
    until(lambda: not host.gate(3, 10) and not guest.gate(3, 10))
    pump(500)
    assert not guest.device_tracks_gate_pixel(3, 10)

    # Track-addressed LEVEL, LEN and PAN continue to their original target if
    # the follower picks another row before any of the edits are delivered.
    level = host.mixer_level(3)
    length = host.pattern_length(3)
    pan = host.mixer_pan(3)
    other = host.mixer_level(4)
    guest.device_turn(K1 + 1, -3)
    guest.device_turn(K1 + 2, 2)
    guest.device_turn(K1 + 3, 4)
    guest.device_turn(K1, 1)
    guest.device_turn(K1 + 1, -2)
    guest.device_turn(K1, -1)
    def mixer(dev):
        return dev.mixer_level(3), dev.pattern_length(3), dev.mixer_pan(3), dev.mixer_level(4)
    until(lambda: mixer(host) == mixer(guest) == (level - 3, length + 2, pan + 4, other - 2))

    hold_home(host)
    assert menu_pixels(host) == settings[0]
    assert guest.panel_menu() == 0 and guest.device_native_page() == b"TRACKS"
    hold_home(guest)
    assert menu_pixels(guest) == settings[1]
    for dev in (host, guest):
        session_row(dev)
        dev.device_button(OK)
        assert dev.panel_menu() == 4
    assert (host.section(), host.field(), host.guest_track()) == host_cursor
    assert (guest.section(), guest.field(), guest.guest_track()) == guest_cursor
    assert host.track() == 5 and guest.track() == 3
    pump(500)
    assert sounding

    hold_home(guest)
    session_row(guest)
    monitor = False
    guest.device_turn(K1, -1)
    pump(1600)
    assert guest.mode() == 0 and host.mode() == 1 and host.playing()
    assert [guest.device_track_hash(k) for k in range(8)] == personal
    hold_home(host)
    session_row(host)
    host.device_turn(K1, -1)
    pump(500)
    assert host.mode() == guest.mode() == 0 and host.playing()
    print("Both panels kept their full native HOME and MENU during matching playback, resumed independent Session cursors and left explicitly.", flush=True)


def usb_radio_start(folder, lib):
    source = device(folder, lib, "requested-host")
    assert command(source, "solo play") != "OK"  # attached peer
    source.device_link(0)
    assert command(source, "play") != "OK"
    assert command(source, "solo play") == "OK"
    source.device_tick(20)
    assert source.playing() and command(source, "close") != "OK"
    assert command(source, "solo stop") == "OK"
    source.device_tick(20)
    assert not source.playing()
    assert command(source, "host") == "OK"
    assert command(source, "close") == "OK" and "waiting 0" in command(source, "info")
    assert command(source, "host") == "OK"
    flash = FLASH()
    source.device_flash(flash)
    for action in ("host", "browse"):
        dev = device(folder, lib, "post-update-" + action, saved=flash)
        dev.device_radio_boot(0, 0, 0)
        assert dev.device_radio_poll(5000) == 0  # persisted request on an unclean boot
        assert "waiting 1" in command(dev, "info")
        assert command(dev, action) == "OK"
        assert dev.device_radio_poll(6000) == 1
        assert dev.device_radio_poll(7000) == 1
        assert dev.device_radio_role() == int(action == "host")
    clean = device(folder, lib, "clean-host", saved=flash)
    clean.device_radio_boot(1, 0, 0)
    assert clean.device_radio_poll(4999) == 0 and clean.device_radio_poll(5000) == 1
    guarded = device(folder, lib, "guarded-host", saved=flash)
    guarded.device_radio_boot(0, 1, 0)
    assert command(guarded, "host") != "OK" and guarded.device_radio_poll(5000) == 0
    guarded.device_radio_boot(0, 0, 1)
    assert command(guarded, "host") == "OK" and guarded.device_radio_poll(6000) == 0
    print("Explicit USB host and browse started the radio after an unclean boot; unattended restart, safe start and update-key guards passed.", flush=True)

def automatic_session_restore(folder, libs):
    # Random-static BLE address bytes followed by the on-air address type.
    identities = (bytes.fromhex('C102030405C601'), bytes.fromhex('C20708090ACB01'))
    host_id = identities[0]
    host_name = host_id[:6][::-1].hex().upper()
    neighbor = bytes.fromhex('C30C0D0E0FCC01')
    other_type = host_id[:6] + b'\x00'
    seeds = (47, 22)
    bonds = [(C.c_uint8 * 32)(*((71 * i + n) % 256 for n in range(32))) for i in (1, 2)]

    def flash_of(dev):
        saved = FLASH()
        dev.device_flash(saved)
        return saved

    def tracks(dev):
        return [dev.device_track_hash(k) for k in range(8)]

    def check_bond(dev, i):
        read = (C.c_uint8 * 32)()
        assert dev.device_bond(0, read, 0) == 32 and bytes(read) == bytes(bonds[i])
        assert dev.device_speaker_mode() == 2

    class Air:
        def __init__(self):
            self.units = [None, None]
            self.born = [0, 0]
            self.stamp = 0
            self.linked = False
            self.link_available = True
            self.clock_only_link = False
            self.spoof_peer_type = False
            self.ids = list(identities)
            self.pcm = (C.c_int32 * 64)()

        def boot(self, i, name, saved=None):
            unit = device(folder, libs[i], name, saved=saved)
            unit.device_restore_boot()
            self.units[i] = unit
            self.born[i] = self.stamp
            return unit

        def pump(self, blocks):
            for _ in range(blocks):
                self.stamp += 32 * 544
                host, guest = self.units
                for i, unit in enumerate(self.units):
                    if unit is None:
                        continue
                    unit.replica_test_time(self.stamp - self.born[i], 120000 * i)
                    unit.replica_test_render(self.pcm, 32)
                    other = self.units[1 - i]
                    nearby = [neighbor]
                    if self.spoof_peer_type:
                        nearby.append(other_type)
                    if other is not None and other.device_restore_starts() and other.device_radio_role() == 1:
                        nearby.append(self.ids[1 - i])
                    unit.device_restore_advertisements(b''.join(nearby), len(nearby))
                    unit.device_restore_service()
                if self.link_available and host is not None and guest is not None and not self.linked:
                    compatible = (host.device_radio_role(), guest.device_radio_role()) == (1, 0)
                    selected = host.device_restore_starts() and guest.device_restore_starts() and guest.device_restore_target(host_id)
                    if compatible and (self.clock_only_link or selected):
                        host.device_restore_link(self.ids[1], self.ids[1][6])
                        guest.device_restore_link(self.ids[0], self.ids[0][6])
                        self.linked = True
                for src, dst in ((host, guest), (guest, host)):
                    if src is None:
                        continue
                    packet = take(src)
                    if packet and self.linked:
                        dst.device_rx(packet, len(packet))

        def until(self, ready):
            for _ in range(1875):
                self.pump(24)
                if ready():
                    return
            raise AssertionError(('automatic session timeout', [command(d, 'info') for d in self.units if d is not None]))

    def shared_ready(host, guest):
        return (host.mode(), guest.mode()) == (1, 2) and host.replica_test_live() and guest.replica_test_ready()

    source = Air()
    host, guest = [source.boot(i, f'restore-source-{i}') for i in range(2)]
    for i, unit in enumerate((host, guest)):
        unit.device_restore_identity(identities[i][:6])
        unit.replica_test_patch(seeds[i])
        assert unit.device_restore_save(i)
        assert unit.device_bond(0, bonds[i], 1) == 32 and unit.device_save_digital_only()
    guest.device_restore_remember(neighbor)
    assert command(host, 'host') == command(guest, 'browse') == 'OK'
    source.until(lambda: host.device_restore_starts() and guest.device_restore_starts())
    source.pump(24)
    assert host_name in command(guest, 'peers')
    assert command(guest, 'join ' + host_name) == 'OK'
    source.until(lambda: shared_ready(host, guest))
    assert tracks(guest) == tracks(host)
    source.pump(24)  # Both main loops have committed the learned pairing.
    saved = [flash_of(unit) for unit in (host, guest)]

    # Even an existing clock-only link can carry a valid offer from another instrument.
    foreign = Air()
    foreign.clock_only_link = True
    foreign.ids[0] = neighbor
    outsider = foreign.boot(0, 'restore-foreign-host', saved[0])
    outsider.device_restore_identity(neighbor[:6])
    newcomer = foreign.boot(1, 'restore-foreign-guest', saved[1])
    foreign.until(lambda: outsider.mode() == 1)
    foreign.pump(4000)
    assert foreign.linked and newcomer.mode() == 0 and not newcomer.replica_test_ready()
    assert newcomer.slot() == 1 and newcomer.knob(0) == seeds[1]
    print('A different FM-1 offering a session over an existing FM-Link did not replace the remembered host.', flush=True)

    for first in (0, 1):
        air = Air()
        air.spoof_peer_type = True
        alone = air.boot(first, f'restore-order-{first}-first', saved[first])
        assert alone.slot() == first and alone.knob(0) == seeds[first]
        local = tracks(alone)
        air.pump(12000)  # Beyond the normal clean-boot Bluetooth start delay.
        assert alone.device_restore_starts() == 1 and not alone.mode() and not alone.playing()
        assert tracks(alone) == local
        if first == 1:
            assert not alone.device_restore_target(neighbor), 'remembered other FM-1 replaced the exact host'
            assert not alone.device_restore_target(other_type), 'address type was dropped from host identity'
        second = 1 - first
        later = air.boot(second, f'restore-order-{first}-later', saved[second])
        assert later.slot() == second and later.knob(0) == seeds[second]
        host, guest = air.units
        personal = tracks(guest)
        air.until(lambda: shared_ready(host, guest))
        assert not host.playing() and not guest.playing(), 'restore started transport'
        assert tracks(guest) == tracks(host) and tracks(host) != personal
        for i, unit in enumerate((host, guest)):
            check_bond(unit, i)
        print(f'{"Host" if first == 0 else "Guest"}-first boot restored the paired Slot A session when its peer returned.', flush=True)

        if first == 1:
            air.linked = air.link_available = False
            for unit in (host, guest):
                unit.device_restore_link(None, 0)
            air.until(lambda: host.mode() == guest.mode() == 0)
            assert tracks(guest) == personal
            air.link_available = True
            air.until(lambda: shared_ready(host, guest))
            assert tracks(guest) == tracks(host) and not host.playing() and not guest.playing()
            print('A dropped link restored the guest project until the exact host returned.', flush=True)

        # Cancel each side independently while the other endpoint still remembers the pair.
        cancelled = 1 - first
        if cancelled == 1:
            leave_session(guest)
            assert guest.mode() == 0 and tracks(guest) == personal
        else:
            assert command(host, 'close') == 'OK' and host.mode() == 0
        air.pump(3000)
        assert air.units[cancelled].mode() == 0, 'cancellation re-opened on the existing link'
        cancel_flash = flash_of(air.units[cancelled])

        reboot = Air()
        reboot.clock_only_link = True  # A manually enabled clock-only link may still connect.
        for i in (0, 1):
            unit = reboot.boot(i, f'restore-cancel-{cancelled}-{i}', cancel_flash if i == cancelled else saved[i])
            unit.device_enable_radio()
            check_bond(unit, i)
        reboot.pump(12000)
        assert reboot.linked and reboot.units[cancelled].mode() == 0
        assert reboot.units[cancelled].slot() == cancelled and reboot.units[cancelled].knob(0) == seeds[cancelled]
        print(f'Explicit {"guest leave" if cancelled else "host close"} stayed off after reboot and clock-only reconnect.', flush=True)


def running_offer(folder, libs):
    host, guest = (device(folder, lib, f"late-{k}") for k, lib in enumerate(libs))
    choose(host, False)
    choose(guest, True)
    host.replica_test_patch(47)
    guest.replica_test_patch(22)
    guest.device_known_peer()
    stamp = 24000000
    pcm = (C.c_int32 * 64)()

    def pump(blocks):
        nonlocal stamp
        for _ in range(blocks):
            stamp += 32 * 544
            for dev, offset in ((host, 0), (guest, 120000)):
                dev.replica_test_time(stamp, offset)
                dev.replica_test_render(pcm, 32)
                dev.replica_test_wire()
            for src, dst in ((host, guest), (guest, host)):
                pkt = take(src)
                if pkt:
                    dst.device_rx(pkt, len(pkt))

    pump(3500)
    host.replica_test_start()
    pump(3500)
    assert host.playing() and guest.playing() and guest.mode() == 0
    assert guest.knob(0) == 22
    guest.local_modal(1)
    host.device_button(OK)
    pump(1200)
    assert host.mode() == 1 and guest.mode() == 0 and guest.playing()
    guest.local_modal(0)
    pump(50)
    assert guest.mode() == 2 and guest.replica_test_quiet() and not guest.playing()
    assert guest.panel_menu() == 0 and guest.device_native_page() == b"TRACKS"
    leave_session(guest)
    pump(7000)
    assert guest.mode() == 0 and guest.knob(0) == 22 and guest.playing()
    assert command(guest, "browse") == "OK"
    assert command(guest, "join 060504030201") == "OK"
    pump(50)
    assert guest.mode() == 2 and guest.replica_test_quiet() and not guest.playing()
    print("A running clock-only follower joined a shared offer by menu role and by saved peer ID; a pending confirmation deferred entry.", flush=True)


def run(folder, libraries, reverse):
    devices = [device(folder, lib, f"fm{index}-{reverse}") for index, lib in enumerate(libraries)]
    leader, follower = devices[::-1] if reverse else devices
    choose(leader, False)
    choose(follower, True)
    sources = device(folder, libraries[0], f"sample-sources-{reverse}")
    required = [sources.replica_test_set_sources(i) for i in range(5)]
    assert required == [1, 2, 6, 6, 7], required
    leader.replica_test_patch(47)
    follower.replica_test_patch(22)
    leader.replica_test_sample_install(0, 32)
    leader.replica_test_kit_sample()
    leader.replica_test_free_pan()
    follower.replica_test_free_pan()
    warmup = (C.c_int32 * 64)()
    for _ in range(333):
        follower.replica_test_render(warmup, 32)
    assert leader.replica_test_phase() != follower.replica_test_phase()
    leader.replica_test_song()
    follower.replica_test_sample_install(0, 77)
    personal_sample = follower.replica_test_sample(0)
    stamp = 24000000
    count = 0
    on_air = set()
    corrupted = False
    dropped_start = False

    def clock():
        leader.replica_test_time(stamp, 0)
        follower.replica_test_time(stamp, 120000)

    def wire():
        nonlocal count, corrupted, dropped_start
        for dev in devices:
            dev.replica_test_wire()
        for src, dst in ((follower, leader), (leader, follower)):
            data = take(src)
            if data:
                count += 1
                if data[0] == 0xb4: on_air.add(data[11])
                if not dropped_start and src is leader and data[0] == ord("S") and (data[2] & 3) == 3:
                    dropped_start = True
                    continue
                if count % 37:
                    if (not corrupted and src is leader and data[0] == 0xb3 and data[1] == 10 and
                        len(data) > 12 and (int.from_bytes(data[6:9], "little") & 0x3fffff) >= 512):
                        data = data[:-1] + bytes([data[-1] ^ 1])
                        corrupted = True
                    dst.device_rx(data, len(data))
                    if count % 23 == 0:
                        dst.device_rx(data, len(data))

    def exchange():
        nonlocal stamp
        stamp += 120000
        clock()
        wire()

    def until(check):
        for _ in range(60000):
            exchange()
            if check():
                return
        raise AssertionError(("sync timed out", count, follower.replica_test_blocked(), leader.mode(), follower.mode()))

    until(follower.replica_test_clock)
    leader.device_button(OK)
    follower.device_button(OK)
    assert leader.mode() == 1 and follower.mode() == 2
    leader.device_button(HOME)
    leader.device_button(HOME)  # The HOME waveform's live pads send both hits and releases.
    until(lambda: follower.replica_test_ready() and leader.replica_test_live())
    assert corrupted
    assert leader.replica_test_sample(0) == follower.replica_test_sample(1) != 0
    assert follower.replica_test_sample(0) == personal_sample
    assert [follower.knob(i) for i in range(8)] == [leader.knob(i) for i in range(8)]
    print("Different patches converged; the missing sample recovered after corruption, packet loss and duplication", flush=True)

    frames = 32
    a = (C.c_int32 * (frames * 2))()
    b = type(a)()
    sounding = False
    leader.replica_test_start()
    assert not follower.playing()
    for block in range(8192):
        stamp += frames * 544
        clock()
        if block == 750:
            for value in range(60, 77):
                leader.local_knob(5, value)
        if block == 1300:
            # Alternating targets cannot collapse into one same-knob edit.
            for turn in range(129):
                leader.local_knob(turn % 2 + 3, 60 + turn % 33)
        if block == 930:
            leader.replica_test_toggle(0, 3)
        if block == 500:
            leader.replica_test_pad(1)
        if block == 510:
            leader.replica_test_pad(0)
        leader.replica_test_render(a, frames)
        follower.replica_test_render(b, frames)
        wire()
        assert bool(leader.playing()) == bool(follower.playing()), ("transport", block, follower.replica_test_offset())
        assert bytes(a) == bytes(b), ("first mismatched stereo block", block,
                                      leader.replica_test_step(), follower.replica_test_step(),
                                      leader.replica_test_voices(), follower.replica_test_voices())
        sounding |= any(a)
    assert dropped_start
    assert leader.knob(5) == follower.knob(5) == 76
    assert leader.knob(3) == follower.knob(3) == 89
    assert leader.knob(4) == follower.knob(4) == 88
    assert leader.replica_test_phase() == follower.replica_test_phase()
    print("Different free-running LFO phases aligned on PLAY; single and alternating knob bursts kept their final values.")
    assert leader.gate(0, 3) == follower.gate(0, 3) == 1
    assert {0, 4, 7, 8} <= on_air, ("missing real pad messages", on_air)
    assert sounding and leader.playing()
    assert leader.replica_test_rng() == follower.replica_test_rng()
    assert leader.replica_test_cue(1) == 0
    before = leader.pattern_length(0)
    for block in range(120000):
        stamp += frames * 544
        clock()
        leader.replica_test_render(a, frames)
        follower.replica_test_render(b, frames)
        wire()
        assert leader.pattern_length(0) == follower.pattern_length(0), ("cue boundary", block)
        if leader.pattern_length(0) != before:
            assert leader.pattern_length(0) == 4
            break
    else:
        raise AssertionError(("live pattern cue did not commit", on_air))
    print("Both players switched to a differently sized pattern on the same sequencer block.")
    leader.replica_test_stop()
    for _ in range(400):
        stamp += frames * 544
        clock()
        leader.replica_test_render(a, frames)
        follower.replica_test_render(b, frames)
        wire()
    assert not leader.playing() and not follower.playing()
    assert leader.replica_test_play_song() == 0
    heard_rows = set()
    for block in range(8192):
        stamp += frames * 544
        clock()
        leader.replica_test_render(a, frames)
        follower.replica_test_render(b, frames)
        wire()
        row = leader.replica_test_row()
        assert row == follower.replica_test_row(), ("song rows", block, row, follower.replica_test_row())
        heard_rows.add(row)
        if row >= 0:
            assert leader.replica_test_step() == follower.replica_test_step()
            assert leader.replica_test_rng() == follower.replica_test_rng()
    assert {0, 1} <= heard_rows
    assert leader.playing(), ("song ended before disconnect", leader.rows(), leader.replica_test_row())
    print("Both local sequencers performed two different song rows, including repeats and looping.")
    for dev in devices:
        dev.device_link(0)
        dev.replica_test_service(0)
    assert leader.mode() == follower.mode() == 0
    assert follower.knob(5) == 27 and follower.replica_test_sample(0) == personal_sample
    for dev in devices:
        dev.device_link(1)
    leader.device_open_session_row()
    leader.device_button(OK)
    follower.device_button(OK)
    until(lambda: leader.replica_test_live() and follower.replica_test_ready())
    assert leader.playing(), ("song ended while resyncing",leader.rows(),leader.replica_test_row())
    for _ in range(400):
        stamp += frames * 544
        clock()
        leader.replica_test_render(a, frames)
        follower.replica_test_render(b, frames)
        wire()
    assert leader.playing() and not follower.playing() and follower.replica_test_quiet(), (
        "mid-song rejoin", leader.playing(), follower.playing(), follower.replica_test_quiet(),
        leader.mode(), follower.mode(), follower.replica_test_ready(), follower.replica_test_clock(),
        follower.replica_test_timeline())
    print("A mid-song rejoin restored the personal patch on disconnect and waited silently for the next shared start.")
    leave_session(follower)
    assert follower.knob(5) == 27
    print("Independent stereo engines matched 262144 frames, including probability steps; edit and exit passed")
    leader.replica_test_sample_install(0, 5)
    follower.replica_test_sample_install(2, 81)
    before = [follower.replica_test_sample(i) for i in range(3)]
    assert all(before)
    follower.device_open_session_row()
    follower.device_button(OK)
    until(follower.replica_test_blocked)
    assert not follower.replica_test_ready()
    assert before == [follower.replica_test_sample(i) for i in range(3)]
    leave_session(follower)
    print("An import with all sample slots occupied left every personal sample intact.")
    leader.replica_test_stop()
    for _ in range(400):
        stamp += frames * 544
        clock()
        leader.replica_test_render(a, frames)
        follower.replica_test_render(b, frames)
        wire()
    leader.replica_test_no_sample_tracks()
    follower.device_open_session_row()
    follower.device_button(OK)
    until(lambda: leader.replica_test_live() and follower.replica_test_ready())
    assert before == [follower.replica_test_sample(i) for i in range(3)]
    print("A synth-only project joined with all follower slots occupied, including a silent layer assigned a user bank.")

def missed_audio_halves(host, guest, stamp):
    """Run the two real sequencers on independently interrupted 256-frame DMA schedules."""
    pcm = (C.c_int32 * 64)()
    assert command(host, "play") == "OK"
    first_beat = None
    missed = [0, 0]
    matches = 0
    spb = 44100 * 60 // host.tempo()
    for half in range(3100):
        # The measured host processed 164 of 172 halves per second. The
        # guest has its own gaps, including one 70 ms burst beyond FML_RESYNC.
        omit = (half % 23 == 22, half % 37 == 36 or 1600 <= half < 1612)
        for i in range(2):
            missed[i] += omit[i]
        for block in range(8):
            stamp += 32 * 544
            for i, d in enumerate((host, guest)):
                offset = 0 if i == 0 else 120000
                # IRQ arrival jitter is common to all eight blocks of a half.
                jitter = ((half * (13 + i) % 17) - 8) * 544
                d.replica_test_time(stamp + jitter, offset)
                if not omit[i]:
                    d.replica_test_render(pcm, 32)
                d.replica_test_wire()
        if half % 2:
            for src, dst in ((guest, host), (host, guest)):
                pkt = take(src)
                if pkt:
                    dst.device_rx(pkt, len(pkt))
        if half == 240:
            assert host.playing() and guest.playing()
            first_beat = host.replica_test_beats()
        if half > 240:
            assert host.playing() and guest.playing(), ("same run stopped", half)
            if not any(omit) and not 1600 <= half < 1630:
                # Exclude an actively missing half. By the end of the next
                # full half both have processed all step and probability events.
                expected = first_beat + (half - 240) * 256 * 65536 // spb
                for d in (host, guest):
                    error = (d.replica_test_beats() - expected) * spb // 65536
                    assert abs(error) < 280, ("lost elapsed musical time", half, error)
                assert abs(host.replica_test_step() - guest.replica_test_step()) <= 1
                matches += host.replica_test_rng() == guest.replica_test_rng()
    assert min(missed) > 80 and host.replica_test_step() > 100 and matches > 2400
    def transport_blocks(count, lose_stop=False):
        nonlocal stamp
        for _ in range(count):
            stamp += 32 * 544
            for d, offset in ((host, 0), (guest, 120000)):
                d.replica_test_time(stamp, offset)
                d.replica_test_render(pcm, 32)
                d.replica_test_wire()
            for src, dst in ((guest, host), (host, guest)):
                pkt = take(src)
                if pkt and not (lose_stop and src is host and pkt[0] == ord("S") and not pkt[2] & 1):
                    dst.device_rx(pkt, len(pkt))
    assert command(host, "stop") == "OK"
    transport_blocks(200, lose_stop=True)
    assert not host.playing() and guest.playing() and guest.replica_test_step() > 100
    assert command(host, "play") == "OK"
    transport_blocks(1500)
    assert host.playing() and guest.playing() and host.replica_test_step() == guest.replica_test_step() < 12
    assert command(host, "stop") == "OK"
    transport_blocks(20)
    assert not host.playing() and not guest.playing()
    print("Both sequencers kept time through independent missing DMA halves, IRQ jitter and a 70 ms guest stall.", flush=True)
    return stamp


def menu_swap(folder, libs, backup, tracks_preview, wire_delay=0):
    first, second = [device(folder, lib, f"swap-{k}") for k, lib in enumerate(libs)]
    if backup:
        slot = json.loads(backup.read_text())["projects"]["A"]
        def part(name):
            obj = slot["objects"][name]
            raw = base64.b64decode(obj["data"], validate=True)
            assert len(raw) == obj["size"] and zlib.crc32(raw) == int(obj["crc32"], 16)
            return raw
        record, locks = part("record"), part("locks")
        assert second.device_load_slot_a(record, len(record), locks, len(locks)) and second.slot() == 0
        assert [second.device_model(k) for k in range(8)] == slot["summary"]["models"]
    else:
        second.replica_test_patch(47)
    first.replica_test_patch(22)
    assert first.device_speaker_mode() == second.device_speaker_mode() == 0
    select_row(first, b"SPEAKER", 12)
    first.device_button(OK)
    assert first.device_speaker_mode() == 1 and second.device_speaker_mode() == 0
    first.device_turn(K1, -1)
    assert first.device_speaker_mode() == 0
    first.device_turn(K1, 1)
    assert first.device_speaker_mode() == 1
    first.device_button(OK)
    assert first.device_speaker_mode() == 2
    first.device_button(OK)
    assert first.device_speaker_mode() == 0
    first.device_button(OK)
    second.fail_flash()
    assert not second.device_save_digital_only()
    second.allow_flash()
    assert second.device_save_digital_only()
    writes = second.flash_ops()
    assert second.device_save_digital_only() and second.flash_ops() == writes
    assert first.device_speaker_mode() == 1 and second.device_speaker_mode() == 2
    select_row(first, b"SESSION", 12)
    bonds = [(C.c_uint8 * 32)(*[seed+i for i in range(32)]) for seed in (12, 72)]
    for dev, bond in zip((first, second), bonds):
        assert dev.device_bond(0, bond, 1) == 32
    stamp = 24000000
    for host, guest in ((first, second), (second, first)):
        personal = [guest.knob(i) for i in range(8)]
        expected = [host.knob(i) for i in range(8)]
        models = [host.device_model(i) for i in range(8)]
        choose(host, False)
        choose(guest, True)
        incoming = deque()
        delay = wire_delay if backup and host is second else 0
        data_frames = 0
        compact_frames = 0
        def until(check):
            nonlocal stamp, data_frames, compact_frames
            for _ in range(60000):
                stamp += 120000
                for d, offset in ((first, 120000), (second, 0)):
                    d.replica_test_time(stamp, offset)
                    d.replica_test_wire()
                for a, b in ((first, second), (second, first)):
                    packet = take(a)
                    if packet:
                        if packet[0] == 0xb3:
                            data_frames += 1
                            compact_frames += bool(packet[8] & 0x80)
                        incoming.append((stamp + delay * 24000, b, packet))
                while incoming and incoming[0][0] <= stamp:
                    _, receiver, packet = incoming.popleft()
                    receiver.device_rx(packet, len(packet))
                if check():
                    return
            raise AssertionError(("role swap timeout", host.mode(), guest.mode()))
        until(guest.replica_test_clock)
        assert guest.mode() == 0
        if host is second:
            guest.device_known_peer()
            assert command(guest, "browse") == "OK"
            assert command(guest, "peers") == "060504030201 Felucca FM-1"
            assert command(guest, "join 060504030202") != "OK"
        host.device_button(OK)
        if host is second:
            # The slot is connected and the scan is empty. Browse stays in
            # clock-only mode until the requested host is selected.
            due = stamp + 24000000
            until(lambda: stamp >= due)
            assert guest.mode() == 0
            assert command(guest, "join 060504030201") == "OK"
        join_started = stamp
        until(lambda: host.replica_test_live() and guest.replica_test_ready())
        if backup and host is second:
            print(f"Slot A joined in {(stamp - join_started) / 24000:.0f} simulated ms with "
                  f"{data_frames} data replies ({compact_frames} compact) at {wire_delay} ms one-way delay.", flush=True)
            if delay:
                # The audio check below uses the immediate wire. Let the
                # clock filters replace their delayed samples first.
                incoming.clear()
                delay = 0
                settled = stamp + 8 * 24000000
                until(lambda: stamp >= settled)
        assert command(host, "host") == "OK"
        assert command(guest, "play") != "OK"
        if host is second:
            assert command(guest, "join 060504030201") == "OK"
        assert [guest.knob(i) for i in range(8)] == expected
        assert [guest.device_model(i) for i in range(8)] == models
        for k in range(8):
            assert host.device_track_hash(k) == guest.device_track_hash(k), ("track state", k)
        if tracks_preview and host is second:
            host.device_button(HOME)
            preview = Image.new("RGB", (480, 240))
            for i, dev in enumerate((host, guest)):
                assert dev.panel_menu() == 0 and dev.device_native_page() == b"TRACKS"
                dev.device_colour(False)
                framebuffer = (C.c_uint16 * (240 * 240))()
                for _ in range(42):
                    dev.device_framebuffer(framebuffer)
                frame = folder / f"tracks-{i}.ppm"
                dev.device_screen(os.fsencode(frame))
                with Image.open(frame) as panel:
                    preview.paste(panel, (240 * i, 0))
            preview.save(tracks_preview)
        if backup and host is second:
            assert command(host, "play") == "OK"
            a, b = (C.c_int32 * 64)(), (C.c_int32 * 64)()
            heard = False
            for block in range(2304):
                if block == 2048:
                    assert host.playing() and guest.playing()
                    assert command(host, "stop") == "OK"
                stamp += 32 * 544
                for d, offset in ((first, 120000), (second, 0)):
                    d.replica_test_time(stamp, offset)
                host.replica_test_render(a, 32)
                guest.replica_test_render(b, 32)
                for src, dst in ((guest, host), (host, guest)):
                    src.replica_test_wire()
                    pkt = take(src)
                    if pkt:
                        dst.device_rx(pkt, len(pkt))
                assert bytes(a) == bytes(b), ("slot A audio", block, host.playing(), guest.playing(),
                    host.replica_test_step(), guest.replica_test_step(), guest.replica_test_timeline())
                heard |= any(a)
            assert heard and not host.playing() and not guest.playing()
        if host is second:
            stamp = missed_audio_halves(host, guest, stamp)
        for dev, bond in zip((first, second), bonds):
            read = (C.c_uint8 * 32)()
            assert dev.device_bond(0, read, 0) == 32 and bytes(read) == bytes(bond)
        leave_session(guest)
        due = stamp + 24000000
        until(lambda: stamp >= due)
        assert not guest.mode(), "an offer already left must stay clock-only"
        leave_session(host)
        assert not host.mode() and not guest.mode()
        assert [guest.knob(i) for i in range(8)] == personal
    for k, (dev, bond) in enumerate(zip((first, second), bonds)):
        flash = FLASH()
        dev.device_flash(flash)
        reboot = device(folder, libs[k], f"reboot-{k}", follower=bool(k), saved=flash)
        assert reboot.device_speaker_mode() == k + 1
        reboot.device_enable_radio()
        assert bool(reboot.device_joins()) == (k == 0)
        assert reboot.device_radio_role() == k
        assert reboot.device_speaker_mode() == k + 1
        read = (C.c_uint8 * 32)()
        assert reboot.device_bond(0, read, 0) == 32 and bytes(read) == bytes(bond)
    print("Both booted devices swapped roles through MENU, retained separate headset bonds and restored their own tracks.")
    if backup:
        print("The first device joined the second device's backed-up slot A; all eight tracks and 73,728 locally rendered stereo frames matched.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project-backup", type=Path)
    parser.add_argument("--tracks-preview", type=Path, help="save an image of both joined TRACKS screens")
    parser.add_argument("--wire-delay-ms", type=int, default=0, help="one-way delay for the backed-up slot test")
    parser.add_argument("--restore-only", action="store_true", help="run the automatic-session-restore regression only")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        libs = compile_pair(folder)
        automatic_session_restore(folder, libs)
        if args.restore_only:
            raise SystemExit(0)
        usb_radio_start(folder, libs[0])
        native_knob_conflict(folder, libs)
        home_navigation(folder, libs)
        running_offer(folder, libs)
        menu_swap(folder, libs, args.project_backup, args.tracks_preview, args.wire_delay_ms)
        for reverse in (False, True):
            print("Testing the second FM-1 as host" if reverse else "Testing the first FM-1 as host", flush=True)
            run(folder, libs, reverse)

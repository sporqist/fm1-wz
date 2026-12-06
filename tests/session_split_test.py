# SPDX-License-Identifier: GPL-3.0-only
"""Split session, with real panel input and only a simulated FM-Link cable."""
import ctypes as C
from pathlib import Path
import tempfile

from session_pair import ALGO, FLASH, HOME, K1, K2, OK, SELECT, device, take
from session_replica_test import choose, compile_pair, leave_session, select_row


def split(folder, libs):
    host, guest = [device(folder, lib, f"split-{i}") for i, lib in enumerate(libs)]
    choose(host, False)
    choose(guest, True)
    host.replica_test_patch(47)
    guest.replica_test_patch(22)
    assert host.device_layout() == 1
    stamp = 24000000
    audio = [(C.c_int32 * 64)(), (C.c_int32 * 64)()]
    drop = False

    def pump(blocks=1, compare=False):
        nonlocal stamp, drop
        for _ in range(blocks):
            stamp += 32 * 544
            for dev, pcm, offset in zip((host, guest), audio, (0, 120000)):
                dev.replica_test_time(stamp, offset)
                dev.replica_test_render(pcm, 32)
                dev.replica_test_wire()
            for src, dst in ((host, guest), (guest, host)):
                p = take(src)
                if p:
                    if drop and src is host and p[:1] == b"S":
                        drop = False
                        continue
                    dst.device_rx(p, len(p))
            if compare:
                assert host.playing() and guest.playing()
                assert bytes(audio[0]) == bytes(audio[1]), stamp

    def until(check):
        for _ in range(40000):
            pump()
            if check():
                return
        raise AssertionError((host.mode(), guest.mode(), host.track(), guest.track(),
                              host.device_split_base(), guest.device_split_base()))

    def layout(dev, direction):
        dev.device_open_session_row()
        select_row(dev, b"LAYOUT", 12)
        dev.device_turn(K1, direction)

    until(guest.replica_test_clock)
    host.device_button(OK)
    guest.device_button(OK)
    until(lambda: host.replica_test_live() and guest.replica_test_ready() and guest.device_split_base() == 4)
    for dev, base in ((host, 0), (guest, 4)):
        assert dev.device_split_base() == base
        dev.device_turn(ALGO, 12)
        assert dev.guest_track() == base + 3
        dev.device_turn(ALGO, -12)
        assert dev.guest_track() == base
        dev.device_button(HOME)
        assert dev.device_native_page() == b"TRACKS"
        dev.device_turn(K1, 12)
        assert dev.track() == base + 3
        dev.device_turn(K1, -12)
        assert dev.track() == base
    before = host.mixer_level(0), host.mixer_level(4)
    host.device_turn(K2, -2)
    guest.device_turn(K2, -3)
    until(lambda: host.mixer_level(0) == guest.mixer_level(0) == before[0] - 2 and
          host.mixer_level(4) == guest.mixer_level(4) == before[1] - 3)
    until(lambda: all(host.device_track_hash(i) == guest.device_track_hash(i) for i in range(8)))
    host.replica_test_start()
    until(lambda: host.playing() and guest.playing())
    icons = set()
    for _ in range(16):
        pump(100, compare=True)
        icons.add(host.device_link_icon())
    assert icons == {2, 3}, icons
    layout(guest, 1)
    assert guest.device_split_base() == 4
    guest.device_button_state(OK, 1)
    assert guest.device_split_base() == 0
    guest.device_turn(K2, 3)
    guest.device_button_state(OK, 0)
    assert guest.device_split_base() == 4 and guest.track() == 4
    pump(500, compare=True)
    assert host.mixer_level(0) == before[0] - 2 and host.mixer_level(4) == before[1] - 3
    drop = True
    layout(host, 1)
    pump(3000, compare=True)
    assert not drop and (host.device_split_base(), guest.device_split_base()) == (4, 0)
    assert (host.track(), guest.track()) == (4, 0)
    host.replica_test_stop()
    until(lambda: not host.playing() and not guest.playing())
    host.device_restore_service()
    saved = FLASH()
    host.device_flash(saved)
    reboot = device(folder, libs[0], "split-reboot", saved=saved)
    assert reboot.device_layout() == 2
    layout(host, -1)
    until(lambda: guest.device_split_base() == 4)
    layout(host, -1)
    until(lambda: guest.device_split_base() == -1)
    assert host.device_split_base() == -1
    # Either panel can request clock-only playback. No project packets
    # should follow once both units see the request.
    for index, owner in enumerate((guest, host)):
        owner.device_open_session_row()
        select_row(owner, b"MODE", 12)
        owner.device_turn(K1, 1)
        until(lambda: all(d.device_time_only() and not d.mode() for d in (guest, host)))
        assert guest.knob(0) == 22 and host.knob(0) == 47
        assert guest.device_split_base() == host.device_split_base() == -1
        owner.device_restore_service()
        owner.device_flash(saved)
        cold = device(folder, libs[index], f"clock-reboot-{index}", saved=saved)
        assert cold.device_time_only()
        host.device_set_tempo(137 + index)
        until(lambda: guest.tempo() == 137 + index)
        host.replica_test_start()
        until(lambda: host.playing() and guest.playing())
        owner.device_button(OK)
        pump(2000)
        assert host.device_time_only() and guest.device_time_only()
        assert host.replica_test_step() == guest.replica_test_step() > 0
        assert guest.knob(0) == 22 and host.knob(0) == 47
        assert not host.mode() and not guest.mode()
        host.replica_test_stop()
        until(lambda: not host.playing() and not guest.playing())
        owner.device_turn(K1, -1)
        until(lambda: not host.device_time_only() and not guest.device_time_only())
        for d in (host, guest):
            if not d.mode():
                d.device_open_session_row()
                d.device_button(OK)
        until(lambda: host.replica_test_live() and guest.replica_test_ready())
        assert guest.knob(0) == host.knob(0) == 47
    print("Time Sync from either panel: separate projects, tempo, play/stop, cold boot and return to sharing passed.")
    leave_session(guest)
    leave_session(host)
    assert not host.mode() and not guest.mode()
    assert host.device_link_icon() != 3 and guest.device_link_icon() != 3
    print("Split: paired edits, eight tracks, matching audio, link blink, peek, lost swap, cold boot and Shared/Solo passed.")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as d:
        split(Path(d), compile_pair(Path(d)))

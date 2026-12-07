# SPDX-License-Identifier: GPL-3.0-only
"""Split session, with real panel input and only a simulated FM-Link cable."""
import ctypes as C
from pathlib import Path
import tempfile

from session_pair import ALGO, BACK, EDIT, FLASH, HOME, K1, K2, OK, PLAY, PRESETS, SELECT, device, take
from session_replica_test import choose, compile_pair, leave_session, select_row


def split(folder, libs, latency=False):
    host, guest = [device(folder, lib, f"split-{int(latency)}-{i}") for i, lib in enumerate(libs)]
    choose(host, False)
    choose(guest, True)
    host.replica_test_patch(47)
    guest.replica_test_patch(22)
    assert host.device_layout() == 1
    stamp = 24000000
    audio = [(C.c_int32 * 64)(), (C.c_int32 * 64)()]
    drop = False
    faults = set()
    transit = []
    delay = 0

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
                    if (p[:1], len(p)) in faults:
                        faults.remove((p[:1], len(p)))
                        continue
                    transit.append((stamp + delay, dst, p))
            while transit and transit[0][0] <= stamp:
                _, dst, p = transit.pop(0)
                dst.device_rx(p, len(p))
                if p[:1] == b"P" and len(p) == 10:
                    dst.device_rx(p, len(p))  # retransmit the same control
            if compare:
                assert host.playing() and guest.playing()
                assert bytes(audio[0]) == bytes(audio[1]), stamp

    def until(check):
        for _ in range(40000):
            pump()
            if check():
                return
        raise AssertionError((host.mode(), guest.mode(), host.track(), guest.track(),
                              host.device_split_base(), guest.device_split_base(),
                              host.tempo(), guest.tempo(), host.playing(), guest.playing(), host.preset(4)))

    def layout(dev, direction):
        dev.device_open_session_row()
        select_row(dev, b"LAYOUT")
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
    if latency:
        # Keep initial pairing identical. Then optionally add a fixed radio
        # transit time per direction, including retries and background reads.
        delay = (latency - 1) * 24000
        print("One-way simulated latency", latency - 1, "ms", flush=True)
        for running in (False, True):
            if running:
                host.device_button(PLAY)
                until(lambda: host.playing() and guest.playing())
            pump(600)
            for user, track in ((host, 0), (guest, 4)):
                for change in ("step", "level", "lost step"):
                    pump(300)
                    start = stamp
                    if change == "level":
                        target = host.mixer_level(track) - 1
                        user.device_turn(K2, -1)
                        def done():
                            return host.mixer_level(track) == guest.mixer_level(track) == target
                    else:
                        if change == "lost step":
                            faults.add((b"e", 13) if user is guest else (b"\xb4", 19))
                        target = 1 - host.gate(track, 3)
                        user.device_step(3)
                        def done():
                            return host.gate(track, 3) == guest.gate(track, 3) == target
                    until(done)
                    ms = (stamp - start) / 24000
                    print("playing" if running else "stopped", "guest" if track else "host",
                          change, round(ms, 1), "ms", flush=True)
                    assert not faults and ms < (140 if change == "lost step" else 95), (change, ms)
                    if running:
                        pump(120, compare=True)
        return
    before = host.mixer_level(0), host.mixer_level(4)
    host.device_turn(K2, -2)
    guest.device_turn(K2, -3)
    until(lambda: host.mixer_level(0) == guest.mixer_level(0) == before[0] - 2 and
          host.mixer_level(4) == guest.mixer_level(4) == before[1] - 3)
    until(lambda: all(host.device_track_hash(i) == guest.device_track_hash(i) for i in range(8)))
    old = host.preset(4)
    other = host.device_track_hash(5)
    guest.device_turn(PRESETS, 1)
    guest.device_turn(K1, 1)
    until(lambda: host.preset(4) != old and host.device_track_hash(4) == guest.device_track_hash(4))
    first = host.preset(4)
    assert guest.track() == 5 and host.device_track_hash(5) == other
    guest.device_turn(K1, -1)
    guest.device_turn(PRESETS, 3)
    until(lambda: host.preset(4) != first and host.device_track_hash(4) == guest.device_track_hash(4))
    guest.device_turn(PRESETS, -3)
    until(lambda: host.preset(4) == first and host.device_track_hash(4) == guest.device_track_hash(4))
    print("Guest PRESETS follows the selected row across navigation and reverse turns.", flush=True)
    bpm = host.tempo()
    assert not host.peer_turn() and not guest.peer_turn()
    faults.update(((b"P", 10), (b"Q", 11)))
    guest.device_turn(SELECT, 2)
    pump(5)
    guest.device_turn(SELECT, 1)
    until(lambda: not faults and host.tempo() == guest.tempo() == bpm + 3)
    pump(800)
    assert host.tempo() == guest.tempo() == bpm + 3
    assert host.peer_turn() == 3 and not guest.peer_turn()
    pump(1800)
    assert not host.peer_turn()
    host.device_turn(SELECT, -2)
    until(lambda: guest.peer_turn() == -2 and host.tempo() == guest.tempo() == bpm + 1)
    assert not host.peer_turn()
    host.device_turn(SELECT, 2)
    until(lambda: not guest.peer_turn() and host.tempo() == guest.tempo() == bpm + 3)
    guest.device_button(PLAY)
    pump(5)
    guest.device_button(PLAY)
    pump(1700)
    assert not host.playing() and not guest.playing()
    guest.device_button(PLAY)
    until(lambda: host.playing() and guest.playing())
    assert guest.panel_menu() == 0 and guest.device_native_page() == b"TRACKS"
    guest.device_turn(SELECT, -1)
    pump(1400, compare=True)
    assert host.tempo() == guest.tempo() == bpm + 2
    host.device_button(PLAY)
    until(lambda: not host.playing() and not guest.playing())
    host.device_button(PLAY)
    until(lambda: host.playing() and guest.playing())
    icons = set()
    for _ in range(16):
        pump(100, compare=True)
        icons.add(host.device_link_icon())
    assert icons == {2, 3}, icons
    guest.device_turn(PRESETS, 1)
    until(lambda: host.preset(4) != first and host.device_track_hash(4) == guest.device_track_hash(4))
    assert guest.playing() and host.playing()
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
    guest.device_button(BACK)
    guest.device_button(BACK)
    guest.device_button(PLAY)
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
    guest.device_open_session_row()
    guest.device_button(OK)
    guest.device_button(EDIT)
    assert guest.panel_menu() == 4
    section = guest.section()
    guest.device_button(PLAY)
    until(lambda: host.playing() and guest.playing())
    assert guest.section() == section
    guest.device_button(PLAY)
    until(lambda: not host.playing() and not guest.playing())
    print("Split and Shared transport, live tempo, rapid taps and lost acknowledgements passed.", flush=True)
    # Either panel can request clock-only playback. No project packets
    # should follow once both units see the request.
    for index, owner in enumerate((guest, host)):
        owner.device_open_session_row()
        select_row(owner, b"MODE")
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
        guest.device_open_session_row()
        guest.device_button(BACK)
        guest.device_button(BACK)
        assert not guest.panel_menu()
        guest.device_turn(SELECT, -1)
        until(lambda: guest.tempo() == host.tempo() == 136 + index)
        drop = True
        guest.device_button(PLAY)
        until(lambda: host.playing() and guest.playing())
        assert not drop
        owner.device_open_session_row()
        select_row(owner, b"MODE")
        owner.device_button(OK)
        pump(2000)
        assert host.device_time_only() and guest.device_time_only()
        assert host.replica_test_step() == guest.replica_test_step() > 0
        assert guest.knob(0) == 22 and host.knob(0) == 47
        assert not host.mode() and not guest.mode()
        guest.device_open_session_row()
        guest.device_button(BACK)
        guest.device_button(BACK)
        guest.device_button(PLAY)
        until(lambda: not host.playing() and not guest.playing())
        owner.device_open_session_row()
        select_row(owner, b"MODE")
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
        pair = compile_pair(Path(d))
        split(Path(d), pair, latency=1)
        split(Path(d), pair, latency=9)
        split(Path(d), pair)

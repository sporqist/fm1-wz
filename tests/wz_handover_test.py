#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Paired Split handover at the real FM-Link message boundary."""
import ctypes as C
import os
from pathlib import Path
import subprocess
import tempfile

from session_pair import ALGO, HOME, K1, K2, OK, PLAY, PRESETS, ROOT, device
from session_replica_test import choose, select_row

IDLE, OUT, IN, ACCEPT, COMMIT, ACK, SYNC, CANCEL = range(8)
HELLO, STATE, OFFER, YES, NO, ASSIGN, SEEN, FOCUS = range(8)


def build(folder, wifi):
    lib = folder / ("wifi.so" if wifi else "link.so")
    subprocess.run(["python3", "tools/pack_factory_samples.py", "build/gen/felucca_samples.h",
                    folder / "felucca_samples.h"], check=True, cwd=ROOT)
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-shared", "-fPIC", "-Wl,-Bsymbolic",
                    "-Wno-int-to-pointer-cast", "-DSESSION_WIRE_CLOCK", "-DFELUCCA_BLE=1",
                    "-DFELUCCA_HEADPHONE_AUDIO=1", "-DWZ_HANDOVER=1", *(["-DWZ_WIFI_SESSION=1"] if wifi else []),
                    "-I" + str(folder), "-Ibuild/gen", "-Ifirmware/src", "tests/wz_handover_device.c",
                    "-o", lib, "-lm"], check=True, cwd=ROOT)
    return lib


def paired(folder, lib, reverse=False):
    host, guest = [device(folder, lib, f"{lib.stem}-{reverse}-{i}") for i in range(2)]
    host.device_set_layout(1)   # (the handover runs in SPLIT; new Wi-Fi settings start SHARED, bt_set.c)
    for i, d in enumerate((host, guest)):
        choose(d, bool(i))
        d.device_known_peer()
        d.device_open_session_row()
        d.replica_test_patch(47 if not i else 22)
    stamp = 24000000
    audio = [(C.c_int32 * 64)(), (C.c_int32 * 64)()]
    dropped = set()
    held = {}
    latest = {}
    blocked = set()
    compare = False

    def pump(blocks=1):
        nonlocal stamp
        for _ in range(blocks):
            stamp += 32 * 544
            for d, pcm, offset in zip((host, guest), audio, (0, 120000)):
                d.replica_test_time(stamp, offset)
                d.replica_test_render(pcm, 32)
                d.replica_test_wire()
            for i, (src, dst) in enumerate(((host, guest), (guest, host))):
                buf = (C.c_uint8 * 200)()
                p = bytes(buf[:src.device_take(buf)])
                if not p:
                    continue
                if p[:2] == b"g\xff":
                    assert len(p) == 20
                    key = (i, p[3])
                    latest[key] = p
                    if key in dropped:
                        held[key] = p
                        dropped.remove(key)
                        continue
                    if key in blocked:
                        continue
                if i and p[:1] == b"\xb8":
                    continue        # (an older host: the guest keeps the native grants this test retires; the
                                    # full-control edits across a handover: wz_fullctl_test.py)
                if i and p[:1] == b"e" and "grid" in blocked:
                    latest["grid"] = p
                    continue
                if i and p[:1] == b"j" and p[13] == 2:
                    latest["turn"] = p
                    if "turn" in blocked:
                        continue
                dst.device_rx(p, len(p))
            if compare:
                assert host.playing() and guest.playing() and bytes(audio[0]) == bytes(audio[1]), stamp

    def until(check, limit=16000):
        for _ in range(limit):
            if check():
                return
            pump()
        raise AssertionError((stamp, [(d.wh_state(), d.wh_mask(), d.wh_revision(), d.wh_ready(),
                                     d.replica_test_ready(), d.replica_test_live()) for d in (host, guest)],
                              list(latest)))

    def ready():
        return all(d.wh_ready() for d in (host, guest))

    def agreement(mask):
        until(lambda: ready() and host.wh_mask() == guest.wh_mask() == mask)
        assert host.wh_revision() == guest.wh_revision()
        for d in (host, guest):
            assert all(d.wh_owner(t) == (mask >> t & 1) for t in range(8))

    def layout(direction):
        host.device_open_session_row()
        select_row(host, b"LAYOUT")
        host.device_turn(K1, direction)

    until(guest.replica_test_clock)
    dropped.update(((1, HELLO), (0, STATE)))
    host.device_button(OK)
    guest.device_button(OK)
    agreement(15)
    assert not dropped
    assert not host.wh_start(8)
    before = host.wh_revision()
    host.device_button(HOME)
    guest.device_button(HOME)
    host.device_button(PLAY)
    until(lambda: host.playing() and guest.playing())
    pump(400)
    compare = True
    hashes = [host.device_track_hash(k) for k in range(8)]
    # Guest offers track 5. Receiving the offer must not move either panel.
    dropped.update(((1, OFFER), (0, ASSIGN), (1, SEEN)))
    assert guest.wh_start(4)
    until(lambda: host.wh_state() == IN)
    assert host.wh_track() == 4 and host.wh_mask() == guest.wh_mask() == 15
    assert host.wh_answer(1) and not host.wh_answer(1)
    pump(60)
    assert host.wh_mask() == guest.wh_mask() == 15
    agreement(31)
    assert not dropped and host.wh_revision() == before + 1
    assert guest.track() == 5 and host.wh_turn(0, 12) == 4
    assert hashes == [host.device_track_hash(k) for k in range(8)]
    for (i, _), p in held.items():
        (guest, host)[i].device_rx(p, len(p))
    pump(350)
    agreement(31)
    # Host returns track 5. Lose acceptance and the final confirmation.
    dropped.update(((1, YES), (0, STATE)))
    assert host.wh_start(4)
    until(lambda: guest.wh_state() == IN)
    assert guest.wh_answer(1)
    agreement(15)
    assert not dropped and host.wh_revision() == before + 2
    compare = False
    host.device_button(PLAY)
    until(lambda: not host.playing() and not guest.playing())
    print(lib.stem, "lost offer, acceptance, commit, acknowledgement and confirmation, exact PCM")

    # Presence is coalesced, transient and ignored on duplicate delivery.
    for param in (1, 2, 8):
        guest.wh_note(4, param)
    until(lambda: host.wh_other() == 4)
    assert host.wh_param() == 8
    focus = latest[1, FOCUS]
    pump(1200)
    host.device_rx(focus, 20)
    pump(800)
    assert host.wh_other() == -1 and host.wh_param() == 255
    # Simultaneous proposals use the host's transaction. Neither one auto-accepts.
    rev = host.wh_revision()
    assert guest.wh_start(1) and host.wh_start(6)
    until(lambda: guest.wh_state() == IN and guest.wh_track() == 6)
    assert host.wh_state() == OUT and not guest.wh_start(2)
    assert guest.wh_answer(0)
    agreement(15)
    assert host.wh_revision() == rev
    # A lost decline cannot resurrect the proposal on retry.
    assert guest.wh_start(3)
    until(lambda: host.wh_state() == IN)
    blocked.add((0, NO))
    assert host.wh_answer(0)
    pump(1000)
    assert host.wh_state() == IDLE
    assert not host.wh_answer(1)
    blocked.clear()
    until(ready, 21000)
    assert host.wh_revision() == rev
    # The guest's old grant must not apply, including after a return to them.
    guest.wh_local(6)
    blocked.add("turn")
    level = host.mixer_level(6)
    guest.device_turn(K2, -1)
    until(lambda: "turn" in latest)
    old_turn = latest["turn"]
    assert guest.wh_knobs()
    assert host.wh_start(6)
    until(lambda: guest.wh_state() == IN)
    assert guest.wh_answer(1)
    agreement(79)
    blocked.clear()
    assert not guest.wh_knobs() and guest.track() != 6
    assert host.wh_turn(3, 1) == 6 and guest.wh_turn(5, 1) == 7
    assert guest.wh_turn(7, -1) == 5
    host.device_rx(old_turn, len(old_turn))
    pump(100)
    assert host.mixer_level(6) == level
    assert guest.wh_start(6)
    until(lambda: host.wh_state() == IN)
    assert host.wh_answer(1)
    agreement(15)
    host.device_rx(old_turn, len(old_turn))
    pump(100)
    assert host.mixer_level(6) == level
    # Hold a valid grid write while the track moves twice, then deliver it.
    guest.wh_local(4)
    guest.device_panel()
    pump(430)
    gate = host.gate(4, 7)
    blocked.add("grid")
    guest.device_step(7)
    until(lambda: "grid" in latest)
    assert host.wh_start(4)
    until(lambda: guest.wh_state() == IN)
    assert guest.wh_answer(1)
    agreement(31)
    blocked.clear()
    assert host.wh_start(4)
    until(lambda: guest.wh_state() == IN)
    assert guest.wh_answer(1)
    agreement(15)
    host.device_rx(latest["grid"], len(latest["grid"]))
    pump(200)
    assert host.gate(4, 7) == gate
    # A PRESETS turn waiting for its grant cannot mutate a reassigned sound.
    guest.wh_local(4)
    blocked.add("turn")
    latest.pop("turn")
    before_preset = host.preset(4)
    guest.device_turn(PRESETS, 1)
    until(lambda: "turn" in latest)
    assert host.wh_start(4)
    until(lambda: guest.wh_state() == IN)
    assert guest.wh_answer(1)
    agreement(31)
    blocked.clear()
    assert not guest.wh_knobs() and host.preset(4) == before_preset
    # Layout changes invalidate old offers, even across a round trip.
    assert guest.wh_start(2)
    until(lambda: host.wh_state() == IN)
    old = latest[1, OFFER]
    layout(1)
    agreement(240)
    layout(-1)
    agreement(15)
    host.device_rx(old, len(old))
    assert host.wh_state() == IDLE
    layout(-1)
    until(lambda: host.device_split_base() == guest.device_split_base() == -1)
    assert not host.wh_start(0) and not guest.wh_start(0)
    assert all(d.wh_owner(t) for d in (host, guest) for t in range(8))
    layout(1)
    agreement(15)
    print(lib.stem, "presence expiry, conflict, timeout, delayed knob, preset, swap and Shared")

    # Restore only confirmed assignments after a physical link loss. Forget
    # partner activity and reject a pending offer from the prior epoch.
    assert host.wh_start(4)
    until(lambda: guest.wh_state() == IN)
    assert guest.wh_answer(1)
    agreement(31)
    assert guest.wh_start(2)
    until(lambda: host.wh_state() == IN)
    stale = latest[1, OFFER]
    guest.wh_note(5, 10)
    host.wh_note(2, 3)
    until(lambda: guest.wh_other() == 2)
    for d in (host, guest):
        d.device_link(0)
    pump(20)
    assert not host.mode() and not guest.mode()
    assert host.wh_other() == guest.wh_other() == -1
    for d in (host, guest):
        d.device_link(1)
    until(guest.replica_test_clock)
    if not host.mode():
        host.wh_open()
    if not guest.mode():
        guest.wh_open()
    agreement(31)
    host.device_rx(stale, len(stale))
    assert host.wh_state() == IDLE and not host.wh_answer(1)
    # A new session epoch must not enable edits before an ownership
    # snapshot, even past the legacy fallback interval.
    for d in (host, guest):
        d.device_link(0)
    pump(20)
    blocked.add((0, STATE))
    for d in (host, guest):
        d.device_link(1)
    until(guest.replica_test_clock)
    if not host.mode():
        host.wh_open()
    if not guest.mode():
        guest.wh_open()
    pump(2400)
    assert guest.wh_state() == SYNC and not guest.wh_start(1)
    blocked.clear()
    agreement(31)
    # Explicit Leave retires the guest's temporary assignment.
    host.wh_leave()
    guest.wh_leave()
    host.wh_open()
    guest.wh_open()
    agreement(15)
    # Crossing orders must not affect unrelated knob grants.
    guest.wh_local(5)
    blocked.add("turn")
    latest.pop("turn")
    if guest.panel_menu() == 4:
        guest.device_button(HOME)
    old_level = host.mixer_level(5)
    guest.device_turn(K2, -1)
    until(lambda: "turn" in latest)
    assert host.wh_start(4)
    until(lambda: guest.wh_state() == IN)
    assert guest.wh_answer(1)
    agreement(31)
    assert guest.wh_knobs()
    blocked.clear()
    until(lambda: host.mixer_level(5) == old_level - 1)
    # An accepted transfer hidden for longer than the offer expiry must
    # recover from the host snapshot, never from an abandoned local intent.
    blocked.add((0, ASSIGN))
    assert host.wh_start(4)
    until(lambda: guest.wh_state() == IN)
    assert guest.wh_answer(1)
    pump(18000)
    assert guest.wh_state() == IDLE and host.wh_state() == COMMIT
    assert host.wh_mask() == 15 and guest.wh_mask() == 31
    blocked.clear()
    agreement(15)
    print(lib.stem, "rejoin resumes the same peer's allocation, Leave clears it")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for wifi in (False, True):
            paired(root, build(root, wifi))

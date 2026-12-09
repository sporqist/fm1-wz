#!/usr/bin/env python3
"""Full control on the session guest (firmware/src/bt_edit.c), two Wi-Fi edition panel cores and a simulated link.

The guest edits on its normal pages: FX knobs, mute and solo, steps, locks and the song in SHARED, stopped and
playing; refusals in SPLIT; the same knob turned on both units at once (last writer at the host wins, both converge);
edits caught by a relink, a rejoin and a project load (dropped, no divergence). Each scenario ends with the same
digest on both units: every track's resting knobs and steps, the musical globals, solo, fill, the song and the lock
bank, as the replica reads them."""
import ctypes as C
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from session_pair import ALGO, BACK, ENV, HOME, K1, K2, OK, PLAY, device, take  # noqa: E402
from session_replica_test import choose, compile_pair, select_row  # noqa: E402

FAM_FX, FAM_SEQ = 3, 4
SC_TRACK, SC_GRID = 0, 2
P_COUNT_GUESS = 128
LIVE_KNOB, LIVE_SOLO = 8, 13
WE_EDIT, WE_ACK = 0xB8, 0xB9
WE_OK, WE_REFUSED, WE_CHANGED = 0, 1, 3
WH_IN = 2                                # bt_handover.c: a proposal waiting for this unit
TIMES = []


class Link:
    def __init__(self, folder, lib):
        self.h, self.g = self.units = [device(folder, lib, f"fullctl-{i}", follower=bool(i)) for i in range(2)]
        self.stamp = 24000000
        self.audio = [(C.c_int32 * 64)(), (C.c_int32 * 64)()]
        self.transit = []
        self.delay = 0
        self.connected = True
        self.drop = None          # a predicate (src, packet): lost on the way
        self.seen = []            # (src, packet) of tags in watch
        self.watch = ()
        choose(self.h, False)
        choose(self.g, True)
        self.h.replica_test_patch(47)
        self.g.replica_test_patch(22)

    def pump(self, blocks=1):
        for _ in range(blocks):
            self.stamp += 32 * 544
            for dev, pcm, offset in zip(self.units, self.audio, (0, 120000)):
                dev.replica_test_time(self.stamp, offset)
                dev.replica_test_render(pcm, 32)
                dev.replica_test_wire()
            for src, dst in ((self.h, self.g), (self.g, self.h)):
                p = take(src)
                if not p or not self.connected:
                    continue
                if p[0] in self.watch:
                    self.seen.append((src, p))
                if self.drop and self.drop(src, p):
                    continue
                self.transit.append((self.stamp + self.delay, dst, p))
            while self.transit and self.transit[0][0] <= self.stamp:
                _, dst, p = self.transit.pop(0)
                dst.device_rx(p, len(p))

    def until(self, check, label, limit=40000):
        for _ in range(limit):
            self.pump()
            if check():
                return
        h, g = self.units
        raise AssertionError((label, h.mode(), g.mode(), g.device_full_control(), g.device_pending(),
                              hex(h.device_digest()), hex(g.device_digest()),
                              [hex(h.device_part_hash(i) ^ g.device_part_hash(i)) for i in range(10)]))

    def converged(self, label):
        h, g = self.units
        self.until(lambda: not g.device_pending() and h.device_digest() == g.device_digest(), label)
        self.pump(200)                       # (and stays so)
        assert h.device_digest() == g.device_digest() and not g.device_pending(), label

    def join(self):
        h, g = self.units
        self.until(g.replica_test_clock, "clock")
        for dev in self.units:
            dev.device_open_session_row()
            dev.device_button(OK)
        self.until(lambda: h.replica_test_live() and g.replica_test_ready(), "replica")
        for dev in self.units:
            dev.device_button(HOME)
        self.until(g.device_full_control, "full control")


def knob_slot(dev, family, param):
    dev.device_full_page(family)
    for _ in range(12):
        for slot in range(4):
            if dev.device_page_slot(slot) == (SC_TRACK << 12 | param):
                return slot
        dev.device_turn(0, 1)                # SELECT: the family's next page
    raise AssertionError(("no page slot for", param))


def inject(link, packet):
    """A crafted EDIT at the host, repeated as a guest repeats it until the answer leaves (a busy link drops it)."""
    h = link.units[0]
    for i in range(60):
        if any(src is h and q[1] == packet[12] for src, q in link.seen):
            return
        if i % 3 == 0:
            h.device_rx(packet, len(packet))
        link.pump()
    raise AssertionError(("no answer", packet.hex()))


def fx_knob(link, track, delta, label):
    """The guest turns FILTER CUT on the FX page of its selected track: pending at once, then the host's."""
    h, g = link.units
    g.device_track_select(track)
    slot = knob_slot(g, FAM_FX, g.device_p_fcut())
    p = g.device_p_fcut()
    before = h.device_param(track, p)
    assert g.device_param(track, p) == before
    g.device_turn(3 + slot, delta)           # K1..K4
    shown = g.device_shown(track, p)
    assert shown != before and g.device_param(track, p) == before, (label, before, shown)
    assert g.device_pending() == 1
    start = link.stamp
    link.until(lambda: h.device_param(track, p) == shown, label)
    host_ms = (link.stamp - start) / 24000
    link.until(lambda: g.device_param(track, p) == shown, label)
    both_ms = (link.stamp - start) / 24000
    link.converged(label)
    TIMES.append((label, round(host_ms, 1), round(both_ms, 1)))
    return shown


def run(folder, lib):
    link = Link(folder, lib)
    h, g = link.units
    assert h.device_layout() == 0, "new settings start SHARED"
    link.join()
    results = []

    for playing in (False, True):
        state = "playing" if playing else "stopped"
        if playing and not h.playing():
            h.device_button(PLAY)
            link.until(lambda: h.playing() and g.playing(), "play")
        # FX: a track knob through the normal FX page
        fx_knob(link, 2, -3, f"{state} FX")
        # mute and solo, as the MUTE screen sets them
        p_mute = g.device_p_mute()
        g.device_mute(5)
        assert g.device_shown(5, p_mute) and not g.device_param(5, p_mute)
        link.until(lambda: h.device_param(5, p_mute) and g.device_param(5, p_mute), f"{state} mute")
        g.device_mute(5)
        g.device_solo_set(6, 2)
        assert g.device_solo_shown() & 64
        link.until(lambda: (h.device_solo() & 64) and (g.device_solo() & 64) and
                   not h.device_param(5, p_mute), f"{state} solo")
        g.device_solo_set(6, 2)
        link.converged(f"{state} mute/solo")
        # steps on the STEP grid: written at once on the guest, compare-and-set at the host
        g.device_track_select(1)
        g.device_full_page(FAM_SEQ)
        assert g.device_page_slot(0) >> 12 == SC_GRID, hex(g.device_page_slot(0))
        for step in (3, 7, 3):
            want = 1 - h.gate(1, step)
            g.device_step(step)
            assert g.gate(1, step) == want
            start = link.stamp
            link.until(lambda: h.gate(1, step) == want, f"{state} step {step}")
            TIMES.append((f"{state} step", round((link.stamp - start) / 24000, 1), 0.0))
        link.converged(f"{state} steps")
        # a lock, then its step's locks cleared
        p_fcut = g.device_p_fcut()
        g.device_lock_set(1, 3, p_fcut, 40)
        assert g.device_lock_shown(1, 3, p_fcut) == 40 and g.device_lock_held(1, 3, p_fcut) == -1000
        link.until(lambda: h.device_lock_held(1, 3, p_fcut) == g.device_lock_held(1, 3, p_fcut) == 40,
                   f"{state} lock")
        g.device_lock_clear(1, 3)
        link.until(lambda: h.device_lock_held(1, 3, p_fcut) == g.device_lock_held(1, 3, p_fcut) == -1000,
                   f"{state} lock clear")
        link.converged(f"{state} locks")
        # the same by hand on the guest's panel (hardware fullctl step 9): ENV (STEPS), FILTER 1/2, step 6 held, CUT
        # turned: a lock; OCT- tapped with the step held: cleared. (On a SEQ page a held step's K1 is its PROB.)
        g.device_button(HOME)
        g.device_track_select(1)
        slot = knob_slot(g, FAM_FX, p_fcut)
        g.device_button(ENV)                 # (off since the join: ws_guest_reset)
        g.device_step_hold(5, 1)
        g.device_turn(3 + slot, 3 if h.device_param(1, p_fcut) < 64 else -3)
        g.device_step_hold(5, 0)
        locked = g.device_lock_shown(1, 5, p_fcut)
        assert locked != -1000 and g.device_lock_held(1, 5, p_fcut) == -1000, (state, locked)
        link.until(lambda: h.device_lock_held(1, 5, p_fcut) == g.device_lock_held(1, 5, p_fcut) == locked,
                   f"{state} lock by hand")
        g.device_step_hold(5, 1)
        g.device_button(BACK)                # OCT- let go at once: this page's locks of the step
        g.device_step_hold(5, 0)
        link.until(lambda: h.device_lock_held(1, 5, p_fcut) == g.device_lock_held(1, 5, p_fcut) == -1000,
                   f"{state} lock by hand cleared")
        g.device_button(ENV)
        link.converged(f"{state} locks by hand")
        # a list of names at its end (hardware fullctl steps 3 and 4 turned FILTER TYPE, K1, past it): the guest's turn
        # clamps as on one unit, both units end on the same name, and a turn further past the end changes nothing
        p_ftype = g.device_p_ftype()
        g.device_button(HOME)
        g.device_track_select(2)
        tslot = knob_slot(g, FAM_FX, p_ftype)
        g.device_turn(3 + tslot, 5)
        link.until(lambda: h.device_param(2, p_ftype) == g.device_param(2, p_ftype) == 4, f"{state} TYPE to its end")
        link.converged(f"{state} TYPE end")
        g.device_turn(3 + tslot, 5)
        link.converged(f"{state} TYPE past its end")
        assert h.device_param(2, p_ftype) == g.device_param(2, p_ftype) == 4
        g.device_turn(3 + tslot, -5)
        link.until(lambda: h.device_param(2, p_ftype) == g.device_param(2, p_ftype) == 0, f"{state} TYPE back")
        link.converged(f"{state} TYPE back")
        g.device_button(HOME)
        results.append(state)

    # the song: rows added and set on the guest's SONG page (stopped: a playing song keeps its rows)
    h.device_button(PLAY)
    link.until(lambda: not h.playing() and not g.playing(), "stop")
    g.device_song_page()
    count = h.device_song_count()
    g.device_turn(K1, 16)                    # the + row
    g.device_turn(K2, 1)                     # a row at the end
    assert g.device_song_count() == count + 1
    link.until(lambda: h.device_song_count() == count + 1, "song row added")
    g.device_turn(K1, -16)
    g.device_turn(K2, 1)                     # row 1's slot
    link.until(lambda: h.device_song_row(0) == g.device_song_row(0), "song row set")
    link.converged("song")

    # the same knob turned on both units: the host's arrival order decides, both end equal
    p = g.device_p_fcut()
    g.device_track_select(2)
    h.device_track_select(2)
    slot = knob_slot(g, FAM_FX, p)
    assert knob_slot(h, FAM_FX, p) == slot
    for rounds in range(3):
        g.device_turn(3 + slot, 4)
        h.device_turn(3 + slot, -2)
        link.pump(3)
        g.device_turn(3 + slot, 1)
        h.device_turn(3 + slot, -1)
        link.converged(f"same knob {rounds}")
    final = h.device_param(2, p)
    assert g.device_param(2, p) == final
    link.delay = 8 * 24000                   # 8 ms each way (estimated Wi-Fi transit), still converges
    g.device_button(HOME)
    fx_knob(link, 4, -2, "FX with 8 ms transit")
    g.device_button(HOME)
    g.device_track_select(2)
    slot = knob_slot(g, FAM_FX, p)
    g.device_turn(3 + slot, 5)
    h.device_turn(3 + slot, -5)
    link.converged("same knob with transit")
    link.delay = 0

    # a lost EDIT and a lost ACK: the repeat gives the same answer once
    lost = {"edit": 1, "ack": 1}

    def lose(src, packet):
        kind = "edit" if packet[0] == WE_EDIT else "ack" if packet[0] == WE_ACK else None
        if kind and lost[kind]:
            lost[kind] -= 1
            return True
        return False

    link.drop = lose
    before = h.device_param(2, p)
    g.device_turn(3 + slot, -3 if before > 40 else 3)      # (away from either end of CUT)
    link.converged("lost edit and ack")
    assert h.device_param(2, p) == g.device_param(2, p) != before and not any(lost.values()), \
        (before, h.device_param(2, p), lost)
    link.drop = None

    # SPLIT: the guest's turns stay on its own tracks; an EDIT for a host track is refused at the host
    h.device_open_session_row()
    select_row(h, b"LAYOUT")
    h.device_turn(K1, 1)
    link.until(lambda: h.device_layout() == 1 and g.device_split_base() == 4 and g.device_full_control(), "split")
    key = g.device_live_key() & 0xFFFFFFFF
    serial = g.device_edit_serials(3)        # (in the host's window, never the guest's own)
    serials = [(serial + i - 1) % 255 + 1 for i in range(3)]
    rev = h.device_handover_rev() & 0xFFFF
    for (track, want), sn in zip(((1, WE_REFUSED), (5, WE_OK)), serials):
        packet = bytes([WE_EDIT, LIVE_KNOB, track, p]) + (60).to_bytes(4, "little") + key.to_bytes(4, "little")
        packet += bytes([sn]) + rev.to_bytes(2, "little") + bytes(5)
        link.watch = (WE_ACK,)
        link.seen = []
        inject(link, packet)
        answers = [q for src, q in link.seen if src is h and q[1] == sn]
        assert answers and answers[0][2] & 127 == want, (track, answers)
    link.watch = ()
    stale = bytes([WE_EDIT, LIVE_KNOB, 5, p]) + (61).to_bytes(4, "little") + key.to_bytes(4, "little")
    stale += bytes([serials[2]]) + ((rev + 1) & 0xFFFF).to_bytes(2, "little") + bytes(5)
    link.watch = (WE_ACK,)
    link.seen = []
    inject(link, stale)
    assert [q[2] & 127 for src, q in link.seen if src is h and q[1] == serials[2]] == [WE_CHANGED]
    link.watch = ()
    link.converged("split injected edits")      # (the accepted one reaches the guest by its survey)
    g.device_button(HOME)
    fx_knob(link, 5, 2, "split own track")
    link.converged("split")

    # a handover with the guest's edit unanswered: the boundary drops it, both units agree
    g.device_button(HOME)
    g.device_track_select(5)
    slot = knob_slot(g, FAM_FX, p)
    before = h.device_param(5, p)
    link.drop = lambda src, q: src is g and q[0] == WE_EDIT
    g.device_turn(3 + slot, -3 if before > 40 else 3)
    assert g.device_pending() == 1
    assert h.device_wh_start(5)                       # the host requests the guest's track 6
    link.until(lambda: g.device_wh_phase() == WH_IN, "request in")
    assert g.device_wh_answer(1)
    link.until(lambda: h.device_wh_mask() == g.device_wh_mask() == 0x2f, "handover")
    assert g.device_pending() == 0
    link.drop = None
    link.converged("handover drops the edit")
    assert h.device_param(5, p) == g.device_param(5, p) == before
    assert h.device_wh_start(5)                       # and back
    link.until(lambda: g.device_wh_phase() == WH_IN, "offer in")
    assert g.device_wh_answer(1)
    link.until(lambda: h.device_wh_mask() == g.device_wh_mask() == 0x0f, "returned")
    h.device_open_session_row()
    select_row(h, b"LAYOUT")
    h.device_turn(K1, -1)
    link.until(lambda: h.device_layout() == 0 and g.device_full_control(), "shared again")
    g.device_button(HOME)

    # edits the link never delivers, then a relink: dropped, the guest takes the host's state again
    g.device_track_select(3)
    slot = knob_slot(g, FAM_FX, p)
    host_value = h.device_param(3, p)
    link.connected = False
    g.device_turn(3 + slot, 6)
    g.device_full_page(FAM_SEQ)
    g.device_step(9)
    assert g.device_pending() == 2
    link.pump(200)
    g.device_link(0)
    link.pump(400)
    assert not g.device_pending()
    g.device_link(1)
    link.connected = True
    link.pump(300)
    g.device_open_session_row()
    g.device_button(OK)
    link.until(lambda: g.replica_test_ready(), "rejoin")
    g.device_button(HOME)
    link.until(g.device_full_control, "full control after rejoin")
    link.converged("relink")
    assert h.device_param(3, p) == host_value

    # an edit in flight when the host loads another project: answered CHANGED or dropped, no divergence
    assert h.device_shared_save_fixture(1, 31)
    link.converged("after fixture")
    link.delay = 30 * 24000
    g.device_turn(3 + knob_slot(g, FAM_FX, p), -4)
    link.pump(2)
    assert h.device_load_saved_slot(1)
    link.delay = 0
    link.converged("project load")
    results.append("conflicts and invalidation")
    return results


def main():
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        lib = compile_pair(folder, True)[0]
        done = run(folder, lib)
        print("ok  Guest full control (simulated): FX, mute, solo, steps, locks and song in SHARED "
              f"({', '.join(done)}); SPLIT refusals, a stale revision and a handover with an unanswered edit; the same knob on both units converges; "
              "lost EDIT and ACK; relink, rejoin and project load drop pending edits with equal digests")
        for label, host_ms, both_ms in TIMES:
            print(f"    {label}: host {host_ms} ms" + (f", guest engine {both_ms} ms" if both_ms else "") +
                  " (simulated, from the guest's turn or tap)")


if __name__ == "__main__":
    main()

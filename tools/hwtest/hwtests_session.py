# SPDX-License-Identifier: GPL-3.0-only
"""Tests of two linked units: guest full control (docs/experiments/remote-panel.md "Guest full control on the desk"), the
arpeggiator in a session and outside one, and the sync check.

How a result is read back. The remote panel only sends text for list pages; knob values, steps and locks are read through
the editor protocol on the same USB port (DUMP, STEPS_GET, LOCKS_GET), on both units, and compared with each other and
with their own baseline. A change is judged by what moved (indices and new values), not by absolute values, so a guest
whose editor shows another base project does not fail a test that is about propagation. All of these run on slot C
(slotc.py), which is restored afterwards.

The editor protocol in a session (editor.c ed_handle). A GUEST (ws.mode WS_EDIT) refuses every editor WRITE with rc 6 BUSY
"LEAVE SESSION": SET, SELECT (even SELECT with no argument, the query), PRESET_LOAD, STEPS_SET, LOCK_EDIT, CUE, SAVE,
RESTORE and the sample commands. A HOST (WS_SHARE) refuses only RESTORE and the sample commands. The READ commands (INFO,
DUMP, STEPS_GET, LOCKS_GET, BACKUP_*) work on both. So: the selected track is read with DUMP (its reply names the
track), never with SELECT; every SELECT is sent before the session starts (the host's may also be sent in it) and the
original selection is put back after the session is left; during a session only reads and panel gestures are used."""
import threading
import time

import audio
import edproto
from harness import Abort, Skip, wait_for
from hwtests import (CHORD, WHITE, audio_capture, both, changed, keys_off, keys_on, link, seq_is, start, stop, vec,
                   watch_both)


# page ids of the panel (pages.c PAGES, counted from 0; test_hwtest.py checks these against the table). With KEYS on, ARP opens
# the arpeggiator's pages; with KEYS off it opens GRIDS, whose MODE is a global knob (DUMP index 104).
ARP_PAGES = (38, 39)
GRIDS_PAGES = (31, 32)
# FX opens its family's pages in turn: FILTER 1/2 (7: TYPE CUT RESO ENV), FILTER 2/2, FX (DIST CHOR DLY REV), INSERT ...
# FILTER K1 is TYPE, a list of 5 names (no acceleration, and MOTION cannot lock it): the knob tests use K2, CUT (0..127,
# DUMP index 56, firmware core.h P_FCUT), a lockable knob with room to move both ways.
FILTER_PAGE = 7
CUT_KNOB, P_FCUT, CUT_MAX = "K2", 56, 127
# models whose notes are pitched, where an arp is audible as a melody (firmware dmodels.c enum: MEMB 21, FM 22, ACID 23,
# SMPL 14). The arpeggiator itself is a track setting (track_t.arp) that works on every model; only GATE and SLIDE are
# absent on models without a note length. Its settings are NOT in DUMP (editor.c: "the arp: not in DUMP's knobs").
PITCHED_MODELS = (23, 22, 21, 14)


def pick_arp_track(u):
    """the track to arpeggiate on: the first with a pitched model (ACID, FM, MEMB, SMPL), else the selected one. Returns
    (track, original selection, models). Selects it (editor SELECT: only when the unit is not a guest in a session)."""
    orig = u.selected_track()
    models = {k: u.dump(k)["model"] for k in range(8)}
    t = next((k for m in PITCHED_MODELS for k in range(8) if models[k] == m), orig)
    if t != orig:
        u.ed(edproto.SELECT, bytes([t]))
    return t, orig, models


def restore_selection(ctx, saved):
    """put the selections back; a unit still in a session (a guest refuses SELECT) leaves it first. Never raises."""
    for u, orig in saved:
        try:
            if u.selected_track() != orig:
                u.ed(edproto.SELECT, bytes([orig]))
        except Exception:
            try:
                import fm1_remote
                fm1_remote.leave_session(u)
                u.home()
                u.ed(edproto.SELECT, bytes([orig]))
            except Exception as e:
                ctx.info(selection_not_restored=u.role, error=f"{type(e).__name__}: {e}")


def open_arp_page(u, tries=4):
    """the ARP page 1/2 on screen, KEYS on: returns (ok, page). Measured on 1.4.0-pre (2026-12-09): ARP from any other page
    lands on GRIDS 1/2 (31) first; further ARP taps then go round the ARP pages (38, 39) when KEYS is on, or the GRIDS pages
    (31, 32) when it is off. SCL toggles KEYS. So: tap ARP until page 38; once both GRIDS pages came round, toggle KEYS once."""
    u.home()
    keys_on(u)
    page = None
    seen = set()
    toggled = False
    u.arp_trace = []
    for _ in range(tries * 2):
        u.tap("ARP", expect_change=False)
        time.sleep(0.4)
        sc = u.screen()
        page = sc.num("page", -1)
        u.arp_trace.append((page, sc.get("toast"), sc.get("linked")))
        if page == ARP_PAGES[0]:
            return True, page
        seen.add(page)
        if not toggled and set(GRIDS_PAGES) <= seen:
            u.tap("SCL", expect_change=False)               # KEYS was off after all
            time.sleep(0.3)
            toggled = True
            seen.clear()
    return False, page


def new_values(chg):
    return {i: v[1] for i, v in chg.items()}


def open_filter_page(u, tries=9):
    """FILTER 1/2 on screen (FX taps go round the FX family's pages): the page number reached"""
    page = u.screen().num("page", -1)
    for _ in range(tries):
        if page == FILTER_PAGE and not u.screen().num("home", 0):
            return page
        u.tap("FX", expect_change=False)
        time.sleep(0.15)
        page = u.screen().num("page", -1)
    return page


def knobs(u, t):
    """the track's resting knobs (DUMP knobs only: the globals hold device settings, e.g. CLOCK is LINK on a guest, so
    two linked units never have equal globals)"""
    return u.dump(t)["knobs"]


def clicks(u, knob, n):
    """n detents, one at a time, slower than the acceleration's ACC_GAP (80 ms): exactly n steps, so a turn is undone
    by the opposite count"""
    for _ in range(abs(n)):
        u.turn(knob, 1 if n > 0 else -1)
        time.sleep(0.09)


def away(v, lo=0, hi=CUT_MAX):
    """+1 or -1: the direction with more room from value v"""
    return 1 if v - lo < hi - v else -1


def read_row(u, route_rows, label):
    s = u.nav(route_rows)
    s = u.settle(timeout=3)
    i = s.find(label)
    v = next((r["value"] for r in s.rows if r["i"] == i), None) if i is not None else None
    u.home()
    return v


def poll_toast(u, needle, timeout, stop_ev=None):
    """the first toast containing needle seen on a unit within timeout seconds, else None"""
    end = time.time() + timeout
    while time.time() < end and not (stop_ev and stop_ev.is_set()):
        t = u.screen().toast
        if needle in t.upper():
            return t
        time.sleep(0.08)
    return None


def revert_taps(u, key, read, base, tries=3):
    """tap a step key until the steps read back as before (a step cycles through off, on, accent)"""
    for _ in range(tries):
        if read() == base:
            return True
        u.audible_tap(key, expect_change=False)
        time.sleep(0.5)
    return read() == base


def t_fullctl(ctx):
    if not (ctx.A and ctx.B):
        raise Skip("guest full control needs both units")
    host, guest = ctx.A, ctx.B
    ctx.step("0. before the session: the guest's selected track and baselines (editor commands are refused in a session)")
    pre = {u.role: (u.screen().linked, u.screen().lead) for u in (host, guest)}
    if any(v[0] for v in pre.values()):
        # a session this run did not create (the gate refuses it unless --units-free): SELECT below is refused in a
        # session (rc 6 LEAVE SESSION). Leaving it is the owner's call, so it needs --units-free; never otherwise.
        if not getattr(ctx.args, "units_free", False):
            raise Abort(f"HANDS-OFF: a session this run did not create is up {pre}; not leaving it. Nothing was changed. "
                        f"Run again with --units-free if the owner confirms the units are free")
        ctx.info(session_found=pre, left_under="--units-free")
        import fm1_remote
        for u in (host, guest):
            fm1_remote.leave_session(u)
    host.home()
    guest.home()
    saved = [(host, host.selected_track()), (guest, guest.selected_track())]
    t = saved[1][1]
    host.ed(edproto.SELECT, bytes([t]))                    # both panels on one track, so one knob is one knob
    ctx.info(track=t, host_was_on=saved[0][1], host_state=host.state(), guest_state=guest.state())
    try:
        ctx.step("1. pair: A hosts, B joins")
        if not link(ctx, host, guest, "fullctl"):
            raise Abort("no link; the rest of the checklist needs one")
        host.home()
        guest.home()
        # only reads from here (DUMP, STEPS_GET, LOCKS_GET, INFO): the guest's SELECT is refused
        ctx.check("1 both panels still on the track", guest.selected_track() == t and host.selected_track() == t,
                  limit="the joined guest and the host select the track chosen before the session",
                  guest=guest.selected_track(), host=host.selected_track(), track=t)
        _fullctl_session(ctx, host, guest, t)
    finally:
        restore_selection(ctx, saved)


def _fullctl_session(ctx, host, guest, t):
    ctx.step("2. layout")
    hv, gv = read_row(host, ["SESSION"], "LAYOUT"), read_row(guest, ["SESSION"], "LAYOUT")
    ctx.check("2 layout is SHARED on the host", hv == "SHARED",
              limit="SHARED (a unit with settings from before LAYOUT keeps SPLIT 1-4: turn K1 to SHARED once)",
              host=hv, guest=gv)

    def knob(name, actor, other, n):
        """actor turns FILTER CUT n clicks (away from its nearer end), then back. The first change seen is not the
        answer (a guest applies its own value at the host's ACK, a value behind while the next is in flight): both
        units are polled until each has moved and the two agree, and those settled values are compared."""
        page = open_filter_page(actor)
        ba, bo = vec(actor, t), vec(other, t)
        n = abs(n) * away(ba[P_FCUT])
        clicks(actor, CUT_KNOB, n)
        t0 = time.time()
        ca = co = None
        while time.time() - t0 < 4:
            ca, co = changed(ba, vec(actor, t)), changed(bo, vec(other, t))
            if ca and co and new_values(ca) == new_values(co):
                break
            time.sleep(0.08)
        secs = round(time.time() - t0, 2)
        want = ba[P_FCUT] + n
        ok = bool(ca and co) and new_values(ca) == new_values(co) == {P_FCUT: want}
        ctx.check(name, ok, limit=f"CUT (DUMP {P_FCUT}) {ba[P_FCUT]} -> {want} on both units, nothing else, within 4 s",
                  actor=new_values(ca or {}), other=new_values(co or {}), settle_s=secs, page=page, clicks=n)
        clicks(actor, CUT_KNOB, -n)
        back, _ = wait_for(lambda: (vec(actor, t) == ba and vec(other, t) == bo) or None, 4)
        ctx.check(name + ": undone on both", back is not None,
                  actor=new_values(changed(ba, vec(actor, t))), other=new_values(changed(bo, vec(other, t))))
        return ok

    ctx.step("3. FX, stopped: B turns FILTER CUT 5 clicks (FX K1 is TYPE, a 5-name list)")
    ctx.guarded("3 FX stopped", lambda: knob("3 FX stopped (B turns, A follows)", guest, host, 5))

    ctx.step("4. FX, playing: A plays, B turns FILTER CUT 5 clicks")
    up = start(ctx, host)
    wait_for(seq_is(guest, 1), 30)
    ctx.check("4 both run", up is not None and guest.screen().seq == 1, host_start_s=up)
    ctx.guarded("4 FX playing", lambda: knob("4 FX playing (B turns, A follows)", guest, host, 5))
    stop(host)
    wait_for(seq_is(guest, 0), 8)

    var = host.state()["var"]
    sig = lambda u: u.steps(var, t)["steps"]                # noqa: E731

    ctx.step("6. steps: B taps step 1 on SEQ")
    guest.tap("SEQ", expect_change=False)
    host.tap("SEQ", expect_change=False)
    bg, bh = sig(guest), sig(host)
    guest.audible_tap(WHITE[0], expect_change=False)
    end = time.time() + 4
    cg = ch = None
    while time.time() < end and not (cg and ch):
        cg, ch = changed(bg, sig(guest)) or cg, changed(bh, sig(host)) or ch
        time.sleep(0.1)
    ctx.check("6 step on both grids", bool(cg and ch) and new_values(cg) == new_values(ch),
              limit="the step changes the same way on both within 4 s", guest=new_values(cg or {}), host=new_values(ch or {}))
    ctx.check("6 step undone", revert_taps(guest, WHITE[0], lambda: sig(host), bh))

    ctx.step("7. the same step on both (A3), host first; up to 3 attempts")
    seen = []
    for k in range(3):
        stop_ev = threading.Event()
        poller = threading.Thread(target=lambda: seen.append(poll_toast(guest, "CHANGED ON HOST", 4, stop_ev)))
        poller.start()
        both(lambda: host.audible_tap("A3", expect_change=False),
             lambda: (time.sleep(0.02), guest.audible_tap("A3", expect_change=False)))
        poller.join()
        time.sleep(1.0)
        if seen[-1]:
            break
    agree, _ = wait_for(lambda: sig(host) == sig(guest) or None, 4)
    ctx.check("7 grids agree", agree is not None, limit="host and guest steps equal within 4 s")
    ctx.check("7 guest shows CHANGED ON HOST", any(seen), limit="seen at least once in 3 attempts (a refusal exists only "
              "when the host's change arrives first)", toasts=seen)
    revert_taps(host, "A3", lambda: sig(host), bh, tries=4)
    wait_for(lambda: sig(guest) == sig(host) or None, 3)

    ctx.step("8. the same knob on both: FILTER CUT +4 then -2 at once (a fast turn: accelerated)")
    pages = (open_filter_page(host), open_filter_page(guest))
    b0 = knobs(host, t)
    d = away(b0[P_FCUT])
    both(lambda: (host.turn(CUT_KNOB, 4 * d), host.turn(CUT_KNOB, -2 * d)),
         lambda: (guest.turn(CUT_KNOB, 4 * d), guest.turn(CUT_KNOB, -2 * d)))
    # the track's knobs, not DUMP's globals: those hold device settings (CLOCK is LINK on the guest)
    eq, secs = wait_for(lambda: knobs(host, t) == knobs(guest, t) or None, 5)
    now, gnow = knobs(host, t), knobs(guest, t)
    ctx.check("8 both end equal", eq is not None and now[P_FCUT] != b0[P_FCUT],
              limit=f"the track's knobs equal on both within 5 s, and CUT (DUMP {P_FCUT}) moved",
              changed=new_values(changed(b0, now)), differ={i: (a, b) for i, (a, b) in enumerate(zip(now, gnow)) if a != b},
              settle_s=secs, pages=pages)

    ctx.step("9. a parameter lock on B: ENV (STEPS), FILTER page, hold step 3, turn CUT; then cleared (OCT- with it held)")
    # A lock is a held step + a recordable knob on a page off the SEQ family, in ENV's STEPS mode (firmware ui.c
    # lock_page). On SEQ a held step's K1 is its PROB (step_edit), which is what this step did before. A guest's ENV
    # is off after joining (ws_guest_reset): one tap turns STEPS on, one more off.
    open_filter_page(guest)
    lh0 = host.locks(t)
    guest.tap("ENV", expect_change=False)
    try:
        cut = vec(guest, t)[P_FCUT]
        guest.audible_down(WHITE[2])
        time.sleep(0.3)
        guest.turn(CUT_KNOB, 3 * away(cut))
        time.sleep(0.2)
        guest.up(WHITE[2])
        ok, secs = wait_for(lambda: (guest.locks(t) == host.locks(t) and len(host.locks(t)) > len(lh0)) or None, 5)
        ctx.check("9 lock on both", ok is not None, limit="equal lock lists, one more than before, within 5 s",
                  before=len(lh0), host=len(host.locks(t)), guest=len(guest.locks(t)), settle_s=secs,
                  new=[e for e in host.locks(t) if e not in lh0])
        guest.audible_down(WHITE[2])
        time.sleep(0.3)
        guest.tap("OCT-", expect_change=False)              # let go before 600 ms: this page's locks of the step
        guest.up(WHITE[2])
        ok, secs = wait_for(lambda: (guest.locks(t) == host.locks(t) == lh0) or None, 5)
        ctx.check("9 lock cleared on both", ok is not None, limit="both lock lists as before within 5 s",
                  before=len(lh0), host=len(host.locks(t)), guest=len(guest.locks(t)), settle_s=secs)
    finally:
        guest.tap("ENV", expect_change=False)               # STEPS off

    ctx.step("12. refusal: TOOLS on B")
    guest.tap("SEQ", hold=0.6, expect_change=False)
    toast = poll_toast(guest, "TOOLS ON HOST", 3)
    ctx.check("12 TOOLS ON HOST UNIT", toast is not None, limit="toast within 3 s", toast=toast)
    guest.home()

    ctx.info(not_automated={
        "5 mute and solo": "the MUTE screen is not a list page; no text readback",
        "10 SONG rows": "the SONG page is not a list page; no readback",
        "11 PERFORM effect": "judged by ear, or by capturing both outputs (not done here)",
        "12 rename, CLEAR ALL": "gestures not scripted; TOOLS is",
        "13 SPLIT 1-4": "track selection by key is page dependent; LAYOUT row is read in step 2",
        "14 handover with edits in flight": "needs OVERVIEW request timing against a turn in flight",
        "15 link loss": "physical: carry B away or shield it for 3 s",
        "16 project load on A while B turns": "no loadable second project; needs hands on A"})
    for u in (host, guest):
        stop(u)


# ---- arpeggiator
def chord(u, secs):
    for k in CHORD:
        u.audible_down(k)
    time.sleep(secs)
    u.allup()


def arp_on(ctx, u, t, name):
    """ARP page 1/2 with KEYS on, K1 +1 (MODE OFF -> UP). The arp's settings are not in DUMP, so this is judged by the page
    that opened (ARP, not GRIDS) and by no DUMP knob having moved (on GRIDS K1 moves a global, DUMP index 104)."""
    ok, page = open_arp_page(u)
    ctx.check(f"{name}: the ARP page opened", ok, limit=f"panel page {ARP_PAGES[0]} (ARP 1/2) with KEYS on; "
              f"{GRIDS_PAGES[0]} is GRIDS (KEYS off)", page=page, track=t, trace=getattr(u, "arp_trace", None))
    if not ok:
        return False
    base = vec(u, t)
    u.turn("K1", 1)
    time.sleep(0.5)
    chg = changed(base, vec(u, t))
    ctx.check(f"{name}: K1 changed the arp, not a DUMP knob", not chg, limit="no DUMP knob moves (MODE is not in DUMP)",
              moved=chg, page=u.screen().num("page", -1))
    return True


def t_arp(ctx):
    cap = audio_capture(ctx, want=len(ctx.units)) if ctx.args.audio else None
    dev = {}
    saved = []
    try:
        ctx.step("before any session: an arp track on each unit (a pitched model if there is one)")
        tracks = {}
        for u in ctx.units:
            u.home()
            t, orig, models = pick_arp_track(u)
            saved.append((u, orig))
            tracks[u.role] = t
            ctx.info(unit=u.role, arp_track=t, was_on=orig, models=models)
        if cap and len(cap.indices) == 1:
            dev = {ctx.units[0].role: cap.indices[0]}
        elif cap:
            first = ctx.units[0]
            keys_on(first)
            try:
                m = audio.identify_devices(cap, lambda: chord(first, 1.5), drive_s=2.0)
                dev = {first.role: m["A"], ctx.units[1].role: m["B"]}
                ctx.info(audio_devices=dev, energy=m["energy"])
            except ValueError as e:
                ctx.info(audio="skipped", reason=str(e))
                cap = None
            keys_off(first)
        for u in ctx.units:
            ctx.step(f"{u.role}: the arpeggiator on its own, track {tracks[u.role]}")
            u.home()
            t = tracks[u.role]
            if not arp_on(ctx, u, t, u.role):
                keys_off(u)
                u.home()
                continue
            if cap and u.role in dev:
                t0 = cap.clock_ms()
                chord(u, 4.0)
                ons = cap.onsets_abs(dev[u.role], t0 + 300, t0 + 4300)
                reg = audio.regularity(ons)
                ctx.check(f"{u.role}: arp plays a steady pattern", reg.get("n", 0) >= 6 and (reg.get("cv") or 1) <= 0.2,
                          limit="at least 6 onsets in 4 s, interval variation (cv) <= 0.2", **reg)
            else:
                chord(u, 1.0)
            u.turn("K1", -1)                               # MODE back to OFF
            keys_off(u)
            u.home()
        if not (ctx.A and ctx.B):
            return
        host, guest = ctx.A, ctx.B
        t = tracks[host.role]
        ctx.step(f"in a session: both on track {t} first (SELECT is refused on a guest in a session), then A hosts, B joins")
        host.ed(edproto.SELECT, bytes([t]))
        guest.ed(edproto.SELECT, bytes([t]))
        if not link(ctx, host, guest, "arp"):
            raise Abort("no link")
        for u in (host, guest):
            u.home()
        ctx.info(on_track={"A": host.selected_track(), "B": guest.selected_track()}, track=t)   # reads only from here
        for player, other in ((guest, host), (host, guest)):
            ctx.step(f"{player.role}'s arp on track {t}")
            if player is guest:
                # keyboard play belongs to the host in a session: the guest's KEYS is refused with a toast (firmware
                # behaviour, measured 2026-12-09), so its ARP opens GRIDS. The refusal is what is checked here.
                player.home()
                keys_on(player)
                time.sleep(0.3)
                toast = player.screen().get("toast")
                ctx.check(f"session: {player.role} (guest): KEYS refused", toast == "KEYS PLAY ON HOST",
                          limit="toast KEYS PLAY ON HOST", toast=toast)
                keys_off(player)
                player.home()
                continue
            if not arp_on(ctx, player, t, f"session: {player.role}"):
                keys_off(player)
                player.home()
                continue
            if cap and len(dev) == 2:
                t0 = cap.clock_ms()
                chord(player, 4.0)
                t1 = t0 + 4300
                a = cap.onsets_abs(dev[player.role], t0 + 300, t1)
                b = cap.onsets_abs(dev[other.role], t0 + 300, t1)
                st = audio.offset_stats(audio.pair_onsets(a, b))
                ctx.check(f"session: {player.role}'s chord sounds the same on both",
                          st.get("n", 0) >= 6 and abs(st.get("median_ms", 1e9)) <= ctx.args.max_offset_ms
                          and st.get("jitter_p95_ms", 1e9) <= ctx.args.max_jitter_ms,
                          limit=f"6+ matched onsets, |median| <= {ctx.args.max_offset_ms} ms, jitter p95 <= "
                                f"{ctx.args.max_jitter_ms} ms", onsets_player=len(a), onsets_other=len(b), **st)
            else:
                chord(player, 1.0)
            player.turn("K1", -1)
            keys_off(player)
            player.home()
        ctx.info(not_automated={"arp MODE value": "the arp's settings are not in DUMP and the ARP page is not a list page; "
                                "judged by the page opened and, with USB audio, by the onsets",
                                "arp pattern pitch and accent": "onset times only; pitches are not analysed",
                                "LATCH, ACCNT, SLIDE, RATE": "settings travel as the same knob mechanism; not each exercised",
                                "lost chord repaired by the refresh": "needs a lossy link (the simulated test covers it)"})
    finally:
        if cap:
            cap.stop()
        for u in ctx.units:
            try:
                u.allup()
                keys_off(u)
            except Exception:
                pass
        restore_selection(ctx, saved)


# ---- sync
def ensure_pattern(ctx, u, t):
    """some steps to hear: when none of the 8 tracks has two steps on, steps 1, 5, 9, 13 of track t (undone by the slot C restore)"""
    var = u.state()["var"]
    for k in range(8):
        if len(u.steps(var, k)["on"]) >= 2:
            return k, False
    u.ed(edproto.SELECT, bytes([t]))
    u.tap("SEQ", expect_change=False)
    for k in (0, 4, 8, 12):
        u.audible_tap(WHITE[k], expect_change=False)
        time.sleep(0.3)
    on = u.steps(var, t)["on"]
    if len(on) < 2:
        raise Abort(f"could not make a pattern on track {t} (steps on: {on})")
    u.home()
    return t, True


def t_sync(ctx):
    if not (ctx.A and ctx.B):
        raise Skip("the sync check needs both units")
    host, guest = ctx.A, ctx.B
    cap = audio_capture(ctx, want=2)
    secs = ctx.args.sync_seconds
    dev = {}
    try:
        trk, made = ensure_pattern(ctx, host, host.selected_track())
        ctx.info(pattern_track=trk, steps_added=made)
        if cap:
            ctx.step("which capture device is which: 0.8 s of silence, then A alone plays 3 s")
            host.home()
            try:
                def drive():
                    up = start(ctx, host)                    # (the transport starts here, after the silent baseline)
                    ctx.info(identify_start_s=up)
                    time.sleep(3.0)
                m = audio.identify_devices(cap, drive, quiet_s=0.8, drive_s=4.5)
                dev = {"A": m["A"], "B": m["B"]}
                ctx.info(audio_devices=dev, energy=m["energy"], levels=m["detail"])
            except ValueError as e:
                ctx.info(audio="skipped", reason=str(e))
                cap = None
            stop(host)
        if not link(ctx, host, guest, "sync"):
            raise Abort("no link")
        host.home()
        guest.home()
        up = start(ctx, host)
        gv, gs = wait_for(seq_is(guest, 1), 30)
        ctx.check("sync: both run", up is not None and gv is not None, host_start_s=up, guest_follow_s=gs if gv else None)
        t_from = cap.clock_ms() + 10000 if cap else None          # the first 10 s: the guest is still settling in
        ctx.step(f"running {secs} s")
        time.sleep(secs)
        t_to = cap.clock_ms() if cap else None
        s_h, s_g = host.screen(), guest.screen()
        ctx.check("sync: both still run", s_h.seq == 1 and s_g.seq == 1, host=s_h.seq, guest=s_g.seq, lead=s_g.lead)
        stop(host)
        wait_for(seq_is(guest, 0), 8)
        if cap and len(dev) == 2:
            a = cap.onsets_abs(dev["A"], t_from, t_to)
            b = cap.onsets_abs(dev["B"], t_from, t_to)
            pairs = audio.pair_onsets(a, b, window_ms=100.0)
            st = audio.offset_stats(pairs)
            # what the detector saw in the window, so a zero count says whether the capture was silent or just quiet
            seen = {r: cap.window_stats(dev[r], t_from, t_to) for r in ("A", "B")}
            ctx.check("sync: onsets found on both outputs", len(a) >= 8 and len(b) >= 8, limit=f">= 8 onsets each (the detector's "
                      f"floor is a peak of {audio.MIN_PEAK} on the 16-bit scale and 4 x the noise floor)",
                      onsets_A=len(a), onsets_B=len(b), envelope_A=seen["A"], envelope_B=seen["B"])
            ctx.check("sync: onsets match", len(pairs) >= 0.8 * max(1, len(a)), limit=">= 80 % of A's onsets have a partner "
                      "within 100 ms", matched=len(pairs), of=len(a))
            ctx.check("sync: offset", st.get("n", 0) >= 3 and abs(st.get("median_ms", 1e9)) <= ctx.args.max_offset_ms
                      and st.get("jitter_p95_ms", 1e9) <= ctx.args.max_jitter_ms and abs(st.get("drift_ppm", 1e9)) <= ctx.args.max_drift_ppm,
                      limit=f"|median| <= {ctx.args.max_offset_ms} ms (two USB capture clocks: good to ~one buffer), jitter p95 <= "
                            f"{ctx.args.max_jitter_ms} ms, |drift| <= {ctx.args.max_drift_ppm} ppm", **st)
        else:
            ctx.info(audio_sync="not measured: no audio capture (pip install sounddevice, two FM-1 USB audio inputs)")
    finally:
        if cap:
            cap.stop()

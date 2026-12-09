# SPDX-License-Identifier: GPL-3.0-only
"""Tests of two linked units: guest full control (docs/experiments/remote-panel.md "Guest full control on the desk"), the
arpeggiator in a session and outside one, and the sync check.

How a result is read back. The remote panel only sends text for list pages; knob values, steps and locks are read through
the editor protocol on the same USB port (DUMP, STEPS_GET, LOCKS_GET), on both units, and compared with each other and
with their own baseline. A change is judged by what moved (indices and new values), not by absolute values, so a guest
whose editor shows another base project does not fail a test that is about propagation. All of these run on slot C
(slotc.py), which is restored afterwards."""
import threading
import time

import audio
import edproto
from harness import Abort, Skip, wait_for
from hwtests import (CHORD, WHITE, audio_capture, both, changed, keys_off, keys_on, link, seq_is, start, stop, vec,
                   watch_both)


def new_values(chg):
    return {i: v[1] for i, v in chg.items()}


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
    ctx.step("1. pair: A hosts, B joins")
    if not link(ctx, host, guest, "fullctl"):
        raise Abort("no link; the rest of the checklist needs one")
    host.home()
    guest.home()
    t = guest.selected_track()
    host.ed(edproto.SELECT, bytes([t]))                    # both panels on one track, so one knob is one knob
    ctx.info(track=t, host_state=host.state(), guest_state=guest.state())

    ctx.step("2. layout")
    hv, gv = read_row(host, ["SESSION"], "LAYOUT"), read_row(guest, ["SESSION"], "LAYOUT")
    ctx.check("2 layout is SHARED on the host", hv == "SHARED",
              limit="SHARED (a unit with settings from before LAYOUT keeps SPLIT 1-4: turn K1 to SHARED once)",
              host=hv, guest=gv)

    def knob(name, actor, other, gesture, undo):
        ba, bo = vec(actor, t), vec(other, t)
        gesture()
        ca, co, sa, so = watch_both(actor, other, t, ba, bo)
        ok = bool(ca and co) and new_values(ca) == new_values(co)
        ctx.check(name, ok, limit="the same knobs move to the same values on both units within 4 s",
                  actor=new_values(ca or {}), other=new_values(co or {}), actor_s=sa, other_s=so)
        undo()
        back, _ = wait_for(lambda: (vec(actor, t) == ba and vec(other, t) == bo) or None, 4)
        ctx.check(name + ": undone on both", back is not None)
        return ok

    ctx.step("3. FX, stopped: B turns K1 +5")
    guest.tap("FX", expect_change=False)
    ctx.guarded("3 FX stopped", lambda: knob("3 FX stopped (B turns, A follows)", guest, host,
                                             lambda: guest.turn("K1", 5), lambda: guest.turn("K1", -5)))

    ctx.step("4. FX, playing: A plays, B turns K1 -5")
    up = start(ctx, host)
    wait_for(seq_is(guest, 1), 30)
    ctx.check("4 both run", up is not None and guest.screen().seq == 1, host_start_s=up)
    ctx.guarded("4 FX playing", lambda: knob("4 FX playing (B turns, A follows)", guest, host,
                                             lambda: guest.turn("K1", -5), lambda: guest.turn("K1", 5)))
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

    ctx.step("8. the same knob on both: K1 +4 then -2 at once")
    host.tap("FX", expect_change=False)
    guest.tap("FX", expect_change=False)
    b0 = vec(host, t)
    both(lambda: (host.turn("K1", 4), host.turn("K1", -2)), lambda: (guest.turn("K1", 4), guest.turn("K1", -2)))
    eq, secs = wait_for(lambda: vec(host, t) == vec(guest, t) or None, 5)
    now = vec(host, t)
    ctx.check("8 both end equal", eq is not None and now != b0, limit="equal on both within 5 s, and moved",
              changed=new_values(changed(b0, now)), settle_s=secs)

    ctx.step("9. a parameter lock on B: hold step 3, turn K1")
    guest.tap("SEQ", expect_change=False)
    lg0, lh0 = guest.locks(t), host.locks(t)
    guest.audible_down(WHITE[2])
    time.sleep(0.3)
    guest.turn("K1", 3)
    guest.up(WHITE[2])
    ok, secs = wait_for(lambda: (guest.locks(t) == host.locks(t) and len(host.locks(t)) > len(lh0)) or None, 5)
    ctx.check("9 lock on both", ok is not None, limit="equal lock lists, one more than before, within 5 s",
              before=len(lh0), host=len(host.locks(t)), guest=len(guest.locks(t)), settle_s=secs)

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
def arp_mode_on(ctx, u, t, name):
    """KEYS on, ARP page, K1 +1 (MODE OFF -> UP); the knob that moved, from DUMP"""
    keys_on(u)
    u.tap("ARP", expect_change=False)
    b = vec(u, t)
    u.turn("K1", 1)
    time.sleep(0.5)
    chg = changed(b, vec(u, t))
    ctx.check(f"{name}: MODE knob moved by one", len(chg) == 1 and list(chg.values())[0][1] - list(chg.values())[0][0] == 1,
              limit="exactly one knob, +1", moved=chg)
    return b, chg


def arp_mode_off(ctx, u, t, base, name):
    u.turn("K1", -1)
    ok, _ = wait_for(lambda: vec(u, t) == base or None, 3)
    ctx.check(f"{name}: MODE back to OFF", ok is not None)


def chord(u, secs):
    for k in CHORD:
        u.audible_down(k)
    time.sleep(secs)
    u.allup()


def t_arp(ctx):
    cap = audio_capture(ctx, want=len(ctx.units)) if ctx.args.audio else None
    dev = {}
    try:
        if cap and len(cap.indices) == 1:
            dev = {ctx.units[0].role: cap.indices[0]}
        elif cap:
            first = ctx.units[0]
            keys_on(first)
            try:
                m = audio.identify_devices(cap, lambda: (first.audible_down("C4"), time.sleep(1.0), first.allup()))
                dev = {first.role: m["A"], ctx.units[1].role: m["B"]}
                ctx.info(audio_devices=dev, energy=m["energy"])
            except ValueError as e:
                ctx.info(audio="skipped", reason=str(e))
                cap = None
            keys_off(first)
        for u in ctx.units:
            ctx.step(f"{u.role}: the arpeggiator on its own")
            u.home()
            t = u.selected_track()
            base, chg = arp_mode_on(ctx, u, t, u.role)
            if cap and u.role in dev:
                t0 = cap.clock_ms()
                chord(u, 4.0)
                ons = cap.onsets_abs(dev[u.role], t0 + 300, t0 + 4300)
                reg = audio.regularity(ons)
                ctx.check(f"{u.role}: arp plays a steady pattern", reg.get("n", 0) >= 6 and (reg.get("cv") or 1) <= 0.2,
                          limit="at least 6 onsets in 4 s, interval variation (cv) <= 0.2", **reg)
            else:
                chord(u, 1.0)
            arp_mode_off(ctx, u, t, base, u.role)
            keys_off(u)
            u.home()
        if not (ctx.A and ctx.B):
            return
        host, guest = ctx.A, ctx.B
        ctx.step("in a session: A hosts, B joins")
        if not link(ctx, host, guest, "arp"):
            raise Abort("no link")
        for u in (host, guest):
            u.home()
        for player, other in ((guest, host), (host, guest)):
            t = player.selected_track()
            ctx.step(f"{player.role}'s arp on track {t}")
            ba, bo = vec(player, t), vec(other, t)
            keys_on(player)
            player.tap("ARP", expect_change=False)
            player.turn("K1", 1)
            ca, co, sa, so = watch_both(player, other, t, ba, bo)
            ctx.check(f"session: {player.role}'s MODE reaches {other.role}", bool(ca and co) and new_values(ca) == new_values(co),
                      limit="same knob, same value on both within 4 s", player=new_values(ca or {}), other=new_values(co or {}),
                      player_s=sa, other_s=so)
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
            ok, _ = wait_for(lambda: (vec(player, t) == ba and vec(other, t) == bo) or None, 4)
            ctx.check(f"session: {player.role}'s MODE back to OFF on both", ok is not None)
            keys_off(player)
            player.home()
        ctx.info(not_automated={"arp pattern pitch and accent": "onset times only; pitches are not analysed",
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
            ctx.step("which capture device is which: A alone plays 1.5 s")
            start(ctx, host)
            try:
                m = audio.identify_devices(cap, lambda: time.sleep(1.5), quiet_s=0.0, drive_s=1.6)
                dev = {"A": m["A"], "B": m["B"]}
                ctx.info(audio_devices=dev, energy=m["energy"])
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
            ctx.check("sync: onsets found on both outputs", len(a) >= 8 and len(b) >= 8, limit=">= 8 onsets each",
                      onsets_A=len(a), onsets_B=len(b))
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

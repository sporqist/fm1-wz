# SPDX-License-Identifier: GPL-3.0-only
"""The hardware tests (docs/HWTEST.md). Each takes a Ctx (harness.py): units by role, the log, check(). The silence guard,
the slot C backup and the cleanup are done by hwtest.run_test() around them, so a test body only has to do its job.

Every audible action goes through Unit.audible_tap() / audible_down(): PLAY, note keys, chords. Navigation and knob turns on a
stopped unit use plain tap() / turn()."""
import threading
import time

import audio
import edproto
import fm1_remote
import silence
import units as U
from harness import Abort, Skip, wait_for

WHITE = ("F3", "G3", "A3", "B3", "C4", "D4", "E4", "F4", "G4", "A4", "B4", "C5", "D5", "E5", "F5", "G5")   # steps 1..16
CHORD = ("C4", "E4", "G4")


# ---- helpers
def seq_is(u, want):
    return lambda: u.screen().seq == want or None


def start(ctx, u, timeout=4.0):
    """PLAY on a unit that is verified silent; seconds until it runs, None if it did not"""
    u.home()
    u.audible_tap("PLAY", expect_change=False)
    v, secs = wait_for(seq_is(u, 1), timeout)
    return secs if v else None


def stop(u, timeout=5.0):
    """seconds until stopped (PLAY pressed if it runs and this run started it: Unit.tap refuses otherwise), None if it still runs"""
    if not u.screen().seq:
        return 0.0
    u.tap("PLAY", expect_change=False)
    v, secs = wait_for(seq_is(u, 0), timeout)
    return secs if v else None


def link(ctx, host, guest, tag=""):
    """pair host and guest as pairtest does; a check with the measured times"""
    ctx.claim_session(host, guest)               # refuses a session this run did not create; marks the one it creates
    out = fm1_remote.pair_once(host, guest, ctx.log.recorder())
    ok = out["outcome"] == "linked" and out.get("digits_match", True)
    ctx.check(f"pair {host.role}->{guest.role} {tag}".strip(), ok, limit="linked within 90 s, digits equal",
              outcome=out["outcome"], times=out["times"], digits=out.get("sas"), toasts=out.get("toasts"))
    return ok


def vec(u, track):
    d = u.dump(track)
    return d["knobs"] + d["globals"]


def changed(a, b):
    return {i: (x, y) for i, (x, y) in enumerate(zip(a, b)) if x != y}


def watch_both(ua, ub, track, base_a, base_b, timeout=4.0, interval=0.08):
    """poll both units' DUMP of a track until each differs from its baseline: (chg_a, chg_b, secs_a, secs_b)"""
    t0 = time.time()
    ca = cb = None
    sa = sb = None
    while time.time() - t0 < timeout and not (ca and cb):
        if not ca:
            ca = changed(base_a, vec(ua, track)) or None
            sa = round(time.time() - t0, 2) if ca else None
        if not cb:
            cb = changed(base_b, vec(ub, track)) or None
            sb = round(time.time() - t0, 2) if cb else None
        time.sleep(interval)
    return ca, cb, sa, sb


def both(fa, fb):
    """run two callables at once (the same-moment tests); the exceptions come back"""
    res = {}

    def run(k, f):
        try:
            res[k] = f()
        except Exception as e:
            res[k] = e
    ts = [threading.Thread(target=run, args=(k, f)) for k, f in (("a", fa), ("b", fb))]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    return res["a"], res["b"]


def keys_on(u):
    u.tap("ENV", expect_change=False)          # ENV turns KEYS off, SCL on (manual 05-playing): a known state
    u.tap("SCL", expect_change=False)


def keys_off(u):
    u.tap("ENV", expect_change=False)


def audio_capture(ctx, want=2):
    """a running Capture of the FM-1 USB audio inputs, or None (with the reason logged) when audio checks cannot run"""
    try:
        dev = [int(x) for x in ctx.args.audio_devices.split(",")] if ctx.args.audio_devices else None
        if dev is None:
            found = audio.find_devices("fm-1", getattr(ctx.args, "audio_api", None))
            dev = [d[0] for d in found]
            ctx.info(audio_devices=[d[:3] for d in found])
        if len(dev) != want:
            ctx.info(audio="skipped", reason=f"{len(dev)} FM-1 capture devices found, {want} needed "
                                              f"(--audio-devices I,J to choose, --audio-api WASAPI)")
            return None
        cap = audio.Capture(dev)
        cap.start()
        time.sleep(0.8)
        if len(cap.t_first) < len(dev):
            cap.stop()
            ctx.info(audio="skipped", reason="a capture stream delivered no data")
            return None
        return cap
    except audio.AudioUnavailable as e:
        ctx.info(audio="skipped", reason=str(e))
        return None


# ---- preflight
def t_preflight(ctx):
    ctx.step("units and ports")
    for u in ctx.units:
        ctx.info(unit=u.role, in_port=u.pp.in_name, in_index=u.pp.in_index, out_port=u.pp.out_name, out_index=u.pp.out_index,
                 radio=u.ident["mac"], flash_id=u.ident.get("flash_id"), serial=u.ident.get("serial"), how=u.ident["how"], firmware=u.ident["firmware"], pcount=u.ident["info"]["pcount"],
                 boots=u.ident["boots"], uptime_ms=u.ident["uptime_ms"])
    ctx.check("units found", len(ctx.units) == 2, limit="2 (A and B)", found=sorted(u.role for u in ctx.units))
    ctx.check("ports paired by measurement (handshake, then INFO)", all(u.pp.info["magic"] == "HORTATOR" for u in ctx.units),
              pairs={u.role: [u.pp.in_name, u.pp.out_name] for u in ctx.units})
    ctx.step("firmware compatibility")
    if len(ctx.units) == 2:
        c = U.compat(ctx.units, ctx.args.expect_firmware, ctx.args.expect_pcount)
        ctx.check("both units on one firmware", c["ok"], problems=c["problems"], info=c["info"],
                  repo_pcount=c["repo_pcount"], note=c["note"])
    letter = (getattr(ctx.args, "scratch_slot", None) or ("C" if getattr(ctx.args, "discard_c_edits", False) else None))
    ctx.step(f"scratch slot {letter} (read only here)" if letter else "scratch slot: none given, not checked")
    for u in ([] if not letter else ctx.units):
        lst = u.backup_list()
        ent = [lst[o] for o in edproto.objs_of_slot("ABCD".index(letter))]
        st = u.state()
        ctx.check(f"{u.role}: slot {letter} present and not unsaved", ent[0].present and not (ent[0].flags & 1),
                  limit=f"{letter} holds a project, no unsaved changes", hashes=[e.crc for e in ent], present=ent[0].present, size=ent[0].size,
                  flags=edproto.backup_flags(ent[0].flags), dirty=st["dirty"], loaded=st["slot"], noflash=st["noflash"])
    ctx.step("silence guard (done before this test body; recorded)")
    ctx.check("silence guard", all(u.silent_ok for u in ctx.units), units=[u.role for u in ctx.units])


# ---- pairing
def t_pair(ctx):
    if not (ctx.A and ctx.B):
        raise Skip("pairing needs both units")
    n, results = ctx.args.runs, []
    for host, guest in [(ctx.A, ctx.B)] * n + [(ctx.B, ctx.A)] * n:
        ok = link(ctx, host, guest, f"run {len(results) + 1}")
        s_h, s_g = host.screen(), guest.screen()
        ctx.check(f"link state {host.role}->{guest.role} run {len(results) + 1}",
                  ok and s_h.linked and s_g.linked and s_g.num("fml") == 1,
                  limit="linked=1 on both, fml=1 on the guest", host=[s_h.linked, s_h.num("fml")],
                  guest=[s_g.linked, s_g.num("fml")], guest_mode=s_g.get("mode"))
        results.append(ok)
    ctx.check("all pairings linked", all(results), runs=len(results), linked=sum(results))


# ---- transport
def t_transport(ctx):
    for u in ctx.units:
        ctx.step(f"{u.role}: PLAY / STOP alone, 3 times")
        fm1_remote.leave_session(u)
        u.home()
        for k in range(3):
            up = start(ctx, u)
            time.sleep(2.0)
            still = u.screen().seq
            down = stop(u)
            ctx.check(f"{u.role} PLAY/STOP {k + 1}", up is not None and still == 1 and down is not None,
                      limit="runs within 4 s, still runs after 2 s, stops within 5 s", start_s=up, running_after_2s=still,
                      stop_s=down)
    if not (ctx.A and ctx.B):
        return
    for host, guest in ((ctx.A, ctx.B), (ctx.B, ctx.A)):
        tag = f"{host.role} hosts"
        ctx.step(f"{tag}: pair, PLAY on the host, STOP on the host, PLAY and STOP on the guest")
        if not link(ctx, host, guest, tag):
            continue
        host.home()
        guest.home()
        up = start(ctx, host)
        gv, gs = wait_for(seq_is(guest, 1), 30.0)
        time.sleep(3)
        both_run = host.screen().seq and guest.screen().seq
        ctx.check(f"{tag}: guest follows PLAY", up is not None and gv is not None and both_run,
                  limit="host runs in 4 s, guest within 30 s (joins on a bar), both still run after 3 s",
                  host_start_s=up, guest_follow_s=gs if gv else None)
        t0 = time.time()
        host.tap("PLAY", expect_change=False)
        hv, hs = wait_for(seq_is(host, 0), 5)
        gv2, gs2 = wait_for(seq_is(guest, 0), 8)
        ctx.check(f"{tag}: STOP on the host stops both", hv is not None and gv2 is not None,
                  limit="host 5 s, guest 8 s", host_s=hs if hv else None, guest_s=gs2 if gv2 else None)
        # the guest's own PLAY: measured, and it must leave the units in agreement
        guest.audible_tap("PLAY", expect_change=False)
        time.sleep(6)
        hs_, gs_ = host.screen(), guest.screen()
        ctx.check(f"{tag}: PLAY on the guest leaves the units in agreement", bool(hs_.seq) == bool(gs_.seq),
                  limit="both run or neither", host_seq=hs_.seq, guest_seq=gs_.seq, host_toast=hs_.toast,
                  guest_toast=gs_.toast)
        started = bool(hs_.seq)
        if started:
            guest.tap("PLAY", expect_change=False)
            time.sleep(4)
            hs_, gs_ = host.screen(), guest.screen()
            ctx.check(f"{tag}: STOP on the guest", not hs_.seq and not gs_.seq,
                      limit="both stopped within 4 s", host_seq=hs_.seq, guest_seq=gs_.seq, guest_toast=gs_.toast)
        ctx.info(guest_play_starts_session=started)
        for u in (host, guest):
            stop(u)
        ctx.check(f"{tag}: both stopped at the end", not host.screen().seq and not guest.screen().seq)


# ---- soak
def sample(u):
    s, d = u.screen(), u.diag()
    r = d.get("reset", {})
    return {"t": round(time.time(), 1), "now": d["now"], "linked": s.linked, "fml": s.num("fml"), "seq": s.seq, "play": s.play,
            "lead": s.lead, "role": d["role"], "connected": d["connected"], "rx": d["rx"], "rx_err": d["rx_err"],
            "tx_err": d["tx_err"], "tx_fail": d["tx_fail"], "unseal_fail": d["unseal_fail"], "rx_overflow": d["rx_overflow"],
            "boots": r.get("boots"), "cpu_count": r.get("cpu_count"), "wdt_boot": r.get("wdt_boot"),
            "bt_fault": r.get("bt_fault")}


def t_soak(ctx):
    if not (ctx.A and ctx.B):
        raise Skip("the soak needs both units")
    host, guest = ctx.A, ctx.B
    minutes, every = ctx.args.minutes, ctx.args.interval
    if not link(ctx, host, guest, "soak"):
        raise Abort("could not link for the soak")
    host.home()
    guest.home()
    up = start(ctx, host)
    ctx.check("soak: host runs", up is not None, start_s=up)
    time.sleep(3)
    first = {u.role: sample(u) for u in (host, guest)}
    last = dict(first)
    n = {"samples": 0, "host_playing": 0, "guest_playing": 0, "guest_after_30s": 0, "guest_playing_after_30s": 0}
    events = {"reboots": [], "link_drops": [], "read_errors": 0}
    was_linked = True
    t_start = time.time()
    end = t_start + minutes * 60
    ctx.step(f"soaking {minutes} min, a sample of both units every {every:g} s")
    while time.time() < end:
        t_loop = time.time()
        cur = {}
        for u in (host, guest):
            try:
                cur[u.role] = sample(u)
                ctx.log.write("sample", unit=u.role, **cur[u.role])
            except Exception as e:
                events["read_errors"] += 1
                ctx.log.write("sample_error", unit=u.role, error=f"{type(e).__name__}: {e}")
        for role, c in cur.items():
            p = last[role]
            if c["now"] < p["now"] or (c["boots"] and p["boots"] and c["boots"] > p["boots"]) or \
                    (c["cpu_count"] is not None and p["cpu_count"] is not None and c["cpu_count"] > p["cpu_count"]):
                events["reboots"].append({"unit": role, "at_s": round(time.time() - t_start, 1), "prev": p, "now": c})
                ctx.log.write("event", what="restart", unit=role, prev=p, now=c)
                ctx.step(f"{role} RESTARTED (uptime {p['now']} -> {c['now']} ms)")
                u = ctx.rig.units[role]
                u.silent_ok = False
        if len(cur) == 2:
            n["samples"] += 1
            n["host_playing"] += cur[host.role]["seq"] == 1
            n["guest_playing"] += cur[guest.role]["seq"] == 1
            linked = all(c["linked"] and c["fml"] for c in cur.values())
            if time.time() - t_start > 30:
                n["guest_after_30s"] += 1
                n["guest_playing_after_30s"] += cur[guest.role]["seq"] == 1
            if was_linked and not linked:
                events["link_drops"].append({"at_s": round(time.time() - t_start, 1)})
                ctx.step("LINK DROPPED")
            was_linked = linked
            last.update(cur)
        if events["reboots"] and events["read_errors"] >= 3:
            break                                                  # a unit that went away is the finding; end it
        time.sleep(max(0.0, every - (time.time() - t_loop)))
    delta = {r: {k: last[r][k] - first[r][k] for k in ("rx", "rx_err", "tx_err", "tx_fail", "unseal_fail", "rx_overflow")}
             for r in last}
    ctx.info(counter_deltas=delta, events=events)
    ctx.check("soak: no restart", not events["reboots"], limit="0 restarts (uptime, boots, crash record)",
              restarts=events["reboots"])
    ctx.check("soak: link never dropped", not events["link_drops"], limit="0 drops", drops=events["link_drops"])
    ctx.check("soak: host played throughout", n["samples"] and n["host_playing"] >= 0.99 * n["samples"],
              limit=">= 99 % of samples", playing=n["host_playing"], samples=n["samples"])
    ctx.check("soak: guest played after the first 30 s", n["guest_after_30s"] and
              n["guest_playing_after_30s"] >= 0.95 * n["guest_after_30s"], limit=">= 95 % of samples",
              playing=n["guest_playing_after_30s"], samples=n["guest_after_30s"])
    ctx.check("soak: no read errors", events["read_errors"] == 0, limit=0, errors=events["read_errors"])
    if events["reboots"]:
        recheck_after_restart(ctx)
    else:
        for u in (host, guest):
            stop(u)
        ctx.check("soak: both stopped at the end", not host.screen().seq and not guest.screen().seq)


def recheck_after_restart(ctx):
    """a unit restarted: find the units again, stop them and run the silence guard again (a reinstall or a crash can
    bring back other settings). The test is already failed; this leaves things quiet and records what came back."""
    try:
        ctx.rig = U.reopen_rig(ctx.rig)
    except SystemExit as e:
        ctx.check("units came back after the restart", False, error=str(e))
        return
    for u in ctx.units:
        u.stop_if_playing()
    try:
        recs = silence.guard(ctx.units, fix=False, log=ctx.log.say)
        ctx.check("silence guard after the restart", True, records=recs)
    except silence.Unsilent as e:
        ctx.check("silence guard after the restart", False, error=str(e))


# ---- headphones
def t_phones(ctx):
    seconds = ctx.args.seconds
    done = 0
    for u in ctx.units:
        ctx.step(f"{u.role}: HEADPHONES")
        s = u.nav(["HEADPHONES"])
        s = u.settle(timeout=3)
        live = silence.phones_verdict(s)["live"]
        if not live:
            if s.find("CONNECT") is None:
                ctx.check(f"{u.role}: a saved headset", False, limit="a headset saved on the unit (CONNECT row)",
                          title=s.title, rows=s.labels())
                continue
            u.press_row("CONNECT")
            end, last = time.time() + 45, ""
            while time.time() < end:
                s = u.screen()
                if s.num("stream") or s.status.upper() == "CAN YOU HEAR IT?":
                    break
                time.sleep(0.5)
            if s.status.upper() == "CAN YOU HEAR IT?":
                u.press_row("DONE")
            ctx.check(f"{u.role}: headset connected", bool(u.screen().num("stream")), limit="stream=1 within 45 s",
                      status=u.screen().status)
        # connected now: the volume goes to 0 again before anything plays (the silence guard, second time)
        try:
            silence.ensure_silent(u, log=ctx.log.say)
        except silence.Unsilent as e:
            raise Abort(str(e))
        u.home()
        start(ctx, u)
        log = fm1_remote.Logger([u], ctx.log.recorder(), interval=1.0)
        log.start()
        ctx.step(f"{u.role}: streaming at volume 0 for {seconds} s")
        time.sleep(seconds)
        log.stop()
        stop(u)
        summ = fm1_remote.phones_summary(log.samples[u.name])
        summ["verdict"] = fm1_remote.verdict(summ)
        if "error" in summ:
            ctx.check(f"{u.role}: phones stream", False, **summ)
            continue
        act = summ["streaming_samples"] / max(1, summ["samples"])
        ok = act >= 0.9 and not summ["drops"] and not summ["full"] and not summ["dma_late"] and not summ.get("splices", 0)
        ctx.check(f"{u.role}: phones stream clean", ok, limit="streaming >= 90 % of samples; drops, full, dma_late, splices 0",
                  streaming_fraction=round(act, 2), **{k: summ.get(k) for k in
                  ("seconds", "drops", "full", "dma_late", "splices", "pull_ms_max", "render_load_pct_max", "rssi_min",
                   "verdict")})
        done += 1
    if not done:
        raise Skip("no unit with a saved headset that connected")

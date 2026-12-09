#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Unattended hardware tests for two FM-1s running WZ_LINK_DIAG=1 builds (docs/HWTEST.md).

  python tools/hwtest/run.py discover                 which port is which unit; firmware, radio address, roles
  python tools/hwtest/run.py preflight                discovery + firmware compatibility + silence guard + slot C
  python tools/hwtest/run.py pair [--runs 3]          pairing, both role orders
  python tools/hwtest/run.py transport                PLAY / STOP from each unit, alone and in a session
  python tools/hwtest/run.py fullctl                  guest full control, the checklist steps a script can judge
  python tools/hwtest/run.py arp                      the arpeggiator alone and in a session
  python tools/hwtest/run.py sync [--sync-seconds 60] both units' USB audio against each other
  python tools/hwtest/run.py soak [--minutes 15]      a session left running, both units sampled every 5 s
  python tools/hwtest/run.py phones [--seconds 300]   the headphone stream at volume 0 (needs a saved headset)
  python tools/hwtest/run.py soak-vec [--phase-minutes 60]   CPU exceptions per hour: idle, backup loop, linked, linked + loop (reads only)
  python tools/hwtest/run.py overnight [--rounds 1]   all of them in turn, each in its own process
  python tools/hwtest/run.py stop                     stop every unit that answers, keys up (no roles needed; stops ANYTHING playing)
  python tools/hwtest/run.py seed-c --scratch-slot X --from A   copy a project into an EMPTY scratch slot (never overwrites)

Every command takes --dry-run: print the plan and exit; no MIDI port is listed or opened. Logs are JSON lines in --log-dir
(default hwtest-logs/<time>/). Exit codes: 0 pass, 1 a check failed, 2 skipped or could not start, 130 interrupted.
Hands off: before anything is sent that changes a unit, a read-only gate (handsoff.py) refuses the whole run when a unit is playing,
in a session this run did not create, streaming to a headset or shows panel activity. --units-free (owner confirmed) lets the
test leave a stale session; a playing unit is refused regardless. The test only ever stops playback and leaves sessions it started.
Silence: every test starts with the guard (silence.py): AUDIO OUTPUT must read DIGITAL ONLY, a connected headset goes to
volume 0, or the test aborts having played nothing. --fix-route sets the route (the one setting this tool ever changes)."""
import argparse
import json
import os
import signal
import subprocess
import sys
import time
import traceback
from collections import namedtuple
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))

import harness  # noqa: E402
import silence  # noqa: E402
import slotc  # noqa: E402
import hwtests  # noqa: E402
import hwtests_session  # noqa: E402
import soak_vec  # noqa: E402
import units as U  # noqa: E402

Spec = namedtuple("Spec", "name summary proves minutes needs buds edits steps fn")

SPECS = [
    Spec("preflight", "ports, identity, firmware, silence guard, slot C", "the rig is what the other tests assume",
         lambda a: 1.0, "1", False, False,
         ["pair every FM-1 input with the output that answers it (the update handshake, then an editor INFO)",
          "HANDS-OFF GATE, read only: refuse the run if a unit is playing, in a session, streaming to a headset or in use",
          "identify each unit: INFO firmware, diagnostics record, radio address (HOST page for a moment if the radio is down)",
          "assign roles A and B from the roles file by flash id, serial and radio address (never by port name, never the leftover)",
          "compare the two units' INFO fields and diagnostics layout (same firmware, RP_VERSION 4 builds)",
          "silence guard on each unit (AUDIO OUTPUT DIGITAL ONLY, headset volume 0)",
          "read slot C's backup listing and the units' unsaved flags"], hwtests.t_preflight),
    Spec("pair", "pairing, A hosts then B hosts", "the guided pairing links in both role orders, digits equal",
         lambda a: 1.5 * a.runs, "2", False, False,
         ["for each of --runs, A hosts / B joins, then B hosts / A joins (as fm1_remote pairtest does):",
          "  leave any session, HOST on one, JOIN on the other, pick the host by name, compare the six digits, approve",
          "  wait for linked=1 on both and fml=1 on the guest; record the times and the digits"], hwtests.t_pair),
    Spec("transport", "PLAY and STOP from both units", "PLAY/STOP works alone and across a session",
         lambda a: 6.0, "1", False, False,
         ["silence guard", "each unit alone, 3 times: PLAY, still running after 2 s, PLAY (stop); times measured",
          "A hosts, B joins: PLAY on A; B follows within 30 s; STOP on A stops both",
          "PLAY on B (the guest): both units end in agreement; STOP on B if it started",
          "B hosts, A joins: the same", "both stopped at the end"], hwtests.t_transport),
    Spec("fullctl", "guest full control, scriptable steps of the 16-step desk list",
         "the guest's panel edits reach the host and come back identical (knobs, steps, locks), refusals show",
         lambda a: 7.0, "2", False, True,
         ["back up slot C, cue it on both", "1 pair (A hosts, B joins); 2 LAYOUT row reads SHARED on the host",
          "3 FX stopped: B turns K1 +5; the same knobs move to the same values on A (DUMP on both); undo",
          "4 FX playing: A plays, B turns K1 -5; same check; stop",
          "6 step 1 tapped on B appears on A (STEPS_GET on both); undo",
          "7 the same step on both (A3), host first, up to 3 attempts: grids agree; B shows CHANGED ON HOST",
          "8 both turn K1 +4 -2 at once: both end equal",
          "9 B holds step 3 and turns K1: the lock exists, equal, on both (LOCKS_GET)",
          "12 B holds SEQ for TOOLS: toast TOOLS ON HOST UNIT",
          "restore slot C; not scripted: 5 10 11 13 14 15 16 (see docs/HWTEST.md)"], hwtests_session.t_fullctl),
    Spec("arp", "the arpeggiator alone and in a session", "ARP settings travel through a session; chords sound alike on both",
         lambda a: 6.0, "1", False, True,
         ["back up slot C, cue it", "before any session: each unit selects a track with a pitched model (original kept)",
          "each unit alone: KEYS on, ARP opens panel page 38 (not GRIDS, 31), K1 +1 (MODE UP; not in DUMP: no DUMP knob moves)",
          "  with USB audio capture: hold C4 E4 G4 for 4 s; at least 6 onsets, steady (interval cv <= 0.2); MODE back to OFF",
          "A hosts, B joins (both already on that track: SELECT is refused on a guest): B's ARP page opens, B's chord sounds",
          "  on both outputs within the offset and jitter limits; MODE back to OFF; then the same with A's arp",
          "restore the selections and slot C"], hwtests_session.t_arp),
    Spec("sync", "both units' audio against each other", "a session's two renders line up in time and do not drift",
         lambda a: 3.0 + a.sync_seconds / 60.0, "2", False, True,
         ["back up slot C, cue it; make a 4-step pattern if no track has two steps (undone by the restore)",
          "0.8 s of silence, then A alone plays 3 s; the capture device that rises over its silent baseline (DC removed) is A's",
          "pair, A PLAY, wait for B to follow, capture --sync-seconds s of both",
          "onsets of both outputs after the first 10 s: matched, median offset, jitter p95, drift ppm against the limits",
          "stop both; restore slot C"], hwtests_session.t_sync),
    Spec("soak", "a session left running", "no restart, no link drop, both keep playing over --minutes",
         lambda a: a.minutes + 1.5, "2", False, False,
         ["pair, A PLAY", "every --interval s: both units' screen state and diagnostics counters (JSON line `sample`)",
          "events: restart (uptime goes back, boots or crash count up), link drop; after a restart the units are found again "
          "and the silence guard runs again",
          "checks: 0 restarts, 0 link drops, host playing >= 99 %, guest >= 95 % after 30 s; counter deltas logged",
          "stop both"], hwtests.t_soak),
    Spec("phones", "the headphone stream at volume 0", "the BT stream runs clean (no splices, no late DMA) for --seconds",
         lambda a: (a.seconds + 90) / 60.0 * 2, "1", True, False,
         ["silence guard (route)", "HEADPHONES: CONNECT the saved headset, DONE at 'can you hear it'",
          "silence guard again (now the headset is live: volume to 0/127, read back)", "PLAY, log the phones section every second",
          "counters: drops, full, dma_late, splices; stream active >= 90 % of samples", "stop; next unit"], hwtests.t_phones),
]
SPECS.append(Spec("soak-vec", "CPU exceptions per hour, four loads", "how often the vector fault happens idle, under the backup loop, "
                  "linked, and linked with the loop (docs/experiments/vecfault.md)", soak_vec.minutes, "2", False, False,
                  ["phases (--phases) idle, backup, linked, linked-backup, --phase-minutes each, both units at once; a sample "
                   "(screen + diagnostics) of each unit every --interval s",
                   "before each unlinked phase: the hands-off gate again (read only)",
                   "backup phases: BACKUP_LIST then one BACKUP_GET (CRC-32 checked) per unit in turn, all the time (reads only)",
                   "linked phases: A hosts, B joins (this run's session); nothing is played",
                   "a restart: logged with its symbolized record (fm1_crash, with the vector-fault record); units found again, "
                   "silence guard again, the session again in a linked phase",
                   "a phase ends early at --max-crashes (3); a unit found playing or streaming to a headset ends the run",
                   "end: the four slots' CRC-32s as before; exceptions per hour per phase and unit with the 95 % upper bound"],
                  soak_vec.t_soak_vec))
BY_NAME = {s.name: s for s in SPECS}
OVERNIGHT = ["preflight", "pair", "transport", "fullctl", "arp", "sync", "soak"]


def add_common(p):
    g = p.add_argument_group("common")
    g.add_argument("--log-dir", default=None, help="default hwtest-logs/<time>")
    g.add_argument("--dry-run", action="store_true", help="print the plan; touch no MIDI port")
    g.add_argument("--roles", help="roles file (default tools/hwtest/roles.json, else roles.example.json)")
    g.add_argument("--a-mac", help="radio address of unit A (overrides the roles file)")
    g.add_argument("--b-mac", help="radio address of unit B")
    g.add_argument("--a-flash-id", help="flash JEDEC id of unit A, 6 hex digits (856014); overrides the roles file")
    g.add_argument("--b-flash-id", help="flash JEDEC id of unit B (B36014)")
    g.add_argument("--units-free", action="store_true", dest="units_free",
                   help="the owner confirmed the units are free: the test may leave a stale session and ignores panel activity. "
                        "A unit that is playing or streaming to a headset is refused regardless")
    g.add_argument("--fix-route", action="store_true", help="set AUDIO OUTPUT > ROUTE to DIGITAL ONLY if it is not")
    g.add_argument("--sound-ok", action="store_true", help="the owner wants to hear: leave the route and the headset volume as set (daytime only)")
    g.add_argument("--expect-firmware", help="e.g. 1.4.0; a unit reporting another version fails the compatibility check")
    g.add_argument("--expect-pcount", type=int, help="the knob count INFO must report (differs before and after the arp merge)")
    g.add_argument("--scratch-slot", choices=list("ABCD"), type=str.upper,
                   help="the project slot the tests may overwrite (backed up first, restored after; the other three are never written "
                        "and their hashes are checked). REQUIRED by every test that writes a slot and by seed-c; there is no default")
    g.add_argument("--discard-scratch-edits", action="store_true", dest="discard_scratch_edits",
                   help="the scratch slot with unsaved changes: drop them instead of aborting")
    g.add_argument("--discard-c-edits", action="store_true", dest="discard_c_edits",
                   help="alias of --discard-scratch-edits that also means --scratch-slot C")
    a = p.add_argument_group("per test")
    a.add_argument("--runs", type=int, default=3, help="pair: runs per role order")
    a.add_argument("--minutes", type=float, default=15.0, help="soak length")
    a.add_argument("--interval", type=float, default=5.0, help="soak sampling interval, s")
    a.add_argument("--seconds", type=int, default=300, help="phones: streaming time per unit")
    a.add_argument("--phases", default=None, help="soak-vec: comma list of idle,backup,linked,linked-backup (default all four, "
                   "unlinked ones first)")
    a.add_argument("--phase-minutes", type=float, default=60.0, dest="phase_minutes", help="soak-vec: minutes per phase")
    a.add_argument("--max-crashes", type=int, default=3, dest="max_crashes", help="soak-vec: end a phase at this many restarts")
    a.add_argument("--sync-seconds", type=int, default=60, dest="sync_seconds")
    a.add_argument("--no-audio", action="store_false", dest="audio", help="arp: no USB audio capture")
    a.add_argument("--audio-devices", help="capture device indices I,J (default: the FM-1 inputs found)")
    a.add_argument("--audio-api", help="host API of the capture devices: WASAPI, WDM-KS or MME (default: the API with most "
                   "FM-1 inputs, MME on Windows)")
    a.add_argument("--max-offset-ms", type=float, default=40.0, dest="max_offset_ms")
    a.add_argument("--max-jitter-ms", type=float, default=10.0, dest="max_jitter_ms")
    a.add_argument("--max-drift-ppm", type=float, default=100.0, dest="max_drift_ppm")


def parser():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ["discover", "stop", "seed-c", "overnight"] + [s.name for s in SPECS]:
        p = sub.add_parser(name)
        add_common(p)
        if name == "seed-c":
            p.add_argument("--from", dest="src", required=True, choices=list("ABCD"), type=str.upper,
                           help="copy this slot (any slot but the scratch slot) into the empty scratch slot")
        if name == "overnight":
            p.add_argument("--rounds", type=int, default=1)
            p.add_argument("--with-phones", action="store_true", help="add the headphone test (buds connected, saved)")
    return ap


def log_dir(args):
    d = Path(args.log_dir) if args.log_dir else Path("hwtest-logs") / time.strftime("%Y%m%d-%H%M%S")
    d.mkdir(parents=True, exist_ok=True)
    return d


# ---- dry run
def plan(spec, args, out=print):
    out(f"== {spec.name}: {spec.summary}")
    out(f"   proves: {spec.proves}")
    out(f"   about {spec.minutes(args):.0f} min; needs {'both units' if spec.needs == '2' else 'one unit (two run both)'}"
        f"{'; a saved headset' if spec.buds else ''}; "
        f"{'edits the --scratch-slot (backed up, restored; the other slots checked)' if spec.edits else 'edits nothing'}")
    for i, s in enumerate(spec.steps, 1):
        out(f"   {i:>2}. {s}")


def dry_run(args):
    out = print
    out("DRY RUN: no MIDI port is listed or opened; nothing is sent.")
    if args.cmd in BY_NAME:
        plan(BY_NAME[args.cmd], args)
    elif args.cmd == "overnight":
        total = 0.0
        for r in range(args.rounds):
            out(f"-- round {r + 1}")
            for n in OVERNIGHT + (["phones"] if args.with_phones else []):
                plan(BY_NAME[n], args)
                total += BY_NAME[n].minutes(args)
        out(f"\nabout {total:.0f} min in all; each test's cleanup stops only what it started, the hands-off gate and the silence guard runs at the "
            f"start of every test")
    elif args.cmd == "discover":
        out("discover: every input/output whose name looks like an FM-1 is paired by sending the update handshake; each unit is "
            "identified (product, flash id, serial, firmware, radio address; its HOST page is opened for a moment only when the "
            "radio address reads zero and nothing else says which unit it is) and mapped to A or B by the roles file")
    elif args.cmd == "stop":
        out("stop: PLAY is pressed on any unit that runs, keys are released; no roles, no guard (stopping is silent)")
    elif args.cmd == "seed-c":
        out(f"seed-c: copy slot {args.src}'s project into the scratch slot on each unit where it is empty; never overwrites")
    out("hands-off gate before anything is sent that changes a unit: read-only; refused when a unit is playing, in a session, "
        "streaming to a headset or shows panel activity (--units-free: owner confirmed, overrides session and panel only)")
    out("silence guard before any PLAY, note or chord: AUDIO OUTPUT ROUTE = DIGITAL ONLY with ANALOGUE OFF, headset volume 0")
    return 0


# ---- running one test
def run_test(spec, args):
    d = log_dir(args)
    log = harness.Log(d / f"{spec.name}-{time.strftime('%H%M%S')}.jsonl", spec.name)
    harness.install_signals()
    outcome, ctx, rig, detail = "aborted", None, None, ""
    try:
        try:
            scratch = slotc.require_scratch(args, spec.edits)     # before any port is opened: no default slot
        except (slotc.ScratchError, ValueError) as e:
            detail = f"SCRATCH SLOT: {e}"
            raise harness.Abort(detail)
        try:
            rig = U.open_rig(args, log.recorder(), log=log.say)
        except SystemExit as e:
            detail = str(e)
            raise harness.Abort(detail)
        ctx = harness.Ctx(spec.name, args, rig, log)
        log.write("start", args={k: v for k, v in vars(args).items()}, roles={r: str(i) for r, i in rig.roles.table.items()} if hasattr(rig.roles, "table") else rig.roles,
                  units={u.role: {"in": u.pp.in_name, "out": u.pp.out_name, "radio": u.ident.get("mac"),
                                  "firmware": u.ident.get("firmware")} for u in rig.all()})
        units = ctx.units
        if spec.needs == "2" and len(units) < 2:
            raise harness.Skip(f"{spec.name} needs both units; found {[u.role for u in units]}")
        if not units:
            raise harness.Abort("no unit")
        if len(units) == 2 and spec.name != "preflight":
            c = U.compat(units, args.expect_firmware, args.expect_pcount)
            ctx.check("both units on one firmware", c["ok"], problems=c["problems"], info=c["info"], note=c["note"])
            if not c["ok"]:
                raise harness.Abort("units are not on one firmware: " + "; ".join(c["problems"]))
        ctx.step("silence guard")
        try:
            recs = silence.guard(units, fix=args.fix_route, log=log.say)
        except silence.Unsilent as e:
            log.write("silence", ok=False, error=str(e))
            raise harness.Abort(f"SILENCE GUARD: {e}")
        log.write("silence", ok=True, records=recs)
        if spec.edits:
            for u in units:
                sc = slotc.ScratchSlot(u, d, log.say, args.discard_scratch_edits or args.discard_c_edits, scratch)
                ctx.slotcs.append(sc)                      # before prepare(): the cleanup restores whatever was done
                try:
                    log.write("scratch_slot", unit=u.role, **sc.prepare())
                except slotc.ScratchError as e:
                    raise harness.Abort(f"SCRATCH SLOT: {e}")
        spec.fn(ctx)
        outcome = "fail" if ctx.failed else "pass"
    except harness.Skip as e:
        outcome, detail = "skipped", str(e)
    except harness.Abort as e:
        outcome, detail = "aborted", str(e)
    except KeyboardInterrupt as e:
        outcome, detail = "interrupted", str(e) or "Ctrl+C"
    except Exception as e:
        outcome, detail = "fail", f"{type(e).__name__}: {e}"
        if ctx:
            ctx.check("test body raised", False, error=detail, trace=traceback.format_exc(limit=6))
        else:
            log.write("error", error=detail)
    finally:
        cleanup_rec = None
        try:
            if ctx:
                cleanup_rec = harness.cleanup(ctx)
        except BaseException as e:                         # a second Ctrl+C during the cleanup must not leave it half done
            log.write("cleanup_error", error=f"{type(e).__name__}: {e}")
        final_rig = ctx.rig if ctx else rig
        if final_rig:
            final_rig.close()
        if ctx and outcome != "interrupted":               # ports closed: a unit that restarted or went silent gets its
            harness.crash_check(ctx, cleanup_rec, detail)  # symbolized crash record in its FAIL line (tools/fm1_crash.py)
            if ctx.failed and outcome == "pass":
                outcome = "fail"
        res = harness.summarize(ctx, outcome) if ctx else {"pass": None, "outcome": outcome, "checks": 0, "failed": [],
                                                            "seconds": 0}
        res["detail"] = detail
        log.write("result", **res)
        log.say(f"RESULT {spec.name}: {outcome.upper()}"
                + (f" ({len(res['failed'])} of {res['checks']} checks failed: {res['failed']})" if res["failed"] else
                   f" ({res['checks']} checks)") + (f"  {detail}" if detail else "") + f"  log {log.path}")
        log.close()
    return harness.EXIT[outcome]


def cmd_discover(args):
    log = harness.Log(log_dir(args) / "discover.jsonl", "discover")
    try:
        rig = U.open_rig(args, log.recorder(), log=log.say)
    except SystemExit as e:
        log.say(str(e))
        return 2
    try:
        for u in rig.all():
            row = {"role": u.role, "in": [u.pp.in_index, u.pp.in_name], "out": [u.pp.out_index, u.pp.out_name],
                   "radio": u.ident["mac"], "flash_id": u.ident.get("flash_id"), "serial": u.ident.get("serial"), "how": u.ident["how"], "firmware": u.ident["firmware"],
                   "pcount": u.ident["info"]["pcount"], "caps": hex(u.ident["info"]["caps"]), "boots": u.ident["boots"]}
            log.write("unit", **row)
            print(json.dumps(row))
        if len(rig.all()) == 2:
            c = U.compat(rig.all(), args.expect_firmware, args.expect_pcount)
            log.write("compat", **c)
            print(json.dumps(c, indent=1))
            return 0 if c["ok"] else 1
        return 0
    finally:
        rig.close()
        log.close()


def cmd_stop(args):
    log = harness.Log(log_dir(args) / "stop.jsonl", "stop")
    rig = U.open_any(log.recorder(), log=log.say)
    bad = 0
    try:
        for u in rig.all():
            try:
                s = u.stop_if_playing(force=True)               # the user asked: this stops whatever plays
                u.allup()
                u.home()
                log.write("stopped", unit=u.name, seq=s.seq)
                log.say(f"{u.name}: {'stopped' if not s.seq else 'STILL PLAYING'}")
                bad += bool(s.seq)
            except Exception as e:
                log.say(f"{u.name}: {e}")
                bad += 1
        if not rig.all():
            log.say("no unit answered")
            bad += 1
    finally:
        rig.close()
        log.close()
    return 1 if bad else 0


def cmd_seed(args):
    try:
        slotc.require_scratch(args, True)
    except (slotc.ScratchError, ValueError) as e:
        print(f"refused: {e}", file=sys.stderr)
        return 2
    if "ABCD".index(args.src) == slotc.require_scratch(args, True):
        print(f"refused: --from {args.src} is the scratch slot; give another slot", file=sys.stderr)
        return 2
    log = harness.Log(log_dir(args) / "seed-c.jsonl", "seed-c")
    try:
        rig = U.open_rig(args, log.recorder(), log=log.say)
    except SystemExit as e:
        log.say(str(e))
        return 2
    code = 0
    try:
        for u in rig.all():
            try:
                slotc.seed(u, "ABCD".index(args.src), log.say, slotc.require_scratch(args, True))
            except slotc.ScratchError as e:
                log.say(str(e))
                code = 1
    finally:
        rig.close()
        log.close()
    return code


# ---- overnight
def common_argv(args):
    out = ["--log-dir", str(log_dir(args))]
    for flag, val in (("--roles", args.roles), ("--scratch-slot", args.scratch_slot), ("--a-mac", args.a_mac), ("--b-mac", args.b_mac),
                      ("--a-flash-id", args.a_flash_id), ("--b-flash-id", args.b_flash_id),
                      ("--expect-firmware", args.expect_firmware), ("--expect-pcount", args.expect_pcount),
                      ("--audio-devices", args.audio_devices), ("--audio-api", args.audio_api)):
        if val is not None:
            out += [flag, str(val)]
    for flag, on in (("--units-free", args.units_free), ("--sound-ok", args.sound_ok), ("--fix-route", args.fix_route), ("--discard-scratch-edits", args.discard_scratch_edits), ("--discard-c-edits", args.discard_c_edits), ("--no-audio", not args.audio)):
        if on:
            out.append(flag)
    out += ["--runs", str(args.runs), "--minutes", str(args.minutes), "--interval", str(args.interval),
            "--seconds", str(args.seconds), "--sync-seconds", str(args.sync_seconds),
            "--max-offset-ms", str(args.max_offset_ms), "--max-jitter-ms", str(args.max_jitter_ms),
            "--max-drift-ppm", str(args.max_drift_ppm)]
    return out


def run_child(argv, timeout_s):
    """one test in its own process (a crash in one cannot take the others). On a timeout the child is asked to stop the way
    Ctrl+C does, so its cleanup runs; only then is it killed."""
    kw = {}
    if os.name == "nt":
        kw["creationflags"] = subprocess.CREATE_NEW_PROCESS_GROUP
    p = subprocess.Popen([sys.executable, str(Path(__file__).resolve())] + argv, **kw)
    try:
        return p.wait(timeout_s)
    except subprocess.TimeoutExpired:
        p.send_signal(signal.CTRL_BREAK_EVENT if os.name == "nt" else signal.SIGTERM)
        try:
            p.wait(90)
        except subprocess.TimeoutExpired:
            p.kill()
        return 124


def cmd_overnight(args):
    d = log_dir(args)
    com = common_argv(args)
    names = OVERNIGHT + (["phones"] if args.with_phones else [])
    try:
        slotc.require_scratch(args, any(BY_NAME[n].edits for n in names))
    except (slotc.ScratchError, ValueError) as e:
        print(f"refused: {e}", file=sys.stderr)
        return 2
    rows = []
    for r in range(args.rounds):
        for n in names:
            spec = BY_NAME[n]
            print(f"\n##### round {r + 1}: {n} ({time.strftime('%H:%M:%S')})", flush=True)
            t0 = time.time()
            code = run_child([n] + com, spec.minutes(args) * 60 * 2 + 300)
            rows.append({"round": r + 1, "test": n, "exit": code, "seconds": round(time.time() - t0)})
            if code == 124:                                     # killed on the timeout: its cleanup may not have run, and
                run_child(["stop"] + com, 120)                  # only then is what plays certainly this run's. Otherwise the
                                                                # test's own cleanup stopped what it started; the owner's is left
            time.sleep(5)
            (d / "overnight-summary.json").write_text(json.dumps(rows, indent=1))
    print("\n== overnight summary ==")
    names_exit = {0: "pass", 1: "FAIL", 2: "skipped/aborted", 124: "TIMEOUT", 130: "interrupted"}
    for x in rows:
        print(f"  round {x['round']} {x['test']:<10} {names_exit.get(x['exit'], x['exit']):<16} {x['seconds']:>5} s")
    return 0 if all(x["exit"] == 0 for x in rows) else 1


def main(argv=None):
    args = parser().parse_args(argv)
    silence.SOUND_OK = bool(getattr(args, "sound_ok", False))
    if args.dry_run:
        return dry_run(args)
    if args.cmd == "discover":
        return cmd_discover(args)
    if args.cmd == "stop":
        return cmd_stop(args)
    if args.cmd == "seed-c":
        return cmd_seed(args)
    if args.cmd == "overnight":
        return cmd_overnight(args)
    return run_test(BY_NAME[args.cmd], args)


if __name__ == "__main__":
    sys.exit(main())

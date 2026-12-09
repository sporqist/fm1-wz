# SPDX-License-Identifier: GPL-3.0-only
"""soak-vec: CPU exceptions per hour on both units, phase by phase (docs/HWTEST.md, docs/experiments/vecfault.md).

Since 2026-12-08 every recorded exception was the TIMER5 entry landing on a corrupted VEC[63] value. This measures how often
it happens under four loads, each for --phase-minutes on both units at once:

  idle            both units on their main screen, nothing sent but the samples
  backup          a BACKUP_LIST + one BACKUP_GET per unit in a loop (the last crash was in BACKUP_LIST's proj_hash)
  linked          A hosts, B joins (a session of this run), then idle; nothing is played
  linked-backup   the session, and the backup loop on both units

Read only: no PLAY, no note, no SAVE, no RESTORE, no slot written; the four slots' CRC-32s are compared before and after.
--scratch-slot is accepted (the suite's rule) and never written. Every unit is sampled every --interval s (screen + the
diagnostics record): uptime, boot counter, CPU exception count, the vector-fault record ('V'). A restart is counted as a crash;
an exception is a restart whose CPU exception count went up. Each is logged with its record symbolized by tools/fm1_crash.py,
the units are found again (the hands-off rules hold: a unit somebody plays or streams a headset on ends the run), the silence
guard runs again and a linked phase links again. A phase ends early at --max-crashes crashes (both units together).

Result per phase and unit: hours, restarts, exceptions, exceptions per hour and the 95 % upper bound (Poisson). The checks
fail on any exception: the soak is a measurement, its numbers are in the log's `phase` lines and `soak_vec` summary."""
import math
import time

PHASES = ("idle", "backup", "linked", "linked-backup")


def parse_phases(text):
    names = [p.strip() for p in (text or ",".join(PHASES)).split(",") if p.strip()]
    for n in names:
        if n not in PHASES:
            raise ValueError(f"unknown phase {n!r}: one of {', '.join(PHASES)}")
    seen_linked = False
    for n in names:
        if n.startswith("linked"):
            seen_linked = True
        elif seen_linked:
            raise ValueError("the unlinked phases come before the linked ones (a session is left only at the end)")
    return names


def upper95(n, hours):
    """the 95 % one-sided upper bound of a Poisson rate with n events in `hours` (chi-square by Wilson-Hilferty)"""
    if hours <= 0:
        return None
    k = 2 * (n + 1)
    z = 1.6448536
    chi = k * (1 - 2 / (9 * k) + z * math.sqrt(2 / (9 * k))) ** 3
    return round(chi / 2 / hours, 3)


def minutes(args):
    """the run's length: each phase plus about 2 min to set it up (gate, link)"""
    return len(parse_phases(getattr(args, "phases", None))) * (getattr(args, "phase_minutes", 60.0) + 2.0)


class Owner(Exception):
    """somebody plays or streams on a unit: the run ends at once"""


def sample(u):
    s, d = u.screen(), u.diag()
    r = d.get("reset", {})
    out = {"t": round(time.time(), 1), "now": d.get("now"), "seq": s.seq, "linked": s.linked, "fml": s.num("fml"),
           "stream": s.get("stream"), "phones_active": (d.get("phones") or {}).get("active"),
           "boots": r.get("boots"), "cpu_count": r.get("cpu_count"), "cpu_pc": r.get("cpu_pc"), "wdt_boot": r.get("wdt_boot")}
    out.update({k: v for k, v in r.items() if k.startswith("vd_live")})
    return out, r


def owner_busy(sm):
    """a sample that says somebody else uses the unit: it plays (this run never presses PLAY) or streams to a headset"""
    if sm.get("seq"):
        return "it plays (this run never starts playback)"
    if sm.get("stream") not in (None, "", "0") or sm.get("phones_active"):
        return "a headset streams"
    return None


def restarted(prev, cur):
    """(restart, exception) between two samples of one unit"""
    if not prev or not cur:
        return False, False
    exc = cur.get("cpu_count") is not None and prev.get("cpu_count") is not None and cur["cpu_count"] > prev["cpu_count"]
    boots = cur.get("boots") is not None and prev.get("boots") is not None and cur["boots"] > prev["boots"]
    back = cur.get("now") is not None and prev.get("now") is not None and cur["now"] < prev["now"]
    return exc or boots or back, exc


class Backup:
    """the BACKUP_LIST / GET loop on one unit: reads only; the objects read in turn"""

    def __init__(self, u):
        self.u, self.k, self.lists, self.gets, self.errors = u, 0, 0, 0, 0

    def once(self):
        lst = self.u.backup_list()
        self.lists += 1
        objs = [e for _, e in sorted(lst.items()) if getattr(e, "present", 0) and getattr(e, "size", 0)]
        if objs:
            self.u.backup_read(objs[self.k % len(objs)])
            self.gets += 1
            self.k += 1


class Runner:
    """the phases. ctx: harness.Ctx. hooks (tests): link(ctx), reopen(ctx), guard(ctx), gate(ctx), crash_text(u, rec),
    clock(), sleep(s)"""

    def __init__(self, ctx, link=None, reopen=None, guard=None, gate=None, crash_text=None, slot_hashes=None,
                 clock=time.time, sleep=time.sleep):
        self.ctx, self.clock, self.sleep = ctx, clock, sleep
        self.link = link or self._link
        self.reopen = reopen or self._reopen
        self.guard = guard or self._guard
        self.gate = gate or self._gate
        self.crash_text = crash_text or self._crash_text
        self.slot_hashes = slot_hashes or self._slot_hashes
        self.linked = False

    # ---- the suite's pieces (replaced by fakes in tests/test_soak_vec.py)
    def _link(self, ctx):
        import hwtests
        return hwtests.link(ctx, ctx.A, ctx.B, "soak-vec")

    def _reopen(self, ctx):
        import units as U
        ctx.rig = U.reopen_rig(ctx.rig)

    def _guard(self, ctx):
        import silence
        return silence.guard(ctx.units, fix=False, log=ctx.log.say)

    def _gate(self, ctx):
        import handsoff
        return handsoff.check_units(ctx.units, getattr(ctx.args, "units_free", False), log=ctx.log.say,
                                    rec=ctx.log.recorder())

    def _crash_text(self, u, rec):
        import fm1_crash
        unit = fm1_crash.Unit(u.name, u.ident.get("flash_id"), u.ident.get("firmware"), u.pp.in_name)
        return fm1_crash.crash_text(unit, rec)

    def _slot_hashes(self, u):
        import slotc
        return slotc.slot_hashes(u)

    # ---- one phase
    def phase(self, name, minutes, every, max_crashes):
        ctx, log = self.ctx, self.ctx.log
        from harness import Abort
        if not name.startswith("linked"):
            try:
                self.gate(ctx)
            except Exception as e:
                raise Abort(f"hands-off gate before phase {name}: {e}")
        elif not self.linked:
            if not self.link(ctx):
                return {"phase": name, "error": "could not link", "hours": 0.0, "units": {}}
            self.linked = True
        loop = name.endswith("backup")
        ctx.step(f"phase {name}: {minutes:g} min" + (", backup loop on both units" if loop else ""))
        units = {u.role: u for u in ctx.units}
        last = {}
        for role, u in units.items():
            last[role] = sample(u)[0]
        per = {role: {"restarts": 0, "exceptions": 0, "records": [], "lists": 0, "gets": 0, "read_errors": 0}
               for role in units}
        backups = {role: Backup(u) for role, u in units.items()} if loop else {}

        def fold(bs):                                    # a unit found again gets a new Backup: keep the counts
            for role, b in bs.items():
                per[role]["lists"] += b.lists
                per[role]["gets"] += b.gets
        t0 = self.clock()
        end, crashes, next_sample = t0 + minutes * 60.0, 0, t0 + every
        while self.clock() < end and crashes < max_crashes:
            if loop:
                for role, b in backups.items():
                    try:
                        b.once()
                    except Exception as e:
                        b.errors += 1
                        log.write("backup_error", phase=name, unit=role, error=f"{type(e).__name__}: {e}")
                        next_sample = self.clock()               # look at once: a unit that does not answer may have restarted
            else:
                self.sleep(max(0.0, min(next_sample, end) - self.clock()))
            if self.clock() < next_sample:
                continue
            next_sample = self.clock() + every
            gone = []
            for role in list(units):
                try:
                    cur, rec = sample(units[role])
                except Exception as e:
                    per[role]["read_errors"] += 1
                    log.write("sample_error", phase=name, unit=role, error=f"{type(e).__name__}: {e}")
                    gone.append(role)
                    continue
                log.write("sample", phase=name, unit=role, **cur)
                busy = owner_busy(cur)
                if busy:
                    raise Owner(f"{role}: {busy}")
                crashes += self.account(name, role, last[role], cur, rec, per[role])
                last[role] = cur
            if gone:
                crashes += self.recover(name, gone, last, per)
                units = {u.role: u for u in ctx.units}
                if loop:
                    fold(backups)
                    backups = {role: Backup(u) for role, u in units.items()}
        hours = (self.clock() - t0) / 3600.0
        fold(backups)
        out = {"phase": name, "hours": round(hours, 4), "crashes": crashes, "ended_early": crashes >= max_crashes,
               "units": {}}
        for role, p in per.items():
            out["units"][role] = dict(p, per_hour=round(p["exceptions"] / hours, 3) if hours > 0 else None,
                                      upper95_per_hour=upper95(p["exceptions"], hours))
        log.write("phase", **out)
        return out

    def account(self, name, role, prev, cur, rec, p):
        """one sample against the previous one; returns 1 for a restart"""
        rs, exc = restarted(prev, cur)
        if not rs:
            return 0
        p["restarts"] += 1
        p["exceptions"] += exc
        try:
            text = self.crash_text(self.ctx.rig.units[role], rec)
        except Exception as e:
            text = [f"(no symbolized record: {type(e).__name__}: {e})"]
        p["records"].append({"at": cur["t"], "exception": exc, "cpu_pc": cur.get("cpu_pc")})
        self.ctx.log.write("crash", phase=name, unit=role, exception=exc, prev=prev, now=cur, record=rec, text=text)
        self.ctx.step(f"{role} RESTARTED in phase {name}" + (" (CPU exception)" if exc else "") + ": " +
                      " | ".join(x.strip() for x in text[1:4]))
        self.after_restart(name)
        return 1

    def recover(self, name, gone, last, per):
        """units stopped answering: find them again, then count what their records say"""
        ctx = self.ctx
        try:
            self.reopen(ctx)
        except SystemExit as e:
            from harness import Abort
            raise Abort(f"units did not come back in phase {name}: {e}")
        n = 0
        for role in gone:
            u = ctx.rig.units.get(role)
            if u is None:
                continue
            cur, rec = sample(u)
            busy = owner_busy(cur)
            if busy:
                raise Owner(f"{role}: {busy}")
            got = self.account(name, role, last[role], cur, rec, per[role])
            if not got:                                  # it answered again without a restart: a read error only
                ctx.log.write("info", phase=name, unit=role, note="answered again, no restart")
            n += got
            last[role] = cur
        return n

    def after_restart(self, name):
        """the silence guard again (a crash may bring back other settings) and, in a linked phase, the session again"""
        import silence
        try:
            self.guard(self.ctx)
        except silence.Unsilent as e:
            from harness import Abort
            raise Abort(f"SILENCE GUARD after a restart: {e}")
        if name.startswith("linked"):
            self.linked = False
            if self.link(self.ctx):
                self.linked = True

    # ---- the whole run
    def run(self):
        ctx, args = self.ctx, self.ctx.args
        from harness import Abort, Skip
        if not (ctx.A and ctx.B):
            raise Skip("soak-vec needs both units")
        names = parse_phases(getattr(args, "phases", None))
        before = {u.role: self.slot_hashes(u) for u in ctx.units}
        results = []
        try:
            for name in names:
                results.append(self.phase(name, args.phase_minutes, args.interval, args.max_crashes))
        except Owner as e:
            ctx.check("soak-vec: nobody else used the units", False, limit="no playing, no headset stream", detail=str(e))
            raise Abort(f"HANDS-OFF: {e}; the soak stopped")
        finally:
            ctx.log.write("soak_vec", phases=results)
        for u in ctx.units:
            ctx.check(f"{u.role}: the four slots as before", self.slot_hashes(u) == before.get(u.role),
                      limit="record / lock bank / variations CRC-32 unchanged")
        for r in results:
            for role, p in r["units"].items():
                ctx.check(f"soak-vec {r['phase']} {role}: no CPU exception", p["exceptions"] == 0, limit="0",
                          hours=r["hours"], exceptions=p["exceptions"], restarts=p["restarts"], per_hour=p["per_hour"],
                          upper95_per_hour=p["upper95_per_hour"])
        ctx.info(summary=[{"phase": r["phase"], "hours": r["hours"],
                           **{f"{role}_exc": p["exceptions"] for role, p in r["units"].items()}} for r in results])
        return results


def t_soak_vec(ctx):
    return Runner(ctx).run()

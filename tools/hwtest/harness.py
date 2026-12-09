# SPDX-License-Identifier: GPL-3.0-only
"""What every test shares: the JSON-lines log, the pass/fail records, the abort rules and the cleanup.

Log records (one JSON object a line, always with `t` epoch seconds and `test`):
  {"kind": "start",  "args": {...}, "units": {...}}
  {"kind": "step",   "msg": "..."}
  {"kind": "check",  "name": "...", "pass": true|false, "measured": {...}, "limit": {...}}   a measured pass/fail
  {"kind": "info",   ...}                                                                    anything else worth keeping
  {"kind": "cleanup", ...}
  {"kind": "result", "pass": true|false|null, "outcome": "pass|fail|aborted|skipped|interrupted", "checks": n,
                     "failed": [...], "seconds": s}

Exit codes: 0 pass, 1 a check failed, 2 skipped or could not start (a precondition: needs a unit, silence guard, slot C),
130 interrupted. A test is safe to abort at any time (Ctrl+C, SIGTERM, a closed terminal): the cleanup runs in a
`finally`: both units stopped and every key released, a session this test started left, slot C restored from its backup.
It never saves, and never writes a slot but C."""
import json
import signal
import threading
import time
from pathlib import Path

EXIT = {"pass": 0, "fail": 1, "skipped": 2, "aborted": 2, "interrupted": 130}


class Abort(Exception):
    """a precondition failed (a missing unit, the silence guard, slot C): nothing was played"""


class Skip(Exception):
    """this test does not apply to what is connected"""


def install_signals():
    """SIGTERM (and SIGBREAK on Windows, a closed console) raise KeyboardInterrupt in the main thread, so the same
    finally-cleanup runs as for Ctrl+C"""
    def h(signum, frame):
        raise KeyboardInterrupt(f"signal {signum}")
    for name in ("SIGTERM", "SIGBREAK", "SIGHUP"):
        sig = getattr(signal, name, None)
        if sig is not None:
            try:
                signal.signal(sig, h)
            except (ValueError, OSError):
                pass


class Log:
    def __init__(self, path, test, echo=True):
        self.path, self.test, self.echo = Path(path), test, echo
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.f = open(self.path, "a", encoding="utf-8")
        self.lock = threading.Lock()

    def write(self, kind, **rec):
        rec = dict(rec, kind=kind, test=self.test, t=round(time.time(), 3))
        with self.lock:
            self.f.write(json.dumps(rec, default=str) + "\n")
            self.f.flush()

    # fm1_remote.Recorder compatible: write(kind=..., ...)
    def recorder(self):
        outer = self

        class R:
            def write(self, **rec):
                outer.write(rec.pop("kind", "rec"), **rec)
        return R()

    def say(self, msg):
        if self.echo:
            print(f"[{time.strftime('%H:%M:%S')}] {msg}", flush=True)

    def close(self):
        try:
            self.f.close()
        except Exception:
            pass


class Ctx:
    """handed to a test function: units, the log, the checks"""

    def __init__(self, test, args, rig, log):
        self.test, self.args, self.rig, self.log = test, args, rig, log
        self.checks, self.failed = 0, []
        self.sessions = False             # set by a test that links the units: cleanup leaves the session
        self.slotcs = []
        self.t0 = time.time()

    A = property(lambda s: s.rig.A)
    B = property(lambda s: s.rig.B)
    units = property(lambda s: s.rig.all())

    def step(self, msg, **kw):
        self.log.write("step", msg=msg, **kw)
        self.log.say(msg)

    def info(self, **kw):
        self.log.write("info", **kw)

    def check(self, name, ok, limit=None, **measured):
        """a measured pass/fail: logged with the values and the limit it was held against"""
        ok = bool(ok)
        self.checks += 1
        if not ok:
            self.failed.append(name)
        self.log.write("check", name=name, **{"pass": ok}, measured=measured, limit=limit)
        self.log.say(f"{'PASS' if ok else 'FAIL'}  {name}  " + " ".join(f"{k}={v}" for k, v in measured.items())
                     + (f"  (limit {limit})" if limit is not None else ""))
        return ok

    def guarded(self, name, fn, **kw):
        """run one step; an exception is a failed check (with the error), not the end of the test. KeyboardInterrupt
        and Abort still end it."""
        try:
            return fn()
        except (KeyboardInterrupt, Abort, Skip):
            raise
        except Exception as e:
            self.check(name, False, error=f"{type(e).__name__}: {e}", **kw)
            return None


def wait_for(pred, timeout, interval=0.15):
    """(value, seconds): the first truthy pred() within timeout, else (None, timeout)"""
    t0 = time.time()
    while True:
        v = pred()
        if v:
            return v, round(time.time() - t0, 2)
        if time.time() - t0 >= timeout:
            return None, round(time.time() - t0, 2)
        time.sleep(interval)


def summarize(ctx, outcome):
    return {"pass": True if outcome == "pass" else False if outcome == "fail" else None, "outcome": outcome,
            "checks": ctx.checks, "failed": ctx.failed, "seconds": round(time.time() - ctx.t0, 1)}


def cleanup(ctx):
    """leave the units stopped, keys up, out of a session this test made, slot C as found. Never raises."""
    rec = {"units": {}}
    for u in ctx.units:
        r = rec["units"].setdefault(u.role, {})
        try:
            s = u.stop_if_playing()
            u.allup()
            r["stopped"] = not s.seq
        except Exception as e:
            r["stop_error"] = f"{type(e).__name__}: {e}"
    if ctx.sessions:
        import fm1_remote
        for u in ctx.units:
            try:
                fm1_remote.leave_session(u)
                u.home()
                r = rec["units"].setdefault(u.role, {})
                r["left_session"] = True
            except Exception as e:
                rec["units"].setdefault(u.role, {})["leave_error"] = f"{type(e).__name__}: {e}"
    for sc in ctx.slotcs:
        rec.setdefault("slot_c", {})[sc.u.role] = sc.finish()
    for u in ctx.units:                                # the final word: stopped, whatever happened above
        try:
            s = u.screen()
            rec["units"].setdefault(u.role, {})["final_seq"] = s.seq
            rec["units"][u.role]["final_linked"] = s.linked
        except Exception as e:
            rec["units"].setdefault(u.role, {})["final_error"] = f"{type(e).__name__}: {e}"
    ctx.log.write("cleanup", **rec)
    ok = all(v.get("final_seq", 0) == 0 and "final_error" not in v for v in rec["units"].values())
    if not ok:
        ctx.log.say(f"CLEANUP: a unit may still be playing: {rec['units']}")
    return rec

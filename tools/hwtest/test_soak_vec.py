#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Offline tests of soak_vec.py (no device): phases, crash counting from the boot counter and the exception count, the
early stop at --max-crashes, the session again after a restart, the hands-off stop, reads only, the dry run."""
import contextlib
import io
import sys
import types
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))

import harness  # noqa: E402
import soak_vec as SV  # noqa: E402


class Clock:
    def __init__(self):
        self.t = 1000.0

    def __call__(self):
        return self.t

    def sleep(self, s):
        self.t += max(s, 0.0)


class Scr:
    def __init__(self, seq=0, linked=0, stream="0"):
        self.seq, self.linked, self._f = seq, linked, {"fml": str(linked), "stream": stream}

    def num(self, k, d=0):
        return int(self._f.get(k, d))

    def get(self, k, d=""):
        return self._f.get(k, d)


Entry = types.SimpleNamespace


class FakeUnit:
    """crash_at: clock times at which the unit restarts (an exception); it answers nothing for `down` s afterwards"""
    READS = {"screen", "diag", "backup_list", "backup_read"}

    def __init__(self, role, clock, crash_at=(), exception=True, plays_at=None, down=20.0):
        self.role, self.name, self.clock = role, f"FM-1 {role}", clock
        self.crash_at, self.exception, self.plays_at, self.down = list(crash_at), exception, plays_at, down
        self.boots, self.cpu, self.boot_t, self.calls = 5, 2, clock(), []
        self.ident, self.pp = {"flash_id": "856014", "firmware": "1.4.0-pre"}, types.SimpleNamespace(in_name="in")

    def _tick(self, name):
        self.calls.append(name)
        t = self.clock()
        while self.crash_at and t >= self.crash_at[0]:
            at = self.crash_at.pop(0)
            self.boots += 1
            self.cpu += 1 if self.exception else 0
            self.boot_t = at
        if t < self.boot_t + self.down and self.boot_t > 1000.0:
            raise TimeoutError("no answer (restarting)")

    def screen(self):
        self._tick("screen")
        return Scr(seq=1 if self.plays_at is not None and self.clock() >= self.plays_at else 0)

    def diag(self):
        self._tick("diag")
        return {"now": int((self.clock() - self.boot_t) * 1000) + 1, "phones": {"active": 0},
                "reset": {"boots": self.boots, "cpu_count": self.cpu, "cpu_pc": 0x46E, "vd_live_vec63": 0x0200046E}}

    def backup_list(self):
        self._tick("backup_list")
        self.clock.sleep(0.3)
        return {1: Entry(present=1, size=4096, obj=1, seq=1), 5: Entry(present=0, size=0, obj=5, seq=0)}

    def backup_read(self, e):
        self._tick("backup_read")
        assert e.present and e.size
        self.clock.sleep(1.0)
        return b""


class Log:
    def __init__(self):
        self.recs = []

    def write(self, kind, **r):
        self.recs.append((kind, r))

    def say(self, m):
        pass

    def recorder(self):
        return self

    def kinds(self, k):
        return [r for kk, r in self.recs if kk == k]


def make(clock, a_kw=None, b_kw=None, **args):
    a = dict(phases="idle", phase_minutes=60.0, interval=10.0, max_crashes=3, units_free=False)
    a.update(args)
    ua, ub = FakeUnit("A", clock, **(a_kw or {})), FakeUnit("B", clock, **(b_kw or {}))
    rig = types.SimpleNamespace(units={"A": ua, "B": ub}, A=ua, B=ub, all=lambda: [ua, ub])
    ctx = harness.Ctx("soak-vec", types.SimpleNamespace(**a), rig, Log())
    hooks = {"links": 0, "guards": 0, "gates": 0, "reopens": 0, "texts": 0}

    def link(c):
        hooks["links"] += 1
        return True

    def guard(c):
        hooks["guards"] += 1

    def gate(c):
        hooks["gates"] += 1

    def reopen(c):
        hooks["reopens"] += 1
        clock.sleep(25.0)                                  # the units come back on USB

    def text(u, rec):
        hooks["texts"] += 1
        return [u.name + ":", "  reset: soft", "  CPU exception #3 vec 1", "  pc 0x0000046e"]
    r = SV.Runner(ctx, link=link, reopen=reopen, guard=guard, gate=gate, crash_text=text,
                  slot_hashes=lambda u: {"A": [(1, 4096, 0xABC)]}, clock=clock, sleep=clock.sleep)
    return r, ctx, hooks


class Phases(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(SV.parse_phases(None), list(SV.PHASES))
        self.assertEqual(SV.parse_phases("idle, linked"), ["idle", "linked"])
        with self.assertRaises(ValueError):
            SV.parse_phases("idle,bogus")
        with self.assertRaises(ValueError):
            SV.parse_phases("linked,idle")                 # a session is left only at the end

    def test_upper_bound(self):
        self.assertAlmostEqual(SV.upper95(0, 1.0), 3.0, delta=0.05)
        self.assertAlmostEqual(SV.upper95(3, 2.0), 7.75 / 2, delta=0.1)
        self.assertIsNone(SV.upper95(0, 0))


class Soak(unittest.TestCase):
    def test_quiet_idle_hour(self):
        clock = Clock()
        r, ctx, hooks = make(clock)
        res = r.run()
        self.assertEqual(len(res), 1)
        p = res[0]
        self.assertAlmostEqual(p["hours"], 1.0, delta=0.01)
        self.assertEqual(p["units"]["A"]["exceptions"], 0)
        self.assertEqual(p["units"]["A"]["per_hour"], 0.0)
        self.assertEqual(hooks["gates"], 1)
        self.assertGreaterEqual(len(ctx.log.kinds("sample")), 2 * 359)
        self.assertFalse(ctx.failed)

    def test_backup_phase_stops_at_three_crashes(self):
        clock = Clock()
        r, ctx, hooks = make(clock, a_kw={"crash_at": [1300.0, 1900.0, 2500.0, 3100.0]}, phases="backup")
        res = r.run()
        p = res[0]
        self.assertTrue(p["ended_early"])
        self.assertEqual(p["crashes"], 3)
        self.assertEqual(p["units"]["A"]["exceptions"], 3)
        self.assertEqual(p["units"]["B"]["exceptions"], 0)
        self.assertLess(p["hours"], 0.5)
        self.assertGreater(p["units"]["A"]["lists"] + p["units"]["B"]["lists"], 100)
        self.assertEqual(hooks["texts"], 3)
        self.assertEqual(hooks["guards"], 3)              # the silence guard after every restart
        self.assertGreaterEqual(hooks["reopens"], 1)
        self.assertEqual(len(ctx.log.kinds("crash")), 3)
        self.assertIn("soak-vec backup A: no CPU exception", ctx.failed)

    def test_watchdog_restart_is_a_crash_but_not_an_exception(self):
        clock = Clock()
        r, ctx, hooks = make(clock, b_kw={"crash_at": [1500.0], "exception": False})
        p = r.run()[0]
        self.assertEqual(p["units"]["B"]["restarts"], 1)
        self.assertEqual(p["units"]["B"]["exceptions"], 0)

    def test_linked_phase_links_again_after_a_restart(self):
        clock = Clock()
        r, ctx, hooks = make(clock, b_kw={"crash_at": [2000.0]}, phases="idle,linked,linked-backup", phase_minutes=10.0)
        res = r.run()
        self.assertEqual([x["phase"] for x in res], ["idle", "linked", "linked-backup"])
        self.assertEqual(hooks["links"], 2)                # once for the linked phases, once after B restarted
        self.assertEqual(hooks["gates"], 1)                # only before the unlinked phase: the session is this run's

    def test_owner_playing_ends_the_run(self):
        clock = Clock()
        r, ctx, hooks = make(clock, a_kw={"plays_at": 1200.0})
        with self.assertRaises(harness.Abort):
            r.run()
        self.assertIn("soak-vec: nobody else used the units", ctx.failed)
        self.assertTrue(ctx.log.kinds("soak_vec"))

    def test_reads_only(self):
        clock = Clock()
        r, ctx, hooks = make(clock, a_kw={"crash_at": [1500.0]}, phases="idle,backup,linked,linked-backup",
                             phase_minutes=5.0)
        r.run()
        for u in ctx.units:
            self.assertTrue(set(u.calls) <= FakeUnit.READS, set(u.calls) - FakeUnit.READS)


class DryRun(unittest.TestCase):
    def test_dry_run_prints_the_plan_and_opens_nothing(self):
        import run
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = run.main(["soak-vec", "--dry-run", "--scratch-slot", "A", "--phase-minutes", "120"])
        self.assertEqual(rc, 0)
        out = buf.getvalue()
        self.assertIn("soak-vec", out)
        self.assertIn("about 488 min", out)
        self.assertIn("no MIDI port", out)


if __name__ == "__main__":
    unittest.main()

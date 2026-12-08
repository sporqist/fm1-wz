#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Remote panel for FM-1s running a WZ_LINK_DIAG=1 Wi-Fi build (docs/experiments/remote-panel.md): press keys, turn
knobs and read the screen as text over USB-MIDI, so the pairing and headphone tests run without anyone at the panels.

The command is the update protocol's framing (ota.c) with command 0x13, next to linkdiag.py's 0x12:
    F0 pack7(00 59 13 len24 op args chk) F7        chk = ~(sum of op and args) & 0xFF
    op 0 SCREEN | 1 DOWN id | 2 UP id | 3 TAP id ms16 (0: 120 ms) | 4 TURN knob s8 | 5 ALLUP
    id 0..13 buttons by label (FX SCL ENV LFO EDIT GLO HOME SAVE ARP SEQ PLAY REC OCT- OCT+), 14..40 note keys
       (0 = F3 .. 26 = G5: id 14 + n); knob 0 SELECT, 1 ALGORITHM, 2 PRESETS, 3..6 K1..K4, n signed detents
Every command is answered with the screen text (ASCII lines, firmware/src/remote_panel.c). Keys and knobs are
injected where the scan delivers them (remote_input.c), so every page behaves as with real hands.

  python fm1_remote.py list
  python fm1_remote.py screen PORT [--json]
  python fm1_remote.py tap PORT KEY [--hold MS]       KEY: a name (HOME, PLAY, OCT+, OK, BACK, MENU, C4, F#3) or an id
  python fm1_remote.py down|up PORT KEY
  python fm1_remote.py turn PORT KNOB N               KNOB: SELECT ALGO PRESETS K1..K4 or 0..6
  python fm1_remote.py nav PORT ROW [ROW ...]         from the MENU: pick each row by its label and press OK
  python fm1_remote.py pairtest --a PORT --b PORT [-n 3] [--no-swap] [--log pair.jsonl]
  python fm1_remote.py phonestest PORT [--seconds 120] [--no-play] [--log phones.jsonl]

PORT is a MIDI port name from `list` (or a unique part of it). MIDI ports on Windows are exclusive: each command
opens its ports once. Uses python-rtmidi when installed, else winmm (linkdiag.py's backends)."""
import argparse
import hashlib
import json
import os
import re
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import linkdiag  # noqa: E402

CMD = 0x13
BUTTONS = ("FX", "SCL", "ENV", "LFO", "EDIT", "GLO", "HOME", "SAVE", "ARP", "SEQ", "PLAY", "REC", "OCT-", "OCT+")
KNOBS = ("SELECT", "ALGORITHM", "PRESETS", "K1", "K2", "K3", "K4")
ALIASES = {"OCTDN": 12, "OCT_DOWN": 12, "BACK": 12, "NO": 12, "OCTUP": 13, "OCT_UP": 13, "OK": 13, "YES": 13,
           "ALGO": 1, "PRESET": 2, "SEL": 0}
HOLD_MENU_MS = 900                       # HOME held 0.7 s opens the MENU (ui_input.c btn_hold)
NOTE_NAMES = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")


def note_id(n):
    m = 53 + n                           # key 0 = F3 = MIDI 53
    return f"{NOTE_NAMES[m % 12]}{m // 12 - 1}"


def key_id(key):
    if isinstance(key, int):
        return key
    k = str(key).strip().upper()
    if k.isdigit():
        return int(k)
    if k in ALIASES:
        return ALIASES[k]
    if k in BUTTONS:
        return BUTTONS.index(k)
    for n in range(27):
        if note_id(n).upper() == k:
            return 14 + n
    raise SystemExit(f"unknown key {key!r}: {' '.join(BUTTONS)}, a note (F3 .. G5) or an id 0..40")


def knob_id(knob):
    if isinstance(knob, int):
        return knob
    k = str(knob).strip().upper()
    if k.isdigit():
        return int(k)
    if k in ("ALGO", "ALG"):
        return 1
    if k in ("PRESET", "PRESETS"):
        return 2
    if k == "SEL":
        return 0
    if k in KNOBS:
        return KNOBS.index(k)
    raise SystemExit(f"unknown knob {knob!r}: {' '.join(KNOBS)}")


# ---- the reply
def reply_body(sysex, cmd):
    """(body) of a command's answer, else None (linkdiag.answer() for another command)"""
    if len(sysex) < 3 or sysex[0] != 0xF0 or sysex[-1] != 0xF7:
        return None
    m = linkdiag.unpack7(sysex[1:-1])
    if len(m) < 7 or m[0] != 0 or m[1] != 0x59 or m[2] != cmd:
        return None
    n = int.from_bytes(m[3:6], "little")
    if len(m) < n + 7 or (~sum(m[6:6 + n]) & 0xFF) != m[6 + n]:
        return None
    return bytes(m[6:6 + n])


class Screen:
    """One answer: the state line fields, and the list the page drew (title, status, hint, rows, selected row)"""

    def __init__(self, text, t=None):
        self.text, self.t = text, t if t is not None else time.time()
        self.f = {}
        self.rows = []
        self.kind, self.title, self.status, self.hint = "NONE", "", "", ""
        self.n = self.top = 0
        self.sel = -1
        for line in text.split("\n"):
            if line.startswith("R") and re.match(r"R\d+ ", line):
                i = re.match(r"R(\d+)", line)
                rest = line[i.end():]
                label, _, value = rest[3:].partition(" | ")
                self.rows.append({"i": int(i.group(1)), "sel": rest[:2] == " >", "label": label, "value": value})
            elif line.startswith(("K=", "T=", "S=", "H=")):
                {"K": lambda v: setattr(self, "kind", v), "T": lambda v: setattr(self, "title", v),
                 "S": lambda v: setattr(self, "status", v), "H": lambda v: setattr(self, "hint", v)}[line[0]](line[2:])
            elif line.startswith("N="):
                m = re.match(r"N=(\d+) TOP=(\d+) SEL=(-?\d+)", line)
                if m:
                    self.n, self.top, self.sel = map(int, m.groups())
            elif line.startswith(("toast=", "btmsg=")):
                k, _, v = line.partition("=")
                self.f[k] = v
            elif line.startswith("guide="):
                m = re.match(r"guide=(\S+) fail=(\S+) sas_state=(\S+) sas=(.*?) name=(.*?) mode=(\S+)$", line)
                if m:
                    self.f.update(dict(zip(("guide", "fail", "sas_state", "sas", "name", "mode"), m.groups())))
            elif line.startswith("linked="):
                m = re.match(r"linked=(\S+) fml=(\S+) hp=(.*?) media=(\S+) stream=(\S+)$", line)
                if m:
                    self.f.update(dict(zip(("linked", "fml", "hp", "media", "stream"), m.groups())))
            else:
                self.f.update(re.findall(r"(\w+)=(\S*)", line))
        m = re.match(r"(\d+)\((.*)\)$", self.f.get("route", ""))
        self.route_n, self.route_name = (int(m.group(1)), m.group(2)) if m else (0, "")

    def get(self, k, default=""):
        return self.f.get(k, default)

    def num(self, k, default=0):
        try:
            return int(self.f.get(k, default))
        except ValueError:
            return default

    menu = property(lambda s: s.num("menu"))
    play = property(lambda s: s.num("play"))      # heard: the sequencer runs and the output is not held silent
    seq = property(lambda s: s.num("seq", s.num("play")))   # the sequencer alone (older firmware: play)
    lead = property(lambda s: s.num("lead", -1))  # a follower's view of the leader's transport, -1 not following
    fresh = property(lambda s: s.num("fresh"))
    toast = property(lambda s: s.f.get("toast", ""))
    sas = property(lambda s: "" if s.get("sas", "-") == "-" else s.get("sas"))
    linked = property(lambda s: s.num("linked"))
    turning = property(lambda s: "T" in s.get("turning", ""))
    listed = property(lambda s: s.kind != "NONE" and bool(s.fresh))

    def labels(self):
        return [r["label"] for r in self.rows]

    def find(self, label, contains=False):
        """the row index (the page's own index) whose label is `label` (case-insensitive), None if not visible"""
        want = label.upper()
        for r in self.rows:
            lab = r["label"].upper()
            if lab == want or (contains and want in lab):
                return r["i"]
        return None

    def selected(self):
        return next((r for r in self.rows if r["sel"]), None)

    def signature(self):
        return hashlib.sha1(("|".join([self.title, self.status, self.hint, self.kind, str(self.menu), self.get("route", ""),
                                       self.get("guide", ""), self.get("sas_state", "")] +
                                      [f"{r['label']}:{r['value']}:{int(r['sel'])}" for r in self.rows])).encode()
                            ).hexdigest()[:10]

    def brief(self):
        sel = self.selected()
        lines = [f"[{self.get('route', '')} menu={self.menu}] {self.title} / {self.status} / {self.hint}"]
        if self.toast:
            lines.append(f"toast: {self.toast}")
        for r in self.rows:
            lines.append(f"  {'>' if r['sel'] else ' '} {r['label']}" + (f"  [{r['value']}]" if r["value"] else ""))
        if self.sas:
            lines.append(f"  SAS {self.sas}")
        return "\n".join(lines) if sel or self.rows or self.title else lines[0]

    def as_dict(self):
        return {"fields": self.f, "kind": self.kind, "title": self.title, "status": self.status, "hint": self.hint,
                "n": self.n, "top": self.top, "sel": self.sel, "rows": self.rows}


class Recorder:
    """JSON lines, thread safe"""

    def __init__(self, path):
        self.f = open(path, "a", encoding="utf-8") if path else None
        self.lock = threading.Lock()
        self.t0 = time.time()

    def write(self, **rec):
        if not self.f:
            return
        rec["t"] = round(time.time(), 3)
        rec["dt"] = round(time.time() - self.t0, 3)
        with self.lock:
            self.f.write(json.dumps(rec) + "\n")
            self.f.flush()


class Remote:
    def __init__(self, midi, name, in_index, out_index, rec=None):
        self.midi, self.name, self.rec = midi, name, rec or Recorder(None)
        self.ev = {CMD: threading.Event(), linkdiag.CMD: threading.Event()}
        self.box = {}
        self.lock = {CMD: threading.Lock(), linkdiag.CMD: threading.Lock()}
        self.send_lock = threading.Lock()
        self.handle = midi.open(in_index, out_index, self.sink)
        self.last = None
        self.log_screens = True

    def sink(self, sysex):
        for cmd in self.ev:
            body = reply_body(sysex, cmd)
            if body is not None:
                self.box[cmd] = (time.time(), body)
                self.ev[cmd].set()
                return

    def request(self, cmd, data, timeout=0.8, retries=3):
        with self.lock[cmd]:
            for _ in range(retries):
                self.ev[cmd].clear()
                self.box.pop(cmd, None)
                with self.send_lock:
                    self.midi.send(self.handle, data)
                if self.ev[cmd].wait(timeout):
                    return self.box[cmd]
        raise TimeoutError(f"{self.name}: no answer to command {cmd:#x} (not a WZ_LINK_DIAG remote build, or busy)")

    def op(self, *body):
        t, raw = self.request(CMD, linkdiag.frame(CMD, bytes(body)))
        s = Screen(raw.decode("ascii", "replace"), t)
        self.last = s
        return s

    def diag(self):
        t, raw = self.request(linkdiag.CMD, linkdiag.query())
        d = linkdiag.decode(raw)
        d["host_t"] = t
        return d

    # ---- the panel
    def screen(self):
        return self.op(0)

    def down(self, key):
        return self.op(1, key_id(key))

    def up(self, key):
        return self.op(2, key_id(key))

    def tap_raw(self, key, hold_ms=120):
        return self.op(3, key_id(key), hold_ms & 0xFF, hold_ms >> 8)

    def turn_raw(self, knob, n):
        for _ in range(20):
            s = self.op(4, knob_id(knob), n & 0xFF)
            if s.get("ack") != "busy":
                return s
            time.sleep(0.05)
        return s

    def allup(self):
        return self.op(5)

    # ---- helpers that read the screen
    def snap(self, why=""):
        s = self.screen()
        if self.log_screens:
            self.rec.write(kind="screen", unit=self.name, why=why, text=s.text)
        return s

    def settle(self, pred=None, timeout=3.0, interval=0.12):
        """poll until the page is drawn (and pred(screen) holds); the last screen, with .ok saying which"""
        end, s = time.time() + timeout, None
        while True:
            s = self.screen()
            s.ok = (s.listed or s.menu == 0) and not s.turning and (pred(s) if pred else True)
            if s.ok or time.time() > end:
                return s
            time.sleep(interval)

    def tap(self, key, hold=None, expect_change=True, timeout=1.5):
        """a key press and release; waits until the page changed (or the timeout). The screen after."""
        before = self.screen()
        k = key_id(key) if str(key).upper() != "MENU" else 6
        ms = int(hold * 1000) if hold else (HOLD_MENU_MS if str(key).upper() == "MENU" else 120)
        self.tap_raw(k, ms)
        time.sleep(ms / 1000 + 0.1)
        if not expect_change:
            return self.screen()
        end = time.time() + timeout
        while True:
            s = self.screen()
            if s.signature() != before.signature() or time.time() > end:
                return s
            time.sleep(0.1)

    def turn(self, knob, n, wait=True):
        s = self.turn_raw(knob, n)
        if wait:
            time.sleep(0.02 * abs(n) + 0.1)
            s = self.settle(timeout=3 + 0.03 * abs(n))
        return s

    def home(self):
        """leave every menu and page (OCT- backs out one level) until the main screen shows"""
        s = self.screen()
        for _ in range(10):
            if s.menu == 0 and not s.route_n:
                return s
            s = self.tap("OCT-")
        return s

    def open_menu(self):
        s = self.home()
        for _ in range(3):
            s = self.tap("MENU", expect_change=False)
            s = self.settle(lambda x: x.menu == 1 and x.kind == "MENU", timeout=2)
            if s.ok:
                return s
        raise RuntimeError(f"{self.name}: the MENU did not open\n{s.brief()}")

    def select(self, label, contains=False, timeout=8.0):
        """turn SELECT until the row named `label` is the highlighted one (rows read from the screen, never counted)"""
        end = time.time() + timeout
        s = self.settle()
        while time.time() < end:
            idx = s.find(label, contains)
            if idx is not None and s.sel == idx:
                return s
            if idx is not None and s.n:
                d = (idx - s.sel) % s.n
                d = d - s.n if d > s.n // 2 else d
                s = self.turn("SELECT", d)
            else:
                s = self.turn("SELECT", 1)
        raise RuntimeError(f"{self.name}: row {label!r} not found\n{s.brief()}")

    def press_row(self, label, contains=False, settle_pred=None, timeout=3.0):
        """pick a row by its label and press OCT+ (OK); the screen after the page changed"""
        self.select(label, contains)
        s = self.tap("OK", timeout=timeout)
        if settle_pred:
            s = self.settle(settle_pred, timeout=timeout)
        return s

    def nav(self, rows):
        s = self.open_menu()
        for row in rows:
            s = self.press_row(row)
        return s


# ---- ports
def open_units(names, rec=None):
    midi = linkdiag.backend("auto")
    ins, outs = midi.ports()
    units = []
    for want in names:
        cand = [(i, n) for i, n in enumerate(ins) if want.lower() in n.lower() or n == want]
        exact = [c for c in cand if c[1] == want]
        cand = exact or cand
        if len(cand) != 1:
            raise SystemExit(f"{want!r} matches {len(cand)} MIDI inputs ({ins})")
        i, n = cand[0]
        o = next((k for k, m in enumerate(outs) if m == n), None)
        if o is None:
            o = next((k for k, m in enumerate(outs) if linkdiag.strip_index(m) == linkdiag.strip_index(n)), None)
        if o is None:
            raise SystemExit(f"no MIDI output for {n!r} ({outs})")
        units.append(Remote(midi, n, i, o, rec))
    return midi, units


def close_units(midi, units):
    for u in units:
        try:
            u.allup()
        except Exception:
            pass
        midi.close(u.handle)


# ---- the scenarios
class Logger(threading.Thread):
    """the diagnostics counters of every unit every `interval` s, as JSON lines (kind diag)"""

    def __init__(self, units, rec, interval=0.5):
        super().__init__(daemon=True)
        self.units, self.rec, self.interval, self.stop_ev = units, rec, interval, threading.Event()
        self.samples = {u.name: [] for u in units}

    def run(self):
        while not self.stop_ev.is_set():
            t0 = time.time()
            for u in self.units:
                try:
                    d = u.diag()
                    d.pop("frames", None)
                    self.samples[u.name].append(d)
                    self.rec.write(kind="diag", unit=u.name, d=d)
                except Exception as e:
                    self.rec.write(kind="diag_error", unit=u.name, error=str(e))
            self.stop_ev.wait(max(0.0, self.interval - (time.time() - t0)))

    def stop(self):
        self.stop_ev.set()
        self.join(timeout=3)


class Watch:
    """a unit's screens, recorded whenever the page changed"""

    def __init__(self, unit, rec, t0):
        self.unit, self.rec, self.t0, self.sig, self.texts = unit, rec, t0, None, []

    def poll(self):
        s = self.unit.screen()
        sig = s.signature() + s.get("sas_state", "") + s.get("linked", "")
        if sig != self.sig:
            self.sig = sig
            self.texts.append({"t": round(time.time() - self.t0, 2), "unit": self.unit.name, "text": s.brief()})
            self.rec.write(kind="screen", unit=self.unit.name, why="changed", text=s.text)
        return s


def leave_session(u):
    """to a SESSION list with HOST and JOIN on it: leave an active session, cancel a pairing in progress"""
    u.nav(["SESSION"])
    for _ in range(4):
        s = u.settle(timeout=2)
        if s.find("HOST") is not None and s.find("JOIN") is not None:
            return s
        if s.find("LEAVE") is not None and s.title.upper() != "LEAVE SESSION?":
            u.press_row("LEAVE")
        elif s.title.upper().startswith("LEAVE"):
            u.press_row("LEAVE")                      # the confirmation: CANCEL / LEAVE
        elif s.route_name == "CODE" or s.menu != 3:
            u.tap("OCT-")
        time.sleep(0.5)
    return u.settle(timeout=2)


def pair_once(host, guest, rec, find_timeout=60.0, total_timeout=90.0):
    t0 = time.time()
    out = {"host": host.name, "guest": guest.name, "outcome": "?", "times": {}, "sas": {}, "screens": []}
    watches = [Watch(host, rec, t0), Watch(guest, rec, t0)]

    def mark(k):
        out["times"][k] = round(time.time() - t0, 2)
        rec.write(kind="mark", what=k, at=out["times"][k], host=host.name, guest=guest.name)

    try:
        leave_session(host)
        leave_session(guest)
        mark("both_ready")
        t0 = time.time()
        rec.write(kind="mark", what="start", host=host.name, guest=guest.name)
        host.press_row("HOST")
        s = host.settle(lambda x: x.route_name == "CODE", timeout=5)
        watches[0].poll()
        if not s.ok:
            out["outcome"] = "HOST DID NOT START: " + (s.toast or s.get("btmsg") or s.title)
            return out
        host_name = next((r["value"] for r in s.rows if r["label"] == "VISIBLE AS"), "")
        out["host_name"] = host_name
        mark("host_waiting")
        guest.press_row("JOIN")
        watches[1].poll()
        mark("join_started")
        picked = False
        end = time.time() + find_timeout
        while time.time() < end and not picked:
            g = watches[1].poll()
            watches[0].poll()
            if host_name and g.route_name == "CODE" and g.find(host_name) is not None:
                mark("host_listed")
                guest.select(host_name)
                guest.tap("OK", timeout=2)
                mark("host_picked")
                picked = True
            time.sleep(0.25)
        if not picked:
            out["outcome"] = f"HOST NOT LISTED in {find_timeout:.0f} s"
            out["screens"] = [w.texts[-1] for w in watches if w.texts]
            return out
        approved = set()
        end = time.time() + total_timeout
        while time.time() < end:
            ss = [w.poll() for w in watches]
            for u, s in zip((host, guest), ss):
                for t in (s.toast, s.get("btmsg")):
                    if t and t not in out.setdefault("toasts", []):
                        out["toasts"].append(t)
                        mark("toast_" + ("host" if u is host else "guest"))
                if s.sas and u.name not in out["sas"]:
                    out["sas"][u.name] = s.sas
                    mark("digits_" + ("host" if u is host else "guest"))
            if len(out["sas"]) == 2 and len(approved) < 2:
                a, b = out["sas"][host.name], out["sas"][guest.name]
                out["digits_match"] = a == b
                for u, s in zip((host, guest), ss):
                    if u.name in approved:
                        continue
                    if s.get("sas_state") == "3":      # CHECK: only then OCT+ means SAME
                        u.tap("OK" if a == b else "BACK", expect_change=False)
                        approved.add(u.name)
                        mark("approved_" + ("host" if u is host else "guest"))
            if all(s.linked and s.num("fml") for s in ss):
                out["outcome"] = "linked"
                mark("linked")
                break
            bad = [s for s in ss if s.title.upper() == "NOT PAIRED"]
            if bad:
                out["outcome"] = bad[0].status or "NOT PAIRED"
                mark("failed")
                break
            time.sleep(0.25)
        else:
            out["outcome"] = "NO RESULT in %.0f s" % total_timeout + (" (" + "; ".join(out.get("toasts", [])) + ")" if out.get("toasts") else "")
        for w in watches:
            w.poll()
    except Exception as e:
        out["outcome"] = f"ERROR {type(e).__name__}: {e}"
    out["screens"] = [x for w in watches for x in w.texts]
    out["screens"].sort(key=lambda x: x["t"])
    return out


def pairtest(a, b, n, swap, rec_path):
    rec = Recorder(rec_path)
    midi, units = open_units([a, b], rec)
    ua, ub = units
    log = Logger(units, rec)
    log.start()
    results = []
    try:
        order = [(ua, ub)] * n + ([(ub, ua)] * n if swap else [])
        for i, (host, guest) in enumerate(order):
            r = pair_once(host, guest, rec)
            r["run"] = i + 1
            results.append(r)
            rec.write(kind="result", **{k: v for k, v in r.items() if k != "screens"})
            print(f"run {i + 1}: host {host.name} guest {guest.name}: {r['outcome']}  times {r['times']}  "
                  f"digits {r.get('sas')} match={r.get('digits_match')}", flush=True)
            for s in r["screens"][-6:]:
                print(f"    t+{s['t']:>6}s {s['unit']}: " + s["text"].replace("\n", "\n        "), flush=True)
    finally:
        log.stop()
        for u in units:
            try:
                leave_session(u)
            except Exception:
                pass
        close_units(midi, units)
    ok = sum(r["outcome"] == "linked" for r in results)
    print(f"\npairtest: {ok} of {len(results)} runs linked; log {rec_path}")
    for r in results:
        print(f"  run {r['run']} {r['host'][-12:]}->{r['guest'][-12:]}: {r['outcome']} "
              f"(linked at {r['times'].get('linked', '-')} s)")
    return 0 if ok == len(results) else 1


# Counter deltas over the run. drops: PCM frames the tap rejected (PCM ring full: the encoder fell behind);
# drop_events: those rejections (32-frame blocks), each an audible splice. full: encodes that found the SBC queue
# at its cap; since hpfix each is followed by shed (one whole packet, 512 frames at 4 x 128) and shed_events counts
# those discards, each an audible splice. early: SDK polls before a whole packet was queued (not a glitch).
# low_frames: SBC frames sent below the negotiated bitpool (rate match, no splice).
PH_KEYS = ("drops", "full", "early", "dma_late", "packets", "halves")
PH_NEW = ("drop_events", "shed", "shed_events", "low_frames")


def phones_summary(samples):
    ps = [x["phones"] for x in samples if x.get("phones")]
    if len(ps) < 2:
        return {"error": "fewer than two samples with a headphone section"}
    act = [p for p in ps if p["active"]]
    a, z = (act[0], act[-1]) if len(act) >= 2 else (ps[0], ps[-1])
    secs = max(0.001, (z["hp_now"] - a["hp_now"]) / 1000)
    out = {"seconds": round(secs, 1), "samples": len(ps), "streaming_samples": len(act), "label": z["label"]}
    for k in PH_KEYS:
        out[k] = z[k] - a[k]
    out["packets_per_s"] = round(out["packets"] / secs, 1)
    out["halves_per_s"] = round(out["halves"] / secs, 1)
    pool = act or ps
    out["pull_ms_max"] = max(p["pull_max_ms"] for p in pool)
    out["pull_ms_seen_max"] = max(p["pull_ms"] for p in pool)
    out["gap_ms_max"] = max(p["gap_ms"] for p in pool)
    out["encode_us_max"] = max(p["encode_us"] for p in pool)
    out["render_us_max"] = max(p["mix_q_us"] for p in pool)
    out["render_load_pct_max"] = max(p["cpu_q8"] for p in pool) * 100 // 256
    out["render_load_pct_mean"] = sum(p["cpu_q8"] for p in pool) * 100 // 256 // len(pool)
    out["pcm_queue_max"], out["sbc_queue_max"] = max(p["pcm_max"] for p in pool), max(p["sbc_max"] for p in pool)
    out["rssi_min"] = min((p["rssi"] for p in pool if p["rssi"] != -127), default=None)
    out["radio_slice_ms_max"] = max(p["radio_ms"] for p in pool)
    if "bitpool" in z:                       # hpfix firmware: rate match and whole-packet discards
        for k in PH_NEW:
            out[k] = z[k] - a[k]
        out["splices"] = out["drop_events"] + out["shed_events"]
        out["bitpool_max"] = max(p["bitpool"] for p in pool)
        out["bitpool_min"] = min(p["bitpool_min"] for p in pool if p["active"]) if act else None
        out["low_frames_pct"] = round(100 * out["low_frames"] / max(1, 4 * out["packets"]), 1)
        out["queue_ms_max"] = max(p["queue_max_ms"] for p in pool)
        out["tx_level"] = z.get("tx_level")
    return out


def verdict(s):
    hints = []
    if s.get("error"):
        return s["error"]
    if s.get("shed_events") or s["full"] or s["pull_ms_max"] > 200:
        hints.append("SINK/RADIO: the headset stopped pulling (full, shed, pull gaps)")
    if s["dma_late"] or s["render_load_pct_max"] > 85:
        hints.append("CPU: the render ran late (dma_late, load)")
    if s["drops"]:
        hints.append("CPU: the encoder service was late (drops: PCM ring overflowed)")
    if s.get("low_frames"):
        hints.append(f"rate match: {s['low_frames_pct']}% of frames below the negotiated bitpool "
                     f"(min {s['bitpool_min']})")
    return "; ".join(hints) or "clean"


def phonestest(port, seconds, play, rec_path):
    rec = Recorder(rec_path)
    midi, (u,) = open_units([port], rec)
    out = {"unit": u.name, "steps": []}

    def step(msg, s=None):
        out["steps"].append(msg)
        print(f"[{time.strftime('%H:%M:%S')}] {msg}", flush=True)
        if s is not None:
            print("    " + s.brief().replace("\n", "\n    "), flush=True)
        rec.write(kind="step", unit=u.name, msg=msg, text=s.text if s is not None else "")

    try:
        s = u.home()
        if play and not s.seq:                     # (seq: PLAY toggles the sequencer, also while it is held silent)
            s = u.tap("PLAY", expect_change=False)
            end = time.time() + 5
            while not u.screen().play and time.time() < end:
                time.sleep(0.2)
            step(f"playback {'started' if u.screen().play else 'DID NOT START'}", u.screen())
        else:
            step(f"playback {'already running' if s.seq else 'not requested'}")
        s = u.nav(["HEADPHONES"])
        step("MENU > HEADPHONES", s)
        s = u.settle(timeout=3)
        if s.find("DISCONNECT") is None:
            conn = s.find("CONNECT")
            if conn is None and (s.find("PAIR NEW") is not None or s.title.upper() == "PAIR HEADPHONES"):
                step("NEEDS PAIRING: no saved headset (put it in pairing mode, then PAIR NEW > SCAN)", s)
                out["result"] = "needs pairing"
                return finish(u, midi, out, rec, None, 2)
            if conn is not None:
                s = u.press_row("CONNECT")
                step("CONNECT pressed", s)
            end = time.time() + 45
            last = ""
            while time.time() < end:
                s = u.screen()
                if s.status != last:
                    last = s.status
                    step(f"headphones page: {s.title} / {s.status}", s)
                if s.title.upper() == "HEADPHONES" and s.find("RETRY") is not None:
                    out["result"] = f"connect failed: {s.status}"
                    return finish(u, midi, out, rec, None, 3)
                if s.status.upper() == "CAN YOU HEAR IT?" or s.num("stream"):
                    break
                time.sleep(0.4)
            else:
                out["result"] = "connect timed out"
                return finish(u, midi, out, rec, None, 3)
            if s.status.upper() == "CAN YOU HEAR IT?":
                s = u.press_row("DONE")
                step("DONE pressed", s)
        else:
            step("headset already connected", s)
        log = Logger([u], rec, interval=1.0)
        log.start()
        t_end = time.time() + seconds
        step(f"logging the phones section every second for {seconds} s")
        while time.time() < t_end:
            time.sleep(1)
            p = (log.samples[u.name] or [{}])[-1].get("phones")
            if p:
                print(f"  {int(time.time() - (t_end - seconds)):>4}s active={p['active']} pull {p['pull_ms']}/{p['pull_max_ms']} ms "
                      f"drops {p['drops']} full {p['full']} late {p['dma_late']} load {p['cpu_q8'] * 100 // 256}% "
                      f"rssi {p['rssi']}" + (f" bitpool {p['bitpool']}/{p['bitpool_min']} q {p['queue_ms']} ms "
                                             f"shed {p['shed_events']} drop_ev {p['drop_events']}"
                                             if 'bitpool' in p else ''), flush=True)
        log.stop()
        summary = phones_summary(log.samples[u.name])
        summary["verdict"] = verdict(summary)
        out["summary"] = summary
        out["result"] = "done"
        print("\nsummary:", json.dumps(summary, indent=2))
        rec.write(kind="summary", unit=u.name, summary=summary)
        return finish(u, midi, out, rec, summary, 0)
    except Exception as e:
        out["result"] = f"ERROR {type(e).__name__}: {e}"
        print(out["result"], file=sys.stderr)
        return finish(u, midi, out, rec, None, 1)


def finish(u, midi, out, rec, summary, code):
    print("result:", out.get("result"))
    close_units(midi, [u])
    return code


# ---- command line
def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list")
    p = sub.add_parser("screen")
    p.add_argument("port")
    p.add_argument("--json", action="store_true")
    p.add_argument("--raw", action="store_true")
    for name in ("tap", "down", "up"):
        p = sub.add_parser(name)
        p.add_argument("port")
        p.add_argument("key")
        p.add_argument("--hold", type=int, help="tap: ms the key stays down (default 120; MENU 900)")
    p = sub.add_parser("turn")
    p.add_argument("port")
    p.add_argument("knob")
    p.add_argument("n", type=int)
    p = sub.add_parser("nav")
    p.add_argument("port")
    p.add_argument("rows", nargs="+")
    p = sub.add_parser("pairtest")
    p.add_argument("--a", required=True, help="unit A (first host)")
    p.add_argument("--b", required=True, help="unit B (first guest)")
    p.add_argument("-n", type=int, default=3, help="runs per role order (default 3)")
    p.add_argument("--no-swap", action="store_true", help="do not repeat with the roles swapped")
    p.add_argument("--log", default=time.strftime("pairtest-%Y%m%d-%H%M%S.jsonl"))
    p = sub.add_parser("phonestest")
    p.add_argument("port")
    p.add_argument("--seconds", type=int, default=120)
    p.add_argument("--no-play", action="store_true", help="do not start playback (it runs already)")
    p.add_argument("--log", default=time.strftime("phonestest-%Y%m%d-%H%M%S.jsonl"))
    a = ap.parse_args(argv)
    if a.cmd == "list":
        midi = linkdiag.backend("auto")
        ins, outs = midi.ports()
        print("inputs: ", *[f"\n  {i}: {n}" for i, n in enumerate(ins)])
        print("outputs:", *[f"\n  {i}: {n}" for i, n in enumerate(outs)])
        return 0
    if a.cmd == "pairtest":
        return pairtest(a.a, a.b, a.n, not a.no_swap, a.log)
    if a.cmd == "phonestest":
        return phonestest(a.port, a.seconds, not a.no_play, a.log)
    midi, (u,) = open_units([a.port])
    try:
        if a.cmd == "screen":
            s = u.screen()
            print(s.text if a.raw else json.dumps(s.as_dict(), indent=1) if a.json else s.brief())
        elif a.cmd == "tap":
            print(u.tap(a.key, hold=a.hold / 1000 if a.hold else None).brief())
        elif a.cmd == "down":
            print(u.down(a.key).brief())
        elif a.cmd == "up":
            print(u.up(a.key).brief())
        elif a.cmd == "turn":
            print(u.turn(a.knob, a.n).brief())
        elif a.cmd == "nav":
            print(u.nav(a.rows).brief())
    finally:
        midi.close(u.handle)
    return 0


if __name__ == "__main__":
    sys.exit(main())

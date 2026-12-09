# SPDX-License-Identifier: GPL-3.0-only
"""The hands-off rule: the suite never acts on a unit somebody is using.

Two parts.

1. THE GATE (check_units): read-only, runs once per run before anything is written, tapped, joined, installed or played.
   Per unit it reads the remote panel's screen a few times over about a second, the editor INFO and the diagnostics record
   (all existing read-only calls) and refuses the whole run, having changed nothing, when a unit

     PLAYING          the sequencer runs (screen seq / play, editor INFO state.playing)
     SESSION          is in a session or a pairing (linked, fml, guide on the screen): this run has created none yet
     HEADSET          has a headset streaming or opening a media connection (stream, media, diagnostics phones.active)
     PANEL            shows a person at the panel: a menu is open, a key or note is held, a knob turns, or the page,
                      the transport or the link state changed while the gate watched

   PANEL is a proxy. The diagnostics protocol has no last-input time: the `input=` / `notes=` / `turning=` fields of the
   remote panel report only what remote commands injected (remote_input.c), not the scan's real keys, and nothing else on
   the wire is a counter of hand input. A person who touched the panel a minute ago and left a main screen is not seen.
   --units-free is how the owner says the units are free; ask, do not guess.

   --units-free overrides SESSION and PANEL (a stale session the owner no longer uses, a unit left in a menu). It never
   overrides PLAYING or HEADSET: a playing unit is refused either way. A unit that cannot be read is refused too.

2. OWNERSHIP (Ownership): what this run started, by role. The test may stop only playback it started (PLAY pressed on a
   stopped unit by Unit.tap, or a guest following a host this run started) and leave only a session it created (link()).
   Units.stop_if_playing, the silence guard, the cleanup and the test bodies all ask. Anything else is left exactly as found."""
import time

POLLS = 4                      # screen reads per unit ...
GAP_S = 0.35                   # ... this far apart: the window in which a change counts as a person
OVERRIDABLE = ("session", "panel")                   # what --units-free may wave through
HEADSET_LABELS = ("STREAMING", "AUDIO PAUSED", "START AUDIO")


class Busy(RuntimeError):
    """a unit is in use (or cannot be shown to be free): findings is [{'unit', 'port', 'reasons': [(code, text)], ...}]"""

    def __init__(self, message, findings):
        super().__init__(message)
        self.findings = findings


class NotOwned(RuntimeError):
    """the test was about to stop or leave something it did not start"""


class Ownership:
    """what this run started. Keyed by role ('A', 'B'), so it survives a re-opened rig (a unit that restarted)."""

    def __init__(self):
        self.played = set()        # roles on which this run pressed PLAY while stopped
        self.sessions = set()      # roles this run put into a session (link())

    def started_play(self, role):
        self.played.add(role)

    def claim_session(self, *roles):
        self.sessions.update(roles)

    def may_stop(self, role):
        """True for playback this run started: on that unit, or on a unit that follows one this run started"""
        if role in self.played:
            return True
        return role in self.sessions and any(r in self.played for r in self.sessions if r != role)

    def may_leave(self, role):
        return role in self.sessions


# ---- reading
def activity_key(s):
    """what a person changes by touching a panel; toast, hp label and counters are left out (they move on their own)"""
    return (s.menu, s.get("home"), s.get("page"), s.get("route"), s.get("input"), s.get("notes"), s.get("turning"),
            s.seq, s.play, s.lead, s.linked, s.get("fml"))


def read_unit(u, polls=POLLS, gap=GAP_S, sleep=time.sleep):
    """the read-only picture of one unit: {'screens': [Screen], 'info': state dict, 'diag': subset}. Raises whatever the
    unit raises (a timeout is a reason to refuse, handled by check_units)."""
    screens = [u.screen()]
    info = u.info()["state"]
    d = u.diag()
    for _ in range(polls - 1):
        sleep(gap)
        screens.append(u.screen())
    return {"screens": screens, "info": info, "diag": d}


def judge(read, units_free=False):
    """one unit's reading -> {'reasons': [(code, text)], 'facts': {...}}. code: playing, session, headset, panel, unreadable"""
    scr = read["screens"]
    s, info, d = scr[-1], read["info"], read["diag"]
    reasons = []
    playing = [k for k, v in (("screen seq", max(x.seq for x in scr)), ("screen play", max(x.play for x in scr)),
                              ("editor INFO playing", info.get("playing", 0))) if v]
    if playing:
        reasons.append(("playing", "is PLAYING (" + ", ".join(playing) + ")"))
    sess = [f"{k}={v}" for k, v in (("linked", max(x.linked for x in scr)), ("fml", max(x.num("fml") for x in scr)),
                                    ("guide", max(x.num("guide") for x in scr))) if v]
    if sess:
        reasons.append(("session", "is in a SESSION or a pairing (" + ", ".join(sess) + "): not one this run created"))
    ph = d.get("phones") or {}
    head = [f"{k}={v}" for k, v in (("stream", max(x.num("stream") for x in scr)), ("media", max(x.num("media") for x in scr)),
                                    ("phones.active", ph.get("active", 0))) if v]
    if s.get("hp") in HEADSET_LABELS and not head:
        head.append(f"hp={s.get('hp')}")
    if head:
        reasons.append(("headset", "has a HEADSET streaming or opening audio (" + ", ".join(head) + ")"))
    panel = []
    if any(x.menu for x in scr):
        panel.append(f"a menu is open (menu={max(x.menu for x in scr)})")
    for x in scr:
        inp = x.get("input", "")
        if "B" in inp or x.num("notes") or x.turning:
            panel.append(f"keys held or a knob turning (input={inp} notes={x.get('notes')} turning={x.get('turning')})")
            break
    if len({activity_key(x) for x in scr}) > 1:
        panel.append("the page, transport or link changed while watched")
    if panel:
        reasons.append(("panel", "shows PANEL ACTIVITY (" + "; ".join(panel) + ")"))
    facts = {"seq": s.seq, "play": s.play, "info_playing": info.get("playing"), "lead": s.lead, "linked": s.linked,
             "fml": s.num("fml"), "guide": s.num("guide"), "stream": s.num("stream"), "media": s.num("media"),
             "hp": s.get("hp"), "phones_active": ph.get("active"), "menu": s.menu, "page": s.get("page"),
             "toast": s.get("toast"), "diag_role": d.get("role"), "diag_connected": d.get("connected"),
             "diag_pairing": d.get("pairing"), "uptime_ms": d.get("now"), "polls": len(scr)}
    return {"reasons": reasons, "facts": facts}


def check_units(units, units_free=False, log=lambda m: None, rec=None, polls=POLLS, gap=GAP_S, sleep=time.sleep):
    """the gate. Returns the record {'ok', 'units_free', 'units': {...}, 'overridden': [...]}; raises Busy when a unit
    is playing, has a headset streaming, cannot be read, or (without units_free) is in a session or shows panel activity.
    Sends nothing but read-only requests. `rec` (a Recorder or Log.recorder()) gets the record whatever the outcome."""
    out, findings, overridden = {}, [], []
    for u in units:
        name = getattr(u, "name", None) or str(u)
        try:
            j = judge(read_unit(u, polls, gap, sleep), units_free)
        except Exception as e:
            j = {"reasons": [("unreadable", f"could not be read ({type(e).__name__}: {e}); a unit that cannot be shown "
                                            f"free is not touched")], "facts": {}}
        blocking = [r for r in j["reasons"] if r[0] not in OVERRIDABLE or not units_free]
        waved = [r for r in j["reasons"] if r not in blocking]
        out[name] = {"reasons": [c for c, _ in j["reasons"]], "facts": j["facts"], "overridden": [c for c, _ in waved]}
        if waved:
            overridden.append({"unit": name, "codes": [c for c, _ in waved]})
            log(f"{name}: --units-free: {', '.join(t for _, t in waved)} (allowed)")
        if blocking:
            findings.append({"unit": name, "port": getattr(getattr(u, "pp", None), "in_name", None),
                             "reasons": blocking})
    record = {"ok": not findings, "units_free": bool(units_free), "units": out, "overridden": overridden}
    if rec is not None:
        try:
            rec.write(kind="gate", **record)
        except Exception:
            pass
    if findings:
        raise Busy(refusal(findings, units_free), findings)
    log("hands-off gate: no unit is playing, in a session, streaming to a headset or being used"
        + (" (--units-free: a stale session / panel activity would have been allowed)" if units_free else ""))
    return record


def refusal(findings, units_free=False):
    lines = ["HANDS-OFF GATE: a unit is in use. The run is stopped before anything was sent that changes a unit: no key, "
             "knob, session, install or playback."]
    for f in findings:
        lines.append(f"  {f['unit']}: " + "; ".join(t for _, t in f["reasons"]))
    if any(c not in OVERRIDABLE for f in findings for c, _ in f["reasons"]):
        lines.append("Playing, a headset stream or an unreadable unit are never overridden: stop it on the unit (or ask "
                     "the owner to), then run again.")
    else:
        lines.append("If the owner confirms the units are free, run again with --units-free (it lets the test leave a "
                     "stale session and ignore panel activity; it never overrides a unit that is playing).")
    return "\n".join(lines)

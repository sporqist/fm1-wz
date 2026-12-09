# SPDX-License-Identifier: GPL-3.0-only
"""The silence guard: people are sleeping. Nothing that can render audio is sent to a unit until this passed for it.

What it reads from each unit (the remote panel's screen text, no sound involved):

  MENU > AUDIO OUTPUT   ROUTE must read DIGITAL ONLY and the status line ANALOGUE OFF ("USB + BT / ANALOGUE OFF"):
                        the speaker and the jack are muted (wz_panel.c, speaker_mode() SPEAKER_DIGITAL_ONLY). The other
                        routes (MUTE WITH BT, PLAY WITH BT) can put sound on the speaker or the jack, so they abort.
  MENU > HEADPHONES     when a headset is connected (a K1 VOLUME row, or media / stream = 1 on any screen) its volume is
                        set to 0 with K1 (wz_phones.c: K1 VOLUME, shown as n/127; headphone_radio_volume()) and read
                        back. A headset that reports N/A (the master sets the local mix) or UNKNOWN cannot be silenced
                        from here and aborts. With no headset connected there is no volume to set: DIGITAL ONLY leaves
                        only USB audio, which goes to the computer, not the room.

The guard is the first thing every test runs, and again after anything that restarts a unit: Unit.audible_tap() checks the
unit's uptime against the one seen at the check, and a unit that restarted loses its silent mark (a reinstall or a crash
reboot can come back with other settings). ensure_silent() only changes a setting with fix=True (--fix-route): the ROUTE
row to DIGITAL ONLY. The headset volume is always lowered, never raised."""
import re
import time

ROUTE_OK = "DIGITAL ONLY"
SOUND_OK = False                                          # --sound-ok: the owner wants to hear; route and volume are left as set
VOL_WAIT_S = 4.0                                          # how long to wait for the headset to report the lowered volume
VOL_RE = re.compile(r"^(\d+)\s*/\s*127$")


class Unsilent(RuntimeError):
    """the unit cannot be shown silent: the test must not play anything"""


def route_verdict(s):
    """s: the AUDIO OUTPUT page as a Screen. {'ok', 'route', 'status', 'why'}"""
    row = next((r for r in s.rows if r["label"].upper() == "ROUTE"), None)
    route = row["value"].strip().upper() if row else ""
    analog_off = "ANALOGUE OFF" in s.status.upper()
    why = []
    if s.title.upper() != "AUDIO OUTPUT":
        why.append(f"page is {s.title!r}, not AUDIO OUTPUT")
    if route != ROUTE_OK:
        why.append(f"ROUTE is {route or 'unreadable'!r}, not {ROUTE_OK}")
    if not analog_off:
        why.append(f"status {s.status!r} does not say ANALOGUE OFF")
    return {"ok": not why, "route": route, "status": s.status, "why": "; ".join(why)}


def volume_of(s):
    """the K1 VOLUME row's value: an int 0..127, 'N/A', 'UNKNOWN' or None when there is no such row"""
    i = s.find("K1 VOLUME")
    if i is None:
        return None
    v = next(r["value"] for r in s.rows if r["i"] == i).strip().upper()
    m = VOL_RE.match(v)
    return int(m.group(1)) if m else v


def phones_verdict(s):
    """s: the HEADPHONES page. live: a headset is connected (or streaming). ok: nothing can come out of it."""
    live = volume_of(s) is not None or s.get("media") == "1" or s.get("stream") == "1"
    vol = volume_of(s)
    ok = (not live) or vol == 0
    why = ""
    if live and vol is None:
        why = "a headset is connected but the page shows no K1 VOLUME row"
    elif live and vol != 0:
        why = f"headset volume is {vol}"
    return {"live": live, "volume": vol, "ok": ok, "why": why, "stream": s.get("stream"), "media": s.get("media")}


def set_route_digital(u):
    """--fix-route: ROUTE row, K1 to the right until it reads DIGITAL ONLY (the last of the three)"""
    s = u.nav(["AUDIO OUTPUT"])
    s = u.select("ROUTE")
    for _ in range(3):
        v = route_verdict(u.settle(timeout=3))
        if v["ok"]:
            return v
        u.turn("K1", 1)
        time.sleep(0.4)
    return route_verdict(u.settle(timeout=3))


def lower_phones(u, log=lambda m: None, tries=6):
    """HEADPHONES page: K1 down until the volume reads 0/127. The verdict of the last read."""
    s = u.nav(["HEADPHONES"])
    s = u.settle(timeout=3)
    v = phones_verdict(s)
    for _ in range(tries):
        if v["ok"] or not v["live"] or not isinstance(v["volume"], int):
            break
        log(f"{u.name}: headset volume {v['volume']}/127, turning K1 down")
        u.turn("K1", -100)
        end = time.time() + VOL_WAIT_S
        while time.time() < end:
            s = u.settle(timeout=1)
            v = phones_verdict(s)
            if v["ok"]:
                break
            time.sleep(0.3)
    return v


def ensure_silent(u, fix=False, log=lambda m: None):
    """the guard for one unit. Returns the record that goes into the log; raises Unsilent when it cannot pass.
    Sets u.silent_ok (and the uptime baseline) only on success."""
    u.silent_ok = False
    rec = {"unit": u.role, "name": u.name}
    s = u.stop_if_playing()                                   # stops only playback this run started (units.Unit)
    rec["stopped_first"] = not s.seq
    if s.seq:
        raise Unsilent(f"{u.name}: playing, and not stopped by this run (it is not ours to stop); nothing will be sent")
    s = u.nav(["AUDIO OUTPUT"])
    s = u.settle(timeout=3)
    rv = route_verdict(s)
    if SOUND_OK:                                              # nothing is changed: playback was stopped, that is all
        u.home()
        rec["route"] = rv
        rec["sound_ok"] = True
        d = u.diag()
        u.last_now = d["now"]
        u.silent_ok = True
        rec["uptime_ms"] = d["now"]
        log(f"{u.name}: sound allowed (--sound-ok): route {rv['route']}, headset volume left as set")
        return rec
    if not rv["ok"] and fix:
        log(f"{u.name}: route is {rv['route']!r}; --fix-route sets DIGITAL ONLY")
        rv = set_route_digital(u)
        rec["route_fixed"] = rv["ok"]
    rec["route"] = rv
    if not rv["ok"]:
        u.home()
        raise Unsilent(f"{u.name}: AUDIO OUTPUT is not digital-only ({rv['why']}). Set MENU > AUDIO OUTPUT > ROUTE to "
                       f"DIGITAL ONLY, or run with --fix-route")
    pv = lower_phones(u, log)
    rec["phones"] = pv
    if not pv["ok"]:
        u.home()
        raise Unsilent(f"{u.name}: headset not silent ({pv['why']}, volume {pv['volume']!r})")
    u.home()
    d = u.diag()
    u.last_now = d["now"]
    u.silent_ok = True
    rec["uptime_ms"] = d["now"]
    log(f"{u.name}: silent (route {rv['route']}, headset {'volume 0' if pv['live'] else 'not connected'})")
    return rec


def guard(units, fix=False, log=lambda m: None):
    """every unit; all or nothing: one failure revokes the others"""
    recs = []
    try:
        for u in units:
            recs.append(ensure_silent(u, fix, log))
    except Exception:
        for u in units:
            u.silent_ok = False
        raise
    return recs

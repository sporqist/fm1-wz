# SPDX-License-Identifier: GPL-3.0-only
"""Which MIDI port is which FM-1. Every hardware test gets its units from here and from nowhere else.

A port's name says nothing. On Windows two units both appear as "WZ FM-1"; the inputs are numbered "WZ FM-1 0/1" and
the outputs "WZ FM-1 1/2" because the GS Wavetable synth takes an output slot, so "the output with the same name"
is the wrong unit. So:

1. PAIRING. Every candidate input is opened with every candidate output, one pair at a time, and an editor INFO with a
   fresh sequence number is sent on the output. The input that answers with that number is the output's partner. The
   pairing is measured, never inferred from names or indices. (Only ports whose names look like an FM-1 are tried;
   the GS Wavetable synth and other gear never get a byte.)
2. IDENTITY. The INFO answer says what firmware it is (version, protocol minor, capability bits, knob counts); the
   diagnostics record (WZ_LINK_DIAG builds) gives the radio address. That address is the Bluetooth address, a property
   of the unit; it reads 00:00:00:00:00:00 while the radio is down, so a unit that shows zeros is made to open a
   HOST page for a moment (nothing is sent over the air that pairing would not send) and cancelled again.
3. ROLES. The roles file maps A and B to those addresses (tools/hwtest/roles.json, else roles.example.json). A is the
   unit whose address is listed; B is the other one. Port names and indices play no part, so a re-enumeration that
   swaps them changes nothing.

Flash JEDEC ids (A = 0x856014, B = 0xB36014) are the other fingerprint the project knows, but no protocol reports them
(only the loader does), so they are not used here.

Unit extends fm1_remote.Remote with the editor protocol on the same port and with the silence rule: anything that can
make the unit render sound goes through audible_tap() / audible_down(), which refuse unless silence.ensure_silent()
passed for this unit and the unit has not rebooted since."""
import json
import re
import sys
import threading
import time
from collections import namedtuple
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE))
import edproto  # noqa: E402
import fm1_remote  # noqa: E402
import handsoff  # noqa: E402
import linkdiag  # noqa: E402

MATCH = linkdiag.MATCH                       # "hortator", "wz fm-1", "fm-1"
NO_MAC = "00:00:00:00:00:00"
UPDATE_NAME = re.compile(r"update", re.I)    # a port in update mode (the loader) is never asked


class SilenceError(RuntimeError):
    """the unit was not verified silent (or restarted since): nothing that renders audio may be sent"""


class EdError(RuntimeError):
    def __init__(self, cmd, rc, detail, msg):
        super().__init__(f"editor cmd {cmd}: rc {rc} ({edproto.RC_NAMES.get(rc, rc)}) detail {detail} {msg}".strip())
        self.cmd, self.rc, self.detail, self.msg = cmd, rc, detail, msg


def looks_like_fm1(name):
    n = name.lower()
    return any(m in n for m in MATCH) and not UPDATE_NAME.search(n)


PortPair = namedtuple("PortPair", "in_index in_name out_index out_name info")


# ---- 1. pairing
def probe(midi, in_index, out_index, seq, timeout=0.8):
    """one input with one output: INFO on the output; the INFO reply (EdReply) on the input, else None"""
    got = []
    cv = threading.Condition()

    def sink(sysex):
        r = edproto.parse(sysex)
        if r is not None and r.cmd == edproto.INFO and r.seq == seq:
            with cv:
                got.append(r)
                cv.notify_all()

    handle = midi.open(in_index, out_index, sink)
    try:
        midi.send(handle, edproto.frame(edproto.INFO, seq))
        with cv:
            cv.wait_for(lambda: got, timeout)
    finally:
        midi.close(handle)
    return got[0] if got else None


def discover(midi, log=lambda m: None, timeout=0.8, settle=0.15):
    """[PortPair], by measurement. Each output is claimed by the first input that answers a query sent on it."""
    ins, outs = midi.ports()
    cin = [i for i, n in enumerate(ins) if looks_like_fm1(n)]
    cout = [j for j, n in enumerate(outs) if looks_like_fm1(n)]
    log(f"candidate inputs {[ins[i] for i in cin]}, outputs {[outs[j] for j in cout]}; "
        f"ignored: {[n for n in ins + outs if not looks_like_fm1(n)]}")
    pairs, claimed, seq = [], set(), 0
    for i in cin:
        for j in cout:
            if j in claimed:
                continue
            seq = seq % 126 + 1                                  # a different number for every probe
            try:
                r = probe(midi, i, j, seq, timeout)
            except Exception as e:                               # a port that cannot be opened (busy: close the editor)
                log(f"  in {i} {ins[i]!r} / out {j} {outs[j]!r}: cannot open ({e})")
                continue
            time.sleep(settle)
            if r is None:
                log(f"  in {i} {ins[i]!r} / out {j} {outs[j]!r}: no answer")
                continue
            if r.rc != 0:
                log(f"  in {i} {ins[i]!r} / out {j} {outs[j]!r}: INFO refused rc {r.rc}")
                continue
            try:
                info = edproto.parse_info(r.body)
            except ValueError as e:
                log(f"  in {i} / out {j}: INFO unreadable ({e})")
                continue
            if info["magic"] != "HORTATOR":
                log(f"  in {i} / out {j}: not a Hortator ({info['magic']!r})")
                continue
            log(f"  in {i} {ins[i]!r} <-> out {j} {outs[j]!r}: Hortator {info['firmware']}")
            pairs.append(PortPair(i, ins[i], j, outs[j], info))
            claimed.add(j)
            break
    return pairs


# ---- the unit
class Unit(fm1_remote.Remote):
    """one FM-1: the remote panel (fm1_remote.Remote), the editor protocol, the silence rule"""

    def __init__(self, midi, pp, rec=None, role="?"):
        self._ed_cv = threading.Condition()
        self._ed_in = []
        self.pushes = []
        self.role, self.pp = role, pp
        self.ident = {}
        self.silent_ok = False
        self.last_now = None
        self.own = handsoff.Ownership()          # replaced by the rig's, shared by both units
        self._seq = 0
        super().__init__(midi, f"{role}:{pp.in_name}", pp.in_index, pp.out_index, rec)

    def sink(self, sysex):
        r = edproto.parse(sysex)
        if r is not None:
            with self._ed_cv:
                if r.seq == 0x7F:
                    self.pushes.append(r)
                    del self.pushes[:-50]
                else:
                    self._ed_in.append(r)
                    del self._ed_in[:-8]
                self._ed_cv.notify_all()
            return
        super().sink(sysex)

    # ---- editor protocol
    def ed(self, cmd, args=b"", timeout=0.6, tries=3, ok=True):
        """one editor request; the EdReply. ok: raise EdError unless rc 0. A retry keeps its sequence number."""
        self._seq = self._seq % 126 + 1
        seq, data = self._seq, edproto.frame(cmd, self._seq, args)
        for _ in range(tries):
            with self._ed_cv:
                self._ed_in.clear()
            with self.send_lock:
                self.midi.send(self.handle, data)
            with self._ed_cv:
                hit = self._ed_cv.wait_for(lambda: any(r.cmd == cmd and r.seq == seq for r in self._ed_in), timeout)
                r = next((r for r in self._ed_in if r.cmd == cmd and r.seq == seq), None) if hit else None
            if r is not None:
                if ok and r.rc != 0:
                    raise EdError(cmd, r.rc, r.detail, r.msg)
                return r
        raise TimeoutError(f"{self.name}: no editor answer to command {cmd} (busy updating, or not a Hortator 1.0+)")

    def info(self):
        return edproto.parse_info(self.ed(edproto.INFO).body)

    def state(self):
        return self.info()["state"]

    def selected_track(self):
        """the selected track, read with DUMP (its reply names the track). SELECT, even without an argument, is a write
        command: a guest in a session refuses it with rc 6 BUSY "LEAVE SESSION" (editor.c ed_handle); DUMP is a read."""
        return self.dump()["track"]

    def select_track(self, track):
        """SELECT a track (a write: refused on a guest in a session)"""
        return edproto.parse_select(self.ed(*edproto.req_select(track)).body)

    def dump(self, track=edproto.NONE7):
        return edproto.parse_dump(self.ed(*edproto.req_dump(track)).body)

    def steps(self, var=0, track=0, slot=edproto.NONE7):
        return edproto.parse_steps(self.ed(*edproto.req_steps(slot, var, track)).body)

    def locks(self, track):
        """every lock-bank event of a track (pages of the reply followed)"""
        out, first = [], 0
        while True:
            d = edproto.parse_locks(self.ed(*edproto.req_locks(track, first)).body)
            out += d["events"]
            first += len(d["events"])
            if not d["events"] or first >= d["total"]:
                return out

    def backup_list(self):
        return edproto.parse_backup_list(self.ed(edproto.BACKUP_LIST, timeout=1.5).body)

    def backup_read(self, entry):
        """one backup object whole; its CRC-32 is checked"""
        import zlib
        data = bytearray()
        for off in range(0, entry.size, 256):
            p = edproto.parse_backup_piece(self.ed(*edproto.req_backup_get(entry.obj, off, entry.seq), timeout=1.0).body)
            data += p["data"]
        if len(data) != entry.size or zlib.crc32(bytes(data)) != entry.crc:
            raise EdError(edproto.BACKUP_GET, 0, 25, f"object {entry.obj}: size or CRC-32 mismatch after reading")
        return bytes(data)

    def restore_project(self, slot, parts):
        for cmd, args in edproto.restore_requests(slot, parts):
            commit = args[:1] == b"\x02"
            try:
                self.ed(cmd, args, timeout=3.0 if commit else 1.0)
            except Exception:
                try:
                    self.ed(edproto.RESTORE, bytes([3]), timeout=1.0, ok=False)     # ABORT: nothing written
                except Exception:
                    pass
                raise

    # ---- diagnostics
    def uptime_ms(self):
        return self.diag()["now"]

    def radio_mac(self):
        return self.diag()["mac"]

    # ---- the silence rule
    def assert_silent(self):
        if not self.silent_ok:
            raise SilenceError(f"{self.name}: not verified silent (silence.ensure_silent not run, or failed)")
        now = self.uptime_ms()
        if self.last_now is not None and now < self.last_now:
            self.silent_ok = False
            raise SilenceError(f"{self.name}: restarted since the silence check (uptime {now} ms < {self.last_now} ms)")
        self.last_now = now

    def audible_tap(self, key, hold=None, **kw):
        """a key that may render sound (PLAY, note keys, anything while playing): only on a verified silent unit"""
        self.assert_silent()
        return self.tap(key, hold=hold, **kw)

    def audible_down(self, key):
        self.assert_silent()
        return self.down(key)

    def tap(self, key, hold=None, **kw):
        """Remote.tap, with the ownership rule for PLAY: PLAY on a stopped unit starts playback this run owns; PLAY on a
        running unit stops it, which is allowed only for playback this run started (handsoff.NotOwned otherwise)."""
        if str(key).upper() == "PLAY":
            if self.screen().seq:
                if not self.own.may_stop(self.role):
                    raise handsoff.NotOwned(f"{self.name}: playing, and this run did not start it; PLAY (stop) not sent")
            else:
                self.own.started_play(self.role)
        return super().tap(key, hold=hold, **kw)

    def stop_if_playing(self, force=False):
        """stop playback this run started; the screen after. Playback it did not start is left running (the caller sees
        s.seq): the owner's. force=True is the `stop` command, where the user asked for exactly that."""
        s = self.screen()
        if s.seq and (force or self.own.may_stop(self.role)):
            fm1_remote.Remote.tap(self, "PLAY", expect_change=False)
            end = time.time() + 5
            while time.time() < end:
                s = self.screen()
                if not s.seq:
                    break
                time.sleep(0.2)
        return s


# ---- 2. identity
def read_identity(u, log=lambda m: None, bring_up_radio=True):
    """fill u.ident: firmware (INFO), the diagnostics fingerprint and the radio address; the unit's HOST page is opened
    for a moment when the radio is down, and cancelled"""
    info = u.info()
    d = u.diag()
    scr = u.screen()
    mac = d["mac"]
    how = "diagnostics"
    if mac == NO_MAC and bring_up_radio:
        how = "HOST page"
        try:
            fm1_remote.leave_session(u)
            u.press_row("HOST")
            end = time.time() + 15
            while time.time() < end and mac == NO_MAC:
                time.sleep(0.4)
                mac = u.diag()["mac"]
        finally:
            try:
                fm1_remote.leave_session(u)
                u.home()
            except Exception as e:
                log(f"{u.name}: could not cancel HOST ({e})")
    u.ident = {"mac": None if mac == NO_MAC else mac, "how": how, "firmware": info["firmware"], "info": info,
               "diag_version": d["version"], "diag_flags": d["flags"], "reset_fields": len(d.get("reset", {})),
               "phones_fields": len(d.get("phones", {})), "boots": d.get("reset", {}).get("boots"),
               "uptime_ms": d["now"], "remote_ack": scr.get("ack") or None}
    u.last_now = d["now"]
    return u.ident


# ---- 3. roles
DEFAULT_ROLES = HERE / "roles.json"
EXAMPLE_ROLES = HERE / "roles.example.json"


def load_roles(path=None, a_mac=None, b_mac=None):
    """{'A': mac, 'B': mac or None}; the file (or the example next to this module), then --a-mac / --b-mac"""
    p = Path(path) if path else (DEFAULT_ROLES if DEFAULT_ROLES.exists() else EXAMPLE_ROLES)
    roles = {"A": None, "B": None}
    if p.exists():
        roles.update({k: (v.lower() if v else None) for k, v in json.loads(p.read_text()).items() if k in roles})
    if a_mac:
        roles["A"] = a_mac.lower()
    if b_mac:
        roles["B"] = b_mac.lower()
    roles["file"] = str(p)
    return roles


def assign_roles(units, roles):
    """{'A': unit, 'B': unit} by radio address. A is the unit whose address the roles file gives for A; B is the one with
    B's address or, when no B address is listed, the single other unit. A unit that fits neither is an error: guessing
    which unit is which is how the wrong one gets hosted. Raises ValueError."""
    by_mac = {}
    for u in units:
        m = u.ident.get("mac")
        if not m:
            raise ValueError(f"{u.pp.in_name}: no radio address (the HOST page did not bring the radio up)")
        if m in by_mac:
            raise ValueError(f"two units report {m}")
        by_mac[m] = u
    out = {}
    if roles.get("A") in by_mac:
        out["A"] = by_mac.pop(roles["A"])
    if roles.get("B") and roles["B"] in by_mac:
        out["B"] = by_mac.pop(roles["B"])
    rest = list(by_mac.values())
    if rest and "A" in out and "B" not in out and not roles.get("B") and len(rest) == 1:
        out["B"] = rest.pop()
    if rest:
        raise ValueError(f"cannot assign {[u.ident['mac'] for u in rest]} to a role (roles file {roles.get('file')}: "
                         f"A {roles.get('A')}, B {roles.get('B')}); use --a-mac / --b-mac")
    for r, u in out.items():
        u.role = r
        u.name = f"{r}:{u.pp.in_name}"
    return out


# ---- firmware compatibility
def repo_pcount():
    """the knob count of this checkout (web/editor/device_data.json), None when it is not there"""
    try:
        d = json.loads((HERE.parent.parent / "web" / "editor" / "device_data.json").read_text())
        return len(d["P"])
    except Exception:
        return None


def compat(units, expect_firmware=None, expect_pcount=None):
    """{'ok', 'problems', 'info'}: sessions need both units on one firmware (replica protocol RP_VERSION 4 since the
    arp merge, bt_replica.c). RP_VERSION is not on any wire; the editor INFO (version, protocol minor, capability bits,
    knob and global counts, model counts), the diagnostics layout and a session reaching READY (fml=1, checked by the
    pairing test) are what can be compared."""
    problems = []
    rows = {u.role: u.ident for u in units}
    ref = None
    for role, idn in rows.items():
        if not idn.get("remote_ack"):
            problems.append(f"{role}: no remote-panel answer (not a WZ_LINK_DIAG=1 build)")
        if idn["diag_version"] != 1:
            problems.append(f"{role}: diagnostics body version {idn['diag_version']}")
        if ref is None:
            ref = (role, idn)
            continue
        for k in edproto.INFO_SAME:
            if idn["info"][k] != ref[1]["info"][k]:
                problems.append(f"{role} vs {ref[0]}: INFO {k} {idn['info'][k]!r} != {ref[1]['info'][k]!r}")
        for k in ("reset_fields", "phones_fields"):
            if idn[k] != ref[1][k]:
                problems.append(f"{role} vs {ref[0]}: diagnostics {k} {idn[k]} != {ref[1][k]} (different builds)")
    for role, idn in rows.items():
        if expect_firmware and idn["firmware"] != expect_firmware:
            problems.append(f"{role}: firmware {idn['firmware']!r}, expected {expect_firmware!r}")
        if expect_pcount and idn["info"]["pcount"] != expect_pcount:
            problems.append(f"{role}: pcount {idn['info']['pcount']}, expected {expect_pcount}")
    return {"ok": not problems, "problems": problems, "repo_pcount": repo_pcount(),
            "info": {r: dict({k: i["info"][k] for k in edproto.INFO_SAME}, mac=i["mac"], boots=i["boots"])
                     for r, i in rows.items()},
            "note": "RP_VERSION (4 after the arp merge) is not readable; equal INFO and diagnostics layout, and "
                    "fml=1 once linked, are the proof"}


# ---- everything together
class Rig:
    """the opened units by role. Use as a context manager: the ports are closed on the way out, whatever happened."""

    def __init__(self, midi, units, roles, rec, log, args=None, own=None):
        self.midi, self.units, self.roles, self.rec, self.log, self.args = midi, units, roles, rec, log, args
        self.own = own or handsoff.Ownership()
        for u in units.values():
            u.own = self.own

    @property
    def A(self):
        return self.units.get("A")

    @property
    def B(self):
        return self.units.get("B")

    def all(self):
        return [self.units[r] for r in sorted(self.units)]

    def close(self):
        for u in self.all():
            try:
                u.allup()
            except Exception:
                pass
            try:
                self.midi.close(u.handle)
            except Exception:
                pass
        self.units = {}

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def open_rig(args, rec=None, log=print, midi=None, bring_up_radio=True, gate=True, own=None):
    """discover, pair ports with outputs by measurement, HANDS-OFF GATE, identify, assign roles. Raises SystemExit with a
    reason. The gate (handsoff.check_units) is read-only and runs before identity, because identity may open a HOST page on a
    unit whose radio is down. gate=False only for finding the units again after a restart in a run that already passed it."""
    midi = midi or linkdiag.backend("auto")
    pairs = discover(midi, log)
    if not pairs:
        raise SystemExit("no FM-1 answered an editor INFO on any input/output pair "
                         "(close the editor, the installer and linkdiag.py: MIDI ports are exclusive on Windows)")
    units = [Unit(midi, pp, rec) for pp in pairs]
    try:
        if gate:
            handsoff.check_units(units, units_free=bool(getattr(args, "units_free", False)), log=log, rec=rec)
        for u in units:
            read_identity(u, log, bring_up_radio)
        roles = load_roles(getattr(args, "roles", None), getattr(args, "a_mac", None), getattr(args, "b_mac", None))
        mapping = assign_roles(units, roles)
    except Exception as e:
        for u in units:
            try:
                midi.close(u.handle)
            except Exception:
                pass
        raise SystemExit(str(e) if isinstance(e, handsoff.Busy) else f"units: {e}")
    rig = Rig(midi, mapping, roles, rec, log, args, own)
    for r, u in mapping.items():
        log(f"{r}: {u.pp.in_name!r} -> out {u.pp.out_name!r}  radio {u.ident['mac']}  firmware {u.ident['firmware']}")
    return rig


def open_any(rec=None, log=print, midi=None):
    """the `stop` command's rig: every FM-1 that answers, no identity, no roles (named ?1, ?2). For cleaning up when the
    roles cannot be told, which must never stop the units from being stopped."""
    midi = midi or linkdiag.backend("auto")
    units = {}
    for k, pp in enumerate(discover(midi, log), 1):
        u = Unit(midi, pp, rec, role=f"?{k}")
        units[u.role] = u
    return Rig(midi, units, {}, rec, log)


def reopen_rig(rig, timeout=150, wait_s=3.0):
    """after a restart (the USB devices left and came back, maybe under other port indices): close what is open and
    find the units again by measurement. SystemExit if they do not come back within timeout seconds."""
    rig.close()
    end, last = time.time() + timeout, None
    while time.time() < end:
        time.sleep(wait_s)
        try:
            return open_rig(rig.args, rig.rec, rig.log, gate=False, own=rig.own)
        except SystemExit as e:
            last = e
    raise SystemExit(f"units did not come back within {timeout} s: {last}")

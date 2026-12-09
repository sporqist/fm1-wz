# SPDX-License-Identifier: GPL-3.0-only
"""Which MIDI port is which FM-1. Every hardware test gets its units from here and from nowhere else.

The identification itself is tools/fm1_ident.py, shared with the installer (tools/fm1_install.py); read its docstring. In short:

1. PAIRING. Every candidate input is opened with every candidate output, one pair at a time, and the update handshake is sent
   on the output; the input that answers is the output's partner. Measured, never inferred from names or indices (on Windows
   two units are both "WZ FM-1", the inputs numbered 0/1 and the outputs 1/2 behind the GS Wavetable synth). Only ports whose
   names look like an FM-1 are tried. The paired port then gets an editor INFO (the Hortator check, firmware, capability bits).
   An older firmware treats the handshake as update traffic and keeps the editor silent for 10 s, so for units whose reply
   has no id the INFO waits that out (hush_wait).
2. IDENTITY. The handshake reply carries the product and, from the `ident` build on (release and WZ_LINK_DIAG alike), the
   flash JEDEC id (A 0x856014, B 0xB36014) and the unit serial; WZ_LINK_DIAG builds also give the radio address (the
   diagnostics record; it reads 00:00:00:00:00:00 while the radio is down, so a unit that has no other id and shows zeros
   is made to open a HOST page for a moment and cancelled again). A unit whose id says which role it is does not need that.
3. ROLES. The roles file maps A and B to ids (tools/hwtest/roles.json, else roles.example.json): flash id and/or serial and/or
   radio address. A unit has the role whose entry agrees with it on every id it shares. A unit that fits no role, or two, is an
   error: the leftover role is NOT assumed (guessing which unit is which is how the wrong one gets written to). Port names
   and indices play no part, so a re-enumeration that swaps them changes nothing.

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
import fm1_ident as ID  # noqa: E402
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


PortPair = namedtuple("PortPair", "in_index in_name out_index out_name info identity", defaults=[None])
HUSH_S = 10.5          # editor silence after update traffic on a firmware that answers the handshake in ota.c (ED_SILENCE_MS 10 s)


class _Match:
    search = staticmethod(looks_like_fm1)           # the port filter fm1_ident.discover takes: an FM-1's name, not an update port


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


def discover(midi, log=lambda m: None, timeout=0.8, settle=0.15, hush_wait=None):
    """[PortPair], by measurement: fm1_ident.discover pairs the ports by the update handshake (and reads product and ids);
    each pair then answers an editor INFO, which must say Hortator. A unit that does not is absent."""
    found = [f for f in ID.discover(midi, _Match, log, timeout=timeout, tries=2, settle=settle) if not f.identity.loader]
    hush_wait = HUSH_S if hush_wait is None else hush_wait
    if any(not f.identity.id.known for f in found) and hush_wait:
        log(f"a unit without an id (older firmware) keeps the editor silent for {hush_wait} s after the handshake; waiting")
        time.sleep(hush_wait)
    pairs, seq = [], 0
    for f in found:
        seq = seq % 126 + 1                                      # a different number for every probe
        try:
            r = probe(midi, f.in_index, f.out_index, seq, timeout)
        except Exception as e:                                   # a port that cannot be opened (busy: close the editor)
            log(f"  in {f.in_index} {f.in_name!r} / out {f.out_index} {f.out_name!r}: cannot open ({e})")
            continue
        time.sleep(settle)
        if r is None:
            log(f"  in {f.in_index} {f.in_name!r} / out {f.out_index} {f.out_name!r}: no editor answer")
            continue
        if r.rc != 0:
            log(f"  in {f.in_index} {f.in_name!r} / out {f.out_index} {f.out_name!r}: INFO refused rc {r.rc}")
            continue
        try:
            info = edproto.parse_info(r.body)
        except ValueError as e:
            log(f"  in {f.in_index} / out {f.out_index}: INFO unreadable ({e})")
            continue
        if info["magic"] != "HORTATOR":
            log(f"  in {f.in_index} / out {f.out_index}: not a Hortator ({info['magic']!r})")
            continue
        log(f"  in {f.in_index} {f.in_name!r} <-> out {f.out_index} {f.out_name!r}: Hortator {info['firmware']}  {f.identity.id}")
        pairs.append(PortPair(f.in_index, f.in_name, f.out_index, f.out_name, info, f.identity))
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

    def load_slot_panel(self, slot, discard=False, tries=2):
        """LOAD a project slot from the panel, for a unit with NO project loaded (state slot 127), where the editor's CUE is
        refused ("SAVE TO A SLOT FIRST") and G_SLOT / G_LOAD are read-only to the editor. The SAVE key opens the PROJECT page
        (SLOT K1, NAME K2, LOAD K3, SAVE K4): K1 to the slot, then one K3 detent arms and a second within ~1.5 s loads. K4 (the
        page's own write) is never turned. A DISCARD EDITS? question is answered YES only with discard=True.
        The state read back is the verdict: returns it, or raises RuntimeError."""
        letter = "ABCD"[slot]

        def slot_value():
            s = self.settle(timeout=2)
            i = s.find("SLOT")
            return next((r["value"].strip()[:1] for r in s.rows if r["i"] == i), "") if i is not None else ""

        if self.stop_if_playing().seq:
            raise RuntimeError(f"{self.name}: playing; refusing to load")
        for _ in range(tries):
            self.home()
            self.tap("SAVE", expect_change=False)
            time.sleep(0.4)
            s = self.settle(timeout=2)
            if s.find("SLOT") is None or s.find("LOAD") is None:
                continue
            cur = slot_value()
            for _ in range(4):                                           # one detent at a time round A B C D
                if cur == letter:
                    break
                self.turn("K1", 1)
                time.sleep(0.2)
                cur = slot_value()
            if cur != letter:
                continue
            self.turn("K3", 1)                                           # arms
            time.sleep(0.3)
            self.turn("K3", 1)                                           # acts
            end, asked = time.time() + 4.0, False
            while time.time() < end:
                time.sleep(0.25)
                st = self.state()
                if st["slot"] == slot:
                    self.home()
                    return st
                if not asked and re.search(r"discard", self.screen().text, re.I):
                    asked = True
                    if not discard:
                        self.tap("OCT-", expect_change=False)             # NO
                        self.home()
                        raise RuntimeError(f"{self.name}: LOAD asks DISCARD EDITS? and discarding was not allowed")
                    self.tap("OK", expect_change=False)                  # YES
        self.home()
        raise RuntimeError(f"{self.name}: could not load slot {letter} from the panel (PROJECT page, SLOT, LOAD)")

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
def read_identity(u, log=lambda m: None, bring_up_radio=True, roles=None):
    """fill u.ident: firmware (INFO), the ids from the handshake (flash id, serial), the diagnostics fingerprint and the radio
    address. The unit's HOST page is opened for a moment (and cancelled) only when the radio is down AND the roles cannot tell
    this unit without the address (roles: an ID.Roles; None = they cannot)."""
    info = u.info()
    d = u.diag()
    scr = u.screen()
    mac = d["mac"]
    how = "diagnostics"
    idn = u.pp.identity
    have = ID.UnitId(idn.flash_id, idn.serial) if idn else ID.UnitId()
    role_known = roles is not None and bool(roles.table) and roles.role_of(have)[0] is not None
    if mac == NO_MAC and bring_up_radio and not role_known:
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
               "flash_id": idn.flash_id if idn else None, "serial": idn.serial if idn else None,
               "product": idn.text if idn else None,
               "diag_version": d["version"], "diag_flags": d["flags"], "reset_fields": len(d.get("reset", {})),
               "phones_fields": len(d.get("phones", {})), "boots": d.get("reset", {}).get("boots"),
               "uptime_ms": d["now"], "remote_ack": scr.get("ack") or None}
    u.last_now = d["now"]
    return u.ident


def unit_id(u):
    """the UnitId of a read unit: flash id, serial, radio address"""
    return ID.UnitId(u.ident.get("flash_id"), u.ident.get("serial"), u.ident.get("mac"))


# ---- 3. roles
DEFAULT_ROLES = HERE / "roles.json"
EXAMPLE_ROLES = HERE / "roles.example.json"


def load_roles(path=None, a_mac=None, b_mac=None, a_flash=None, b_flash=None):
    """ID.Roles: the file (or the example next to this module; both the {"A": {"flash_id", "serial", "mac"}} form and the old
    {"A": mac} form read), then --a-mac / --b-mac / --a-flash-id / --b-flash-id added to the role's entry"""
    p = Path(path) if path else (DEFAULT_ROLES if DEFAULT_ROLES.exists() else EXAMPLE_ROLES)
    roles = ID.load_roles(p if p.exists() else None)
    roles.source = str(p)
    for role, mac, flash in (("A", a_mac, a_flash), ("B", b_mac, b_flash)):
        if mac or flash:
            old = roles.table.get(role, ID.UnitId())
            roles.table[role] = ID.UnitId(flash or old.flash_id, old.serial, mac or old.mac)
    return roles


def assign_roles(units, roles):
    """{'A': unit, 'B': unit}: a unit has the role whose entry agrees with its ids (flash id, serial, radio address; at least one
    shared, none differing). A unit that fits no role or two, or two units with one role: ValueError. Nothing is guessed, in
    particular the leftover role is not given to the leftover unit. Raises ValueError."""
    out = {}
    for u in units:
        role, why = roles.role_of(unit_id(u))
        if role is None:
            raise ValueError(f"{u.pp.in_name} ({u.ident.get('product')}, {unit_id(u)}): {why}; "
                             f"roles file {roles.source}: " + ", ".join(f"{r} {i}" for r, i in roles.table.items())
                             + "; use --a-mac / --b-mac / --a-flash-id / --b-flash-id")
        if role in out:
            raise ValueError(f"two units are {role}: {unit_id(out[role])} and {unit_id(u)}")
        out[role] = u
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
            "info": {r: dict({k: i["info"][k] for k in edproto.INFO_SAME}, mac=i["mac"], flash_id=i.get("flash_id"),
                                  serial=i.get("serial"), boots=i["boots"])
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
    """discover (pair ports by the handshake), HANDS-OFF GATE, identify, assign roles. Raises SystemExit with a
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
        roles = load_roles(getattr(args, "roles", None), getattr(args, "a_mac", None), getattr(args, "b_mac", None),
                           getattr(args, "a_flash_id", None), getattr(args, "b_flash_id", None))
        for u in units:
            read_identity(u, log, bring_up_radio, roles)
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
        log(f"{r}: {u.pp.in_name!r} -> out {u.pp.out_name!r}  {unit_id(u)}  firmware {u.ident['firmware']}")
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
    find the units again: ports paired by the handshake, roles by id (never by name or index). SystemExit if they do not come back within timeout seconds."""
    rig.close()
    end, last = time.time() + timeout, None
    while time.time() < end:
        time.sleep(wait_s)
        try:
            return open_rig(rig.args, rig.rec, rig.log, gate=False, own=rig.own)
        except SystemExit as e:
            last = e
    raise SystemExit(f"units did not come back within {timeout} s: {last}")

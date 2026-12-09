#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Which MIDI port is which FM-1, and which unit is which: one module for the installer (fm1_install.py) and the
hardware tests (tools/hwtest/units.py). Python 3, standard library only; the MIDI backend is the one linkdiag.py has.

THE PROBLEM. A port's name says nothing. On Windows two units both appear as "WZ FM-1", the inputs are numbered
"WZ FM-1 0/1" and the outputs "WZ FM-1 1/2" (the GS Wavetable synth takes output 0), the numbers change on every
re-enumeration (after an update restart, after a replug), and "the output with the same name" is the wrong unit.

THE METHOD
1. PAIRING, by measurement. Every candidate input is opened with every candidate output, one pair at a time; the update
   handshake (HS_QUERY, cmd 0x11, the one every build answers, the loader too) is sent on the output; the input that
   answers is that output's partner. Names, numbers and indices are never used to pair. Only ports whose names look like
   an FM-1 are tried (MATCH); the GS synth and other gear never get a byte. A pair is opened exclusively (Windows MIDI
   ports are exclusive: a port another program holds is reported as busy and skipped) and closed again at once.
2. IDENTITY, from the same reply. The 34-byte reply (F0 pack7(00 59 11 len24 body27 chk) F7) is the product string
   ("FM-1_901"), a NUL and zeros. The product is read up to the FIRST NUL (stripping trailing NULs, as older tools did,
   rejects replies with data behind the text). The shared felucca layout (felucca-bsp chip/ota.c):
     body 24..26  flash_id, the flash JEDEC id (unit A 0x856014, unit B 0xB36014): Hortator from the `ident` build on
                  (firmware/src/ed_ident.c, release and WZ_LINK_DIAG builds alike) and WZ Trapez
     body 16..21  serial, the stock Bluetooth address the unit's USB serial number string carries (Hortator `ident`)
   An all-zero / all-FF field is "none". An older firmware's reply has neither; it is then an unknown unit, never a
   guessed one. The loader ("ota-FM-1_015", the update mode) never carries ids. A radio MAC (diagnostics builds,
   hwtest) can be added by the caller (mac_of=); it is another field of the same id.
3. ROLES. A roles file maps A and B to ids: {"A": {"flash_id": "0x856014", "serial": "F20ECC2421D4",
   "mac": "f2:0e:cc:24:21:d4"}, "B": {...}} (any subset of the fields; the old {"A": "mac", "B": "mac"} still reads).
   A unit has role X when every field it shares with X's entry agrees and at least one is shared. Two roles
   matching, or none, is an error to the caller; the module does not pick.
4. FINDING A UNIT AGAIN after it restarted (find_again): discover again, keep the units whose id matches. Exactly one
   -> it; none -> wait and look again; two -> Ambiguous. Port names and indices play no part. A unit with no id at all
   cannot be found by id; find_remaining() then accepts the one running unit that none of the other (identified)
   units explains, and only then.

API (midi: .ports() -> (input names, output names); .open(in_index, out_index, sink) -> handle; .send(handle, bytes);
     .close(handle); linkdiag.backend("auto") is one)
    parse_identity(sysex) -> Identity | None        text, model, version, loader, flash_id, serial, mac, id
    discover(midi, match=MATCH, log=, mac_of=)      -> [Found] paired ports with identities (all closed again)
    UnitId(flash_id, serial, mac)                   .known, same_unit(a, b) -> True / False / None (cannot tell)
    Roles / load_roles(path) / Roles.role_of(uid)   -> role | None, reason ("unknown", "ambiguous", "conflict")
    assign_roles(found, roles)                      -> {role: Found}; IdentError when a unit fits no role / two
    select(found, role=, flash_id=, serial=, roles=)-> the one Found; IdentError when none or more than one
    find_again(midi, want, others=None, ...)        -> the Found with that id again, after a re-enumeration
    find_remaining(midi, others, ...)               -> the one running unit left once the known others are removed
Command line: python tools/fm1_ident.py [--roles FILE] [--json]   (prints what discover finds)"""
import argparse
import json
import re
import sys
import threading
import time
from collections import namedtuple
from pathlib import Path

HS_QUERY = bytes([0xF0, 0x00, 0x32, 0x45, 0x00, 0x00, 0x00, 0x40, 0x7F, 0xF7])
# the ports tried (never other gear): the app's USB names (WZ FM-1 since 1.3.0, Hortator before, Felucca older, the loader's
# "Felucca Update") and the generic names some systems give a class-compliant device
MATCH = re.compile(r"fm-1|hortator|felucca|ota|composite|sinco|usb-midi", re.I)


class IdentError(Exception):
    """no unit, more than one, or a unit that cannot be told: the caller stops (never guesses)"""


class Ambiguous(IdentError):
    pass


# ------------------------------------------------------------ wire format ---
def pack7(data):
    out, acc, nb = [], 0, 0
    for b in data:
        acc |= b << nb
        nb += 8
        while nb >= 7:
            out.append(acc & 0x7F)
            acc >>= 7
            nb -= 7
    if nb:
        out.append(acc & 0x7F)
    return bytes(out)


def unpack7(s):
    out, acc, nb = [], 0, 0
    for b in s:
        acc |= (b & 0x7F) << nb
        nb += 7
        while nb >= 8:
            out.append(acc & 0xFF)
            acc >>= 8
            nb -= 8
    return bytes(out)


# ------------------------------------------------------------------- ids ---
def _norm_hex(v, digits):
    """'0x856014' / '85 60 14' / 'f2:0e:...' -> upper-case hex digits, or None for nothing / all zero / all F"""
    if v is None:
        return None
    if isinstance(v, int):
        s = f"{v:0{digits}X}"
    else:
        s = re.sub(r"(?i)^0x|[\s:\-]", "", str(v)).upper()
    if not re.fullmatch(r"[0-9A-F]+", s) or len(s) != digits:
        raise ValueError(f"{v!r}: expected {digits} hex digits")
    return None if set(s) <= {"0"} or set(s) <= {"F"} else s


class UnitId(namedtuple("UnitId", "flash_id serial mac")):
    """what tells units apart: the flash JEDEC id (6 hex digits), the unit serial (12), the radio MAC (12); None = not known"""
    __slots__ = ()

    def __new__(cls, flash_id=None, serial=None, mac=None):
        return super().__new__(cls, _norm_hex(flash_id, 6), _norm_hex(serial, 12), _norm_hex(mac, 12))

    @property
    def known(self):
        return any(self)

    def __str__(self):
        return " ".join(f"{k.removesuffix('_id')} {v}" for k, v in zip(self._fields, self) if v) or "no id"


def same_unit(a, b):
    """True: they share at least one id field and every shared field agrees. False: a shared field differs.
    None: nothing is shared (cannot tell)."""
    shared = [(x, y) for x, y in zip(a, b) if x is not None and y is not None]
    if not shared:
        return None
    return all(x == y for x, y in shared)


class Identity:
    """the parsed handshake reply"""

    def __init__(self, text, model, version, flash_id=None, serial=None, mac=None):
        self.text, self.model, self.version = text, model, version
        self.flash_id, self.serial, self.mac = flash_id, serial, mac

    @property
    def loader(self):
        return self.model.lower().startswith("ota-")

    @property
    def id(self):
        return UnitId(self.flash_id, self.serial, self.mac)

    def __repr__(self):
        return f"Identity({self.text!r}, {self.id})"


def parse_identity(pkt):
    """the handshake reply -> Identity, None when it is not one. The product is read up to the first NUL."""
    if len(pkt) < 2 or pkt[0] != 0xF0 or pkt[-1] != 0xF7:
        return None
    d = unpack7(pkt[1:-1])
    if len(d) != 34 or d[:3] != b"\x00\x59\x11":
        return None
    body = d[6:33]
    txt, _, rest = body.partition(b"\0")
    text = txt.decode("latin-1")
    m = re.fullmatch(r"([^_]+)_(\d+)", text)
    if not m or not text.isprintable():
        return None
    flash = serial = None
    if body[24] not in (0, 0xFF):                               # a JEDEC id starts with a manufacturer code
        flash = _norm_hex(body[24:27].hex(), 6)
    if len(txt) < 16:                                           # the serial's offset is behind the product's NUL
        serial = _norm_hex(body[16:22].hex(), 12)
    return Identity(text, m[1], int(m[2]), flash, serial)


# --------------------------------------------------------------- pairing ---
Found = namedtuple("Found", "in_index in_name out_index out_name identity")


def with_mac(f, mac):
    f.identity.mac = _norm_hex(mac, 12) if mac else None
    return f


def looks_like_fm1(name, match=MATCH):
    return bool(match.search(name))


def probe(midi, in_index, out_index, timeout=0.6, tries=2):
    """one input with one output: the handshake on the output; the Identity the input answers with, else None"""
    got, cv = [], threading.Condition()

    def sink(sysex):
        ident = parse_identity(sysex)
        if ident:
            with cv:
                got.append(ident)
                cv.notify_all()

    handle = midi.open(in_index, out_index, sink)
    try:
        for _ in range(tries):
            midi.send(handle, HS_QUERY)
            with cv:
                if cv.wait_for(lambda: got, timeout):
                    break
    finally:
        midi.close(handle)
    return got[0] if got else None


def discover(midi, match=MATCH, log=lambda m: None, timeout=0.6, tries=2, settle=0.05, mac_of=None):
    """[Found]: the measured pairs. Each output is claimed by the first input that answers a handshake sent on it.
    mac_of(midi, found) -> radio MAC or None, called once per pair (hwtest: the diagnostics record); the ports are closed
    again when it is called, it opens its own."""
    ins, outs = midi.ports()
    cin = [i for i, n in enumerate(ins) if looks_like_fm1(n, match)]
    cout = [j for j, n in enumerate(outs) if looks_like_fm1(n, match)]
    log(f"candidate inputs {[ins[i] for i in cin]}, outputs {[outs[j] for j in cout]}; "
        f"never opened: {[n for n in ins + outs if not looks_like_fm1(n, match)]}")
    found, claimed = [], set()
    for i in cin:
        for j in cout:
            if j in claimed:
                continue
            try:
                ident = probe(midi, i, j, timeout, tries)
            except Exception as e:                               # busy (another program holds it), or gone
                log(f"  in {i} {ins[i]!r} / out {j} {outs[j]!r}: cannot open ({e})")
                continue
            time.sleep(settle)
            if ident is None:
                log(f"  in {i} {ins[i]!r} / out {j} {outs[j]!r}: no answer")
                continue
            f = Found(i, ins[i], j, outs[j], ident)
            if mac_of:
                with_mac(f, mac_of(midi, f))
            log(f"  in {i} {ins[i]!r} <-> out {j} {outs[j]!r}: {ident.text}  {ident.id}")
            found.append(f)
            claimed.add(j)
            break
    return found


# ----------------------------------------------------------------- roles ---
class Roles:
    def __init__(self, table, source=None):
        self.table, self.source = table, source          # {'A': UnitId, 'B': UnitId}

    def role_of(self, uid):
        """(role, reason): the role whose entry agrees with uid on every shared field, at least one shared.
        role None with reason 'unknown' (nothing shared: an old firmware, or an unlisted unit), 'conflict' (a role shares
        a field but another differs) or 'ambiguous' (two roles fit)."""
        fit = [r for r, rid in self.table.items() if same_unit(uid, rid) is True]
        if len(fit) == 1:
            return fit[0], "ok"
        if len(fit) > 1:
            return None, f"ambiguous: fits roles {fit}"
        if any(same_unit(uid, rid) is False and any(x is not None and x == y for x, y in zip(uid, rid))
               for rid in self.table.values()):
            return None, "conflict: matches a role's id in one field and differs in another"
        return None, "unknown"


def load_roles(path=None, extra=None):
    """Roles from a JSON file (new or the old {"A": mac, "B": mac} form); extra {'A': UnitId-ish dict} overrides"""
    table = {}
    if path and Path(path).exists():
        for role, v in json.loads(Path(path).read_text()).items():
            if role not in ("A", "B", "C", "D"):
                continue
            if isinstance(v, str) or v is None:
                v = {"mac": v}
            table[role] = UnitId(v.get("flash_id"), v.get("serial"), v.get("mac"))
    for role, v in (extra or {}).items():
        table[role] = UnitId(**v) if isinstance(v, dict) else v
    return Roles(table, str(path) if path else None)


def assign_roles(found, roles):
    """{role: Found}. A unit that fits no role, two units in one role: IdentError (guessing which unit is which is how the
    wrong one gets written to)."""
    out = {}
    for f in found:
        role, why = roles.role_of(f.identity.id)
        if role is None:
            raise IdentError(f"{f.in_name!r} ({f.identity.text}, {f.identity.id}): {why} "
                             f"(roles {roles.source or 'none'}: " + ", ".join(f"{r} {i}" for r, i in roles.table.items()) + ")")
        if role in out:
            raise IdentError(f"two units are {role}: {out[role].identity.id} and {f.identity.id}")
        out[role] = f
    return out


def select(found, role=None, flash_id=None, serial=None, mac=None, roles=None):
    """the one Found with that role / id. IdentError when none, Ambiguous when more than one. The caller gave a target; no
    default exists."""
    if role is not None:
        if roles is None or role not in roles.table:
            raise IdentError(f"role {role}: not in the roles file {roles.source if roles else None}")
        want = roles.table[role]
        what = f"role {role} ({want})"
    else:
        want = UnitId(flash_id, serial, mac)
        what = f"id {want}"
    if not want.known:
        raise IdentError(f"{what}: nothing to look for")
    hit = [f for f in found if same_unit(f.identity.id, want) is True]
    if not hit:
        seen = ", ".join(f"{f.identity.text} {f.identity.id}" for f in found) or "no FM-1 answered"
        raise IdentError(f"no unit with {what} (seen: {seen})")
    if len(hit) > 1:
        raise Ambiguous(f"{len(hit)} units match {what}: " + "; ".join(f"{f.in_name!r} {f.identity.id}" for f in hit))
    return hit[0]


# ------------------------------------------------------- finding it again ---
def _poll(fn, timeout, poll):
    end = time.monotonic() + timeout
    while True:
        r = fn()
        if r is not None:
            return r
        if time.monotonic() >= end:
            return None
        time.sleep(poll)


def find_again(midi, want, others=None, accept=lambda ident: True, wait=40.0, poll=1.0, match=MATCH, log=lambda m: None, **kw):
    """the unit with id `want` (a UnitId) after it restarted, whatever its ports are now called: discover again until
    exactly one accepted unit has that id. None when it does not appear within `wait` seconds; Ambiguous when two have it.
    others: the UnitIds of every other unit (or None). When given, all of them known, and no unit has `want`'s id (the
    new firmware reports none, or `want` is empty), the one accepted unit that the others do not explain (when `want`
    is known: one that reports no id) is the one (elimination, the only case where a unit is taken without its id). IdentError when `want` is
    empty and elimination is not possible."""
    can_eliminate = others is not None and all(o.known for o in others)
    if not want.known and not can_eliminate:
        raise IdentError("this unit has no id to find it by, and the other units cannot be told from it")

    def once():
        units = [f for f in discover(midi, match, log, **kw) if accept(f.identity)]
        hit = [f for f in units if want.known and same_unit(f.identity.id, want) is True]
        if len(hit) > 1:
            raise Ambiguous(f"{len(hit)} units have id {want}: " + "; ".join(f"{f.in_name!r}" for f in hit))
        if hit or not can_eliminate:
            return hit[0] if hit else None
        left = [f for f in units if not any(same_unit(f.identity.id, o) is True for o in others)
                and (not want.known or not f.identity.id.known)]
        if len(left) > 1:
            raise Ambiguous(f"{len(left)} units are left after removing the known ones: " + "; ".join(f"{f.in_name!r}" for f in left))
        return left[0] if left else None
    return _poll(once, wait, poll)


def find_remaining(midi, others, accept=lambda ident: True, wait=40.0, poll=1.0, match=MATCH, log=lambda m: None, **kw):
    """for a unit that has no id (an old firmware): the one accepted unit that none of `others` (the UnitIds of every other
    unit, all of them known) explains. IdentError when an other has no id (then nothing can be eliminated and the units
    cannot be told apart), Ambiguous when two units are left."""
    if any(not o.known for o in others):
        raise IdentError("another unit has no id either: the units cannot be told apart")

    def once():
        left = [f for f in discover(midi, match, log, **kw)
                if accept(f.identity) and not any(same_unit(f.identity.id, o) is True for o in others)]
        if len(left) > 1:
            raise Ambiguous(f"{len(left)} units are left after removing the known ones: "
                            + "; ".join(f"{f.in_name!r} {f.identity.text}" for f in left))
        return left[0] if left else None
    return _poll(once, wait, poll)


# ----------------------------------------------------------------- CLI ---
def main(argv=None):
    ap = argparse.ArgumentParser(description="list the FM-1s on USB-MIDI: paired ports, product, flash id, serial, role")
    ap.add_argument("--roles", help="roles file (JSON)")
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args(argv)
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import linkdiag
    midi = linkdiag.backend("auto")
    found = discover(midi, log=(lambda m: None) if a.json else print)
    roles = load_roles(a.roles)
    rows = []
    for f in found:
        role, why = roles.role_of(f.identity.id) if roles.table else (None, "no roles file")
        rows.append({"in": f.in_name, "out": f.out_name, "product": f.identity.text, "loader": f.identity.loader,
                     "flash_id": f.identity.flash_id, "serial": f.identity.serial, "role": role, "why": why})
    if a.json:
        print(json.dumps(rows, indent=1))
    else:
        for r in rows:
            print(f"{r['product']:<14} flash {r['flash_id'] or '-':<7} serial {r['serial'] or '-':<13} role {r['role'] or '?'} "
                  f"({r['why']})  in {r['in']!r} out {r['out']!r}")
        if not rows:
            print("no FM-1 answered")
    return 0 if rows else 3


if __name__ == "__main__":
    sys.exit(main())

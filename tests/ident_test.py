#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""tools/fm1_ident.py against fake ports (tests/fakebus.py): no hardware. Run from the repo root:
  python3 tests/ident_test.py"""
import json
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import fakebus as F  # noqa: E402
from fakebus import ID  # noqa: E402

failed = 0


def ok(cond, what):
    global failed
    print(f"{what:<92} {'ok' if cond else 'FAIL'}")
    failed += not cond


def raises(exc, fn, *a, **kw):
    try:
        fn(*a, **kw)
    except exc as e:
        return e
    return None


A_FLASH, B_FLASH = "856014", "B36014"
A_SER, B_SER = "F20ECC2421D4", "EEBB25B131D2"
FAST = dict(timeout=0.05, tries=1, settle=0)


def two_units(**kw):
    a = F.FakeUnit("A", flash=A_FLASH, serial=A_SER, **kw)
    b = F.FakeUnit("B", flash=B_FLASH, serial=B_SER, **kw)
    return a, b


def parse():
    p = ID.parse_identity
    i = p(F.identity_reply("FM-1_901", A_FLASH, A_SER))
    ok(i and i.text == "FM-1_901" and i.model == "FM-1" and i.version == 901 and i.flash_id == A_FLASH and i.serial == A_SER
       and not i.loader, "Hortator ident reply: product, serial at body 16..21, flash id at 24..26")
    # unit B's real reply (WZ Trapez, read from the unit 2026-12-09): 28-byte tail 464d2d315f373031 00..00 b36014 f0
    real = bytes.fromhex("464d2d315f37303100" + "00" * 15 + "b36014")
    msg = bytes([0, 0x59, 0x11, 27, 0, 0]) + real + bytes([~sum(real) & 0xFF])
    i = p(b"\xF0" + ID.pack7(msg) + b"\xF7")
    ok(i and i.text == "FM-1_701" and i.flash_id == B_FLASH and i.serial is None and i.version == 701,
       "unit B's real bytes (text, zeros, b3 60 14 at body 24..26): product FM-1_701, flash id B36014")
    i = p(F.identity_reply("FM-1_701", flash=bytes([0xB3, 0x60, 0x14])))
    ok(i and i.text == "FM-1_701" and i.flash_id == B_FLASH and i.serial is None,
       "Trapez-style reply (flash id only): product FM-1_701, flash id B36014")
    i = p(F.identity_reply("FM-1_900"))
    ok(i and i.text == "FM-1_900" and i.flash_id is None and not i.id.known and i.id.flash_id is None,
       "old Hortator reply (NULs only): product, no id")
    i = p(F.identity_reply("ota-FM-1_015"))
    ok(i and i.loader and i.flash_id is None, "the loader's reply: loader, no id")
    i = p(F.identity_reply("FM-1_900", flash=bytes([0, 0, 0])))
    ok(i and i.flash_id is None, "an unreadable flash (00 00 00) is no id")
    i = p(F.identity_reply("FM-1_900", flash=bytes([0xFF, 0xFF, 0xFF])))
    ok(i and i.flash_id is None, "an erased bus (FF FF FF) is no id")
    ok(p(b"\xF0" + ID.pack7(b"\x00\x59\x11\x1b\x00\x00" + b"\0" * 28)[:10] + b"\xF7") is None, "a short message is not an identity")
    bad = bytearray(F.identity_reply("FM-1_901", A_FLASH, A_SER))
    ok(p(bytes(bad[:-1])) is None, "no F7 -> None")
    ok(p(F.identity_reply("garbage")) is None, "a text that is not product_number -> None")


def pairing():
    a, b = two_units()
    bus = F.FakeBus([a, b])
    bus.enumerate([0, 1], [1, 0])                      # A on input 0 / output 2, B on input 1 / output 1 (names say the opposite)
    ins, outs = bus.ports()
    found = ID.discover(bus, **FAST)
    by = {f.identity.serial: f for f in found}
    ok(len(found) == 2 and ins == ["WZ FM-1 0", "WZ FM-1 1"] and outs[0].startswith("Microsoft GS"),
       "two units, both named 'WZ FM-1', the GS synth in output 0: both found")
    fa, fb = by[A_SER], by[B_SER]
    ok((fa.in_index, fa.out_index) == (0, 2) and (fb.in_index, fb.out_index) == (1, 1),
       "ports paired by the answer, not by the number in the name (A: in 0 / out 2, B: in 1 / out 1)")
    ok(all(h is None for h in bus.open_handles) or not bus.open_handles, "every port is closed again")
    ok(all(m == ID.HS_QUERY for u in (a, b) for m in u.sent), "only the handshake was sent")


def gs_never_opened():
    a, b = two_units()
    bus = F.FakeBus([a, b])
    opened = []
    real = bus.open

    def spy(i, j, sink):
        opened.append((bus.in_names[i], bus.out_names[j]))
        return real(i, j, sink)
    bus.open = spy
    ID.discover(bus, **FAST)
    ok(opened and not any("GS" in o for _, o in opened), "the GS synth is not a candidate: never opened")


def busy_port():
    a, b = two_units()
    bus = F.FakeBus([a, b])
    held = bus.open(0, bus.out_base, lambda s: None)       # another program holds A's input and one output
    logs = []
    found = ID.discover(bus, log=logs.append, **FAST)
    bus.close(held)
    ok(any("cannot open" in m for m in logs) and len(found) <= 2, "a port another program holds: reported busy, skipped, no crash")
    found = ID.discover(bus, **FAST)
    ok(len(found) == 2, "after the other program let go: both found")


def renumbered():
    a, b = two_units()
    bus = F.FakeBus([a, b])
    want = ID.UnitId(flash_id=A_FLASH)
    before = ID.discover(bus, **FAST)
    fa0 = [f for f in before if f.identity.serial == A_SER][0]
    # A restarts: it leaves, comes back after B, and everything is renumbered; its input name moves
    a.present = False
    bus.enumerate([1])
    ok(ID.find_again(bus, want, wait=0.05, poll=0.01, **FAST) is None, "A gone: not found (and B is not taken for it)")
    a.present = True
    bus.enumerate([1, 0], [0, 1])
    now = ID.find_again(bus, want, wait=0.5, poll=0.01, **FAST)
    ok(now and now.identity.serial == A_SER and now.in_name != fa0.in_name,
       f"A found again under a new port name ({fa0.in_name!r} -> {now.in_name!r}), by its id")
    nb = ID.find_again(bus, ID.UnitId(serial=B_SER), wait=0.5, poll=0.01, **FAST)
    ok(nb and nb.identity.serial == B_SER and nb.in_name != now.in_name, "B found by its serial")
    ok(raises(ID.IdentError, ID.find_again, bus, ID.UnitId(), wait=0.05, **FAST) is not None,
       "a unit with no id cannot be found by id: IdentError, not a guess")
    # elimination: A restarted into an old firmware (no id) while B (known) is a bystander
    a.flash = a.serial = None
    bus.enumerate([1, 0], [0, 1])
    now = ID.find_again(bus, want, others=[ID.UnitId(flash_id=B_FLASH)], wait=0.3, poll=0.01, **FAST)
    ok(now and now.identity.text == "FM-1_901" and not now.identity.id.known,
       "A back without an id: found by elimination (the only unit B does not explain)")
    ok(ID.find_again(bus, want, wait=0.05, poll=0.01, **FAST) is None, "... never without the others' ids")


def same_names_ambiguous():
    a = F.FakeUnit("A", flash=A_FLASH, serial=A_SER)
    c = F.FakeUnit("C", flash=A_FLASH, serial=None)                 # same flash make, no serial
    bus = F.FakeBus([a, c])
    found = ID.discover(bus, **FAST)
    e = raises(ID.Ambiguous, ID.select, found, flash_id=A_FLASH)
    ok(e is not None and "2 units match" in str(e), "two units with one flash id: select by flash id refuses (Ambiguous)")
    ok(ID.select(found, serial=A_SER).identity.serial == A_SER, "... the serial tells them apart")
    e = raises(ID.Ambiguous, ID.find_again, bus, ID.UnitId(flash_id=A_FLASH), wait=0.2, poll=0.01, **FAST)
    ok(e is not None, "... and find_again by flash id alone refuses as well")
    e = raises(ID.IdentError, ID.select, found, flash_id="123456")
    ok(e is not None and "no unit with" in str(e), "select: no match -> IdentError listing what was seen")


def roles():
    tmp = Path(tempfile.mkdtemp(prefix="ident-roles-"))
    new = tmp / "roles.json"
    new.write_text(json.dumps({"A": {"flash_id": "0x856014", "mac": "f2:0e:cc:24:21:d4"}, "B": {"flash_id": "0xB36014"}}))
    old = tmp / "old.json"
    old.write_text(json.dumps({"A": "f2:0e:cc:24:21:d4", "B": "ee:bb:25:b1:31:d2"}))
    r = ID.load_roles(new)
    ok(r.table["A"].flash_id == A_FLASH and r.table["A"].mac == "F20ECC2421D4" and r.table["B"].mac is None, "roles file: flash id and mac per role")
    ro = ID.load_roles(old)
    ok(ro.table["A"].mac == "F20ECC2421D4" and ro.table["B"].mac == "EEBB25B131D2", "the old mac-only roles file still reads")

    a, b = two_units()
    bus = F.FakeBus([a, b])
    found = ID.discover(bus, **FAST)
    m = ID.assign_roles(found, r)
    ok(m["A"].identity.serial == A_SER and m["B"].identity.serial == B_SER, "roles by flash id (release build with ident): A and B")

    # an old Hortator: no flash id. Without a MAC it is unknown, and nothing is guessed (B would be "the other one")
    a_old = F.FakeUnit("A", product="FM-1_900")
    bus = F.FakeBus([a_old, F.FakeUnit("B", flash=B_FLASH, serial=B_SER)])
    found = ID.discover(bus, **FAST)
    e = raises(ID.IdentError, ID.assign_roles, found, r)
    ok(e is not None and "unknown" in str(e) and "FM-1_900" in str(e), "old reply without a flash id, no MAC: 'unknown', not guessed as the leftover role A")
    role, why = r.role_of(found[0].identity.id)
    ok(role is None and why == "unknown", "role_of: (None, 'unknown')")
    # ... with the radio MAC (a diagnostics build) it falls back to the MAC
    macs = {"A": "f2:0e:cc:24:21:d4"}
    found = ID.discover(bus, mac_of=lambda midi, f: macs.get("A") if f.identity.text == "FM-1_900" else None, **FAST)
    m = ID.assign_roles(found, r)
    ok(m["A"].identity.text == "FM-1_900" and m["A"].identity.mac == "F20ECC2421D4" and m["B"].identity.flash_id == B_FLASH,
       "old reply + radio MAC: role A by the MAC, B by its flash id")
    # a conflict: the flash id says A, the MAC says another
    bad = ID.UnitId(flash_id=A_FLASH, mac="000000000001")
    ok(r.role_of(bad)[0] is None and r.role_of(bad)[1].startswith("conflict"), "flash id of A with another MAC: conflict, no role")
    # two roles with the same flash id: the id alone is ambiguous, the mac decides
    twin = ID.Roles({"A": ID.UnitId(flash_id=A_FLASH, mac="F20ECC2421D4"), "B": ID.UnitId(flash_id=A_FLASH, mac="EEBB25B131D2")})
    ok(twin.role_of(ID.UnitId(flash_id=A_FLASH))[1].startswith("ambiguous"), "two roles with one flash id: a unit with the flash id alone is ambiguous")
    ok(twin.role_of(ID.UnitId(flash_id=A_FLASH, mac="EEBB25B131D2"))[0] == "B", "... with its MAC it is B")
    # two units claim A
    two = [F.FakeUnit("A1", flash=A_FLASH, serial=A_SER), F.FakeUnit("A2", flash=A_FLASH, serial=A_SER)]
    found = ID.discover(F.FakeBus(two), **FAST)
    ok(raises(ID.IdentError, ID.assign_roles, found, r) is not None, "two units reporting the same id: error")


def remaining():
    a_old = F.FakeUnit("A", product="FM-1_900")
    b = F.FakeUnit("B", flash=B_FLASH, serial=B_SER)
    bus = F.FakeBus([a_old, b])
    left = ID.find_remaining(bus, [ID.UnitId(flash_id=B_FLASH)], wait=0.2, poll=0.01, **FAST)
    ok(left and left.identity.text == "FM-1_900", "an old unit is the one left once the known other is removed")
    e = raises(ID.IdentError, ID.find_remaining, bus, [ID.UnitId()], wait=0.05, **FAST)
    ok(e is not None, "... but not when the other has no id either")
    c = F.FakeUnit("C", product="FM-1_900")
    bus = F.FakeBus([a_old, b, c])
    e = raises(ID.Ambiguous, ID.find_remaining, bus, [ID.UnitId(flash_id=B_FLASH)], wait=0.2, poll=0.01, **FAST)
    ok(e is not None, "two unidentified units left: Ambiguous")


def nothing_answers():
    a = F.FakeUnit("A", answers=False)
    bus = F.FakeBus([a])
    ok(ID.discover(bus, **FAST) == [], "a port that does not answer is not a unit")


if __name__ == "__main__":
    parse()
    pairing()
    gs_never_opened()
    busy_port()
    renumbered()
    same_names_ambiguous()
    roles()
    remaining()
    nothing_answers()
    print("ident_test: all passed" if not failed else f"ident_test: {failed} FAILED")
    sys.exit(1 if failed else 0)

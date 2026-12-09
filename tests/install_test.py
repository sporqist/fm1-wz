#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
"""tools/fm1_install.py against simulated FM-1s (no hardware): fake MIDI ports (tests/fakebus.py: Windows' picture,
every unit "WZ FM-1" and numbered, the GS synth in output 0, ports exclusive and renumbered at every restart).
The fake device answers the handshake with its id and then "device asks, host answers" reads of the logical image.
Run from the repo root:
  python3 tests/install_test.py
Also checks logical_image/product_of against web/fm1pkg.js (needs node and
build/felucca.fwsc, skipped otherwise)."""
import io
import json
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))
import fm1_install as I  # noqa: E402
import fakebus as F  # noqa: E402

I.DELAY.update(open=0, start=0.01, reply=0, loader=0.01, reboot=0.01, retry=0.02, poll=0.05, hs=0.05,
               idle_check=0.4, idle_write=0.4, wait_loader=2, wait_reboot=2)
failed = 0
A_FLASH, B_FLASH = "856014", "B36014"
A_SER, B_SER = "F20ECC2421D4", "EEBB25B131D2"


def ok(cond, what):
    global failed
    print(f"{what:<100} {'ok' if cond else 'FAIL'}")
    failed += not cond


# ---------------------------------------------------------- simulated FM-1 ---

class FakeFM1(F.FakeUnit):
    """an FM-1: the handshake with its id (none in update mode), the update protocol, the restarts"""

    def __init__(self, image, label="X", identity="FM-1_015", flash=None, serial=None, unplug_after=None,
                 after_write="FM-1_900", stall_after=None, bad_addr=None, new_ids=True, tail=b""):
        super().__init__(label, product=identity, flash=flash, serial=serial, tail=tail)
        self.image, self.unplug_after, self.after_write, self.new_ids = image, unplug_after, after_write, new_ids
        self.stall_after, self.bad_addr = stall_after, bad_addr
        self.served = self.bad = self.upgrades = 0
        self.keep = (flash, serial)
        self.waiting, self.queue = None, []

    @property
    def identity(self):
        return self.product

    def reply(self):
        if self.product.startswith("ota-"):
            return F.identity_reply(self.product)                # the loader reports no id
        return F.identity_reply(self.product, self.flash, self.serial, self.tail)

    def restart(self, product, ids=True):
        """leaves the bus, comes back as `product` after 50 ms, the ports numbered again (rotated when it enters the loader)"""
        self.present = False
        self.bus.refresh()

        def back():
            self.product = product
            self.flash, self.serial = self.keep if ids else (None, None)
            self.waiting, self.queue = None, []
            self.present = True
            self.bus.refresh(rotate=1 if product.startswith("ota-") else 0)
        threading.Timer(0.05, back).start()

    def rx(self, d):
        if not self.present:
            return
        if d == I.HS_QUERY:
            super().rx(d)
        elif d == I.UPGRADE:
            self.sent.append(bytes(d))
            self.upgrades += 1
            first = self.bad_addr if self.bad_addr is not None else 0
            self.queue = ([(first + k * 512, 512) for k in range(6)] + [(I.FINISH_WRITE, 8)]
                          if self.product.startswith("ota-")
                          else [(0, 64), (0x40, 160), (0x1000, 512), (I.FINISH_CHECK, 8)])
            self.next()
        elif self.waiting:
            self.sent.append(bytes(d))
            u = I.unpack7(d[1:-1])
            addr, n = self.waiting
            fin = addr >= I.FINISH_CHECK
            want = b"success\0" if fin else self.image[addr:addr + n]
            if u[14:14 + len(want)] != want or len(u) != 15 + len(want):
                self.bad += 1
            self.waiting = None
            self.served += 1
            if self.unplug_after and self.served >= self.unplug_after:
                self.present = False
                self.bus.refresh()
                return
            if self.stall_after and self.served >= self.stall_after:
                return
            if addr == I.FINISH_CHECK:
                self.restart("ota-FM-1_900")
            elif addr == I.FINISH_WRITE:
                self.restart(self.after_write, self.new_ids)
            else:
                self.next()
        else:
            self.sent.append(bytes(d))

    def next(self):
        if not self.queue:
            return
        self.waiting = addr, n = self.queue.pop(0)
        u = bytearray([0, 0x59, 0x30, 0, 0, 0, 0]) + addr.to_bytes(4, "little") + bytes([n & 0xFF, n >> 8, 0])
        u.append(~sum(u[6:14]) & 0xFF)
        self.tx(b"\xF0" + I.pack7(u) + b"\xF7")

    def only_handshakes(self):
        return all(m == I.HS_QUERY for m in self.sent)


def bus_of(*units, gs=True):
    return F.FakeBus(units, gs=gs)


# ----------------------------------------------------------------- helpers ---

def package(product="FM-1_900", marker=True, size=0x2000):
    raw = bytearray((i * 7) & 0xFF for i in range(size + I.BLOCKS))
    for i in range(I.BLOCKS):
        raw[i * I.BLK + I.KEEP] = (ord(product[i]) + i + 1) & 0xFF if i < len(product) else 0x7D
    raw[0x1800:0x1800 + 16] = I.LOADER_MARK if marker else bytes(16)
    return bytes(raw)


TMP = Path(tempfile.mkdtemp(prefix="felucca-install-"))


def pkgfile(name, raw):
    p = TMP / name
    p.write_bytes(raw)
    return str(p)


def cli(args, bus, answer=True):
    out, err = io.StringIO(), io.StringIO()
    old, sys.stderr = sys.stderr, err
    try:
        rc = I.main(args, backend=bus, out=out, ask=lambda _p: answer)
    finally:
        sys.stderr = old
    return rc, out.getvalue(), err.getvalue()


def one(image, **kw):
    """one FM-1 on a bus: (bus, unit)"""
    dev = FakeFM1(image, **kw)
    return bus_of(dev), dev


# ------------------------------------------------------------------- tests ---

def wire():
    data = bytes(range(256)) * 3
    ok(I.unpack7(I.pack7(data))[:len(data)] == data, "pack7 / unpack7 round trip")
    pkt = I.response(0x12345, b"\x01\x02\x03", fl=5)
    u = I.unpack7(pkt[1:-1])
    ok(u[:3] == b"\x00\x59\x30" and int.from_bytes(u[7:11], "little") == 0x12345 and u[14:17] == b"\x01\x02\x03"
       and ~sum(u[6:17]) & 0xFF == u[17], "response: header, address, data, checksum")
    raw = package("FM-1_906")
    ok(I.product_of(raw) == "FM-1_906" and len(I.logical_image(raw)) == len(raw) - 20, "product_of / logical_image (synthetic)")
    i = I.parse_identity(F.identity_reply("FM-1_701", flash=bytes([0xB3, 0x60, 0x14])))
    ok(i is not None and i.text == "FM-1_701" and i.flash_id == B_FLASH,
       "parse_identity: WZ Trapez's reply (the flash id after the NUL) is accepted, product FM-1_701")
    i = I.parse_identity(F.identity_reply("FM-1_900"))
    ok(i is not None and i.text == "FM-1_900" and not i.id.known, "parse_identity: the old reply (NULs after the product)")


def port_names():
    """the default port filter: the FM-1 under each firmware's USB name, as each OS names its MIDI port"""
    mine = ["Hortator", "Hortator Port 1", "Hortator MIDI 1", "Hortator 1", "Hortator:Hortator MIDI 1 20:0",
            "HORTATOR", "Felucca", "Felucca Port 1", "Felucca MIDI 1", "Felucca Update", "Felucca Update MIDI 1", "FM-1",
            "Hortator 8ch", "Hortator 8ch MIDI 1", "Hortator 8ch Port 1", "Hortator 8ch:Hortator 8ch MIDI 1 20:0"]   # USB AUDIO 10 CH
    # 1.3.0: the app's USB name is "WZ FM-1" ("WZ FM-1 8ch" for USB AUDIO 10 CH), with a serial number of its own
    mine += ["WZ FM-1", "WZ FM-1 Port 1", "WZ FM-1 MIDI 1", "2 - WZ FM-1", "MIDIIN2 (WZ FM-1)", "wz fm-1", "WZ FM-1:WZ FM-1 MIDI 1 20:0",
             "WZ FM-1 8ch", "WZ FM-1 8ch MIDI 1", "WZ FM-1 8ch:WZ FM-1 8ch MIDI 1 20:0"]
    ok(all(I.PORT_RE.search(n) for n in mine), "port filter: WZ FM-1 / Hortator / Felucca / Felucca Update in each OS's naming")
    ok(not any(I.PORT_RE.search(n) for n in ["IAC Driver Bus 1", "Network Session 1", "Launchpad X",
                                             "Microsoft GS Wavetable Synth 0"]),
       "port filter: other gear and the GS synth are never probed")


def installs():
    raw = package()
    image = I.logical_image(raw)
    p = pkgfile("ok.fwsc", raw)

    bus, dev = one(image)
    rc, out, err = cli([p, "--yes"], bus)
    ok(rc == 0 and dev.bad == 0 and dev.upgrades == 2 and dev.served == 11 and "done: the FM-1 runs FM-1_900" in out
       and "100%" in out, f"install: running -> loader -> Felucca ({dev.served} reads; rc {rc} {err.strip()[-60:]})")
    ok(not bus.open_handles, "every port is closed afterwards")

    bus, dev = one(image, identity="ota-FM-1_900")
    rc, out, err = cli([p, "--yes"], bus)
    ok(rc == 0 and dev.bad == 0 and dev.upgrades == 1 and "update mode" in out, "install: device already in update mode -> finishes the write")

    bus, dev = one(image, identity="FM-1_900", after_write="FM-1_900")
    rc, out, err = cli([p, "--yes"], bus)
    ok(rc == 0 and dev.bad == 0 and dev.upgrades == 2, "install: running Hortator -> loader -> Hortator")

    bus, dev = one(image)
    rc, out, err = cli([p], bus, answer=False)
    ok(rc == 1 and dev.upgrades == 0 and "cancelled" in out and dev.only_handshakes(), "install: answer no -> nothing sent but the handshake")

    bus, dev = one(image, identity="FM-1_905")
    rc, out, err = cli(["--info"], bus)
    ok(rc == 0 and "FM-1_905" in out and "running" in out and dev.upgrades == 0, "--info: identity of the connected FM-1")

    bus, dev = one(image, identity="ota-FM-1_900")
    rc, out, err = cli(["--info"], bus)
    ok(rc == 0 and "update loader" in out, "--info: device in update mode")

    # WZ Trapez's reply carries the flash id after the product string's NUL; the old parser rejected it ("not found")
    bus, dev = one(image, identity="FM-1_701", flash=B_FLASH, after_write="FM-1_701")
    p701 = pkgfile("t.fwsc", package("FM-1_701"))
    rc, out, err = cli([p701, "--yes"], bus)
    ok(rc == 0 and dev.upgrades == 2 and f"flash {B_FLASH}" in out, f"Trapez reply (flash id after the NUL): found, installed (rc {rc} {err.strip()[-60:]})")


UNITS = None


def pair(**kw):
    kw.setdefault("after_write", "FM-1_901")
    """A and B: both "WZ FM-1" on the bus, the GS synth in output 0, each with its flash id and serial"""
    raw = package("FM-1_901")
    image = I.logical_image(raw)
    a = FakeFM1(image, label="A", flash=A_FLASH, serial=A_SER, identity="FM-1_900", **kw)
    b = FakeFM1(image, label="B", flash=B_FLASH, serial=B_SER, identity="FM-1_900", **kw)
    return F.FakeBus([a, b]), a, b, pkgfile("ok.fwsc", raw)


def two_units():
    # the regression of 2026-12-09: an install on B checked A ("reports FM-1_900, expected FM-1_701"); on A "did not come back"
    for target, tflash, other in (("B", B_FLASH, "A"), ("A", A_FLASH, "B")):
        bus, a, b, p = pair(after_write="FM-1_901")
        dev, bystander = (b, a) if target == "B" else (a, b)
        rc, out, err = cli([p, "--yes", "--flash-id", tflash], bus)
        ok(rc == 0 and dev.upgrades == 2 and dev.product == "FM-1_901" and "done: the FM-1 runs FM-1_901" in out
           and f"flash {tflash}" in out.split("done:")[1], f"two 'WZ FM-1' units, --flash-id {tflash}: {target} installed, found again after its restart "
                                                          f"(rc {rc}: {err.strip()[-90:]})")
        ok(bystander.upgrades == 0 and bystander.served == 0 and bystander.only_handshakes() and bystander.product == "FM-1_900",
           f"... the other unit ({other}) got nothing but handshakes and was not the one checked at the end")
        ok(not bus.open_handles, "... every port closed")

    roles = TMP / "roles.json"
    roles.write_text(json.dumps({"A": {"flash_id": "0x856014"}, "B": {"flash_id": "0xB36014", "serial": B_SER}}))
    bus, a, b, p = pair(after_write="FM-1_901")
    rc, out, err = cli([p, "--yes", "--unit", "A", "--roles", str(roles)], bus)
    ok(rc == 0 and a.upgrades == 2 and b.upgrades == 0 and b.only_handshakes(), f"--unit A from the roles file (rc {rc}: {err.strip()[-80:]})")
    bus, a, b, p = pair()
    rc, out, err = cli([p, "--yes", "--unit", "B", "--roles", str(roles)], bus)
    ok(rc == 0 and b.upgrades == 2 and a.upgrades == 0 and a.only_handshakes(), "--unit B from the roles file")

    bus, a, b, p = pair()
    rc, out, err = cli([p, "--yes"], bus)
    ok(rc == 7 and "2 FM-1s answered" in err and a.only_handshakes() and b.only_handshakes() and not a.upgrades and not b.upgrades,
       "two units and nothing said: refused (rc 7), only handshakes were sent")
    rc, out, err = cli(["--info"], bus)
    ok(rc == 0 and out.count("flash") == 2 and A_FLASH in out and B_FLASH in out, "--info lists both units with their ids")
    rc, out, err = cli(["--info", "--unit", "B", "--roles", str(roles)], bus)
    ok(rc == 0 and out.count("port:") == 1 and B_FLASH in out, "--info --unit B: only B")

    # two units of one flash make: the flash id alone is ambiguous
    raw = package()
    image = I.logical_image(raw)
    c = FakeFM1(image, label="C", flash=A_FLASH, serial=None, identity="FM-1_900")
    d = FakeFM1(image, label="D", flash=A_FLASH, serial=None, identity="FM-1_900")
    bus = F.FakeBus([c, d])
    rc, out, err = cli([p, "--yes", "--flash-id", A_FLASH], bus)
    ok(rc == 7 and "2 units match" in err and not c.upgrades and not d.upgrades, "--flash-id matching two units: refused (rc 7), nothing sent but handshakes")
    bus, a, b, p = pair()
    rc, out, err = cli([p, "--yes", "--flash-id", "123456"], bus)
    ok(rc == 3 and "no unit with" in err and not a.upgrades and not b.upgrades, "--flash-id nobody has: rc 3, seen units listed")
    rc, out, err = cli([p, "--yes", "--flash-id", "xyz"], bus)
    ok(rc == 2, "--flash-id that is not hex: rc 2")
    rc, out, err = cli([p, "--yes", "--unit", "A"], bus)     # the default roles file, if it exists, has no flash ids for A here
    ok(rc in (0, 2, 3, 7), "--unit without a usable roles file never crashes")

    # --port as the fallback: part of a name. Both are "WZ FM-1 n": that is ambiguous by name alone
    bus, a, b, p = pair()
    rc, out, err = cli([p, "--yes", "--port", "WZ FM-1"], bus)
    ok(rc == 7 and not a.upgrades and not b.upgrades, "--port 'WZ FM-1' matches both units: refused")
    ports = bus.ports()[0]
    rc, out, err = cli([p, "--yes", "--port", ports[0]], bus)
    first = bus.in_units[0] if False else None
    ok(rc == 0 and (a.upgrades + b.upgrades) == 2 and "done:" in out, f"--port with the exact name of one unit: its identity is verified and it installs (rc {rc} {err.strip()[-60:]})")
    first_done = a if a.upgrades else b
    other = b if first_done is a else a
    ok(other.only_handshakes() and not other.upgrades, "... the other unit untouched")
    # --port plus an id that does not agree with that port's unit: refused
    bus, a, b, p = pair()
    ports = bus.ports()[0]
    unit_at_0 = bus.in_units[0]
    wrong = B_FLASH if unit_at_0 is a else A_FLASH
    rc, out, err = cli([p, "--yes", "--port", ports[0], "--flash-id", wrong], bus)
    ok(rc == 3 and not a.upgrades and not b.upgrades, "--port naming A with --flash-id of B: no such unit, nothing sent")


def old_firmware():
    raw = package("FM-1_901")
    image = I.logical_image(raw)
    # A runs a firmware without ids (before the ident build), B has them: A is found again by elimination
    a = FakeFM1(image, label="A", identity="FM-1_900", after_write="FM-1_901")
    b = FakeFM1(image, label="B", flash=B_FLASH, serial=B_SER, identity="FM-1_900")
    p = pkgfile("ok.fwsc", raw)
    # the old unit is picked by the name of its input
    a = FakeFM1(image, label="A", identity="FM-1_900", after_write="FM-1_901")
    b = FakeFM1(image, label="B", flash=B_FLASH, serial=B_SER, identity="FM-1_900")
    bus = F.FakeBus([b, a])                      # input 0 is B, input 1 is A
    rc, out, err = cli([p, "--yes", "--port", bus.ports()[0][1]], bus)
    ok(rc == 0 and a.upgrades == 2 and a.product == "FM-1_901" and b.upgrades == 0 and b.only_handshakes()
       and "no id: an older firmware" in out, f"old unit (no id) beside B: installed, found again by elimination (rc {rc}: {err.strip()[-80:]})")
    # both old: refused before anything is written
    a = FakeFM1(image, label="A", identity="FM-1_900")
    c = FakeFM1(image, label="C", identity="FM-1_900")
    bus = F.FakeBus([a, c])
    rc, out, err = cli([p, "--yes", "--port", bus.ports()[0][0]], bus)
    ok(rc == 7 and "no id" in err and not a.upgrades and not c.upgrades and a.only_handshakes(),
       "two units without ids: refused before writing (they could not be told apart afterwards)")
    # the new firmware has no id (back to the stock V15): the target had one, found again by elimination
    a = FakeFM1(image, label="A", flash=A_FLASH, serial=A_SER, identity="FM-1_900", after_write="FM-1_015", new_ids=False)
    b = FakeFM1(image, label="B", flash=B_FLASH, serial=B_SER, identity="FM-1_900")
    bus = F.FakeBus([a, b])
    rc, out, err = cli([pkgfile("v15like.fwsc", package("FM-1_015")), "--yes", "--flash-id", A_FLASH], bus)
    ok(rc == 0 and a.product == "FM-1_015" and not b.upgrades and "done: the FM-1 runs FM-1_015" in out,
       f"the restarted unit reports no id (stock firmware): found by elimination, the other one untouched (rc {rc}: {err.strip()[-80:]})")
    # another unit sits in update mode: the loader that appears could not be told from it
    a = FakeFM1(image, label="A", flash=A_FLASH, serial=A_SER, identity="FM-1_900")
    b = FakeFM1(image, label="B", identity="ota-FM-1_900")
    bus = F.FakeBus([a, b])
    rc, out, err = cli([p, "--yes", "--flash-id", A_FLASH], bus)
    ok(rc == 7 and "update mode" in err and not a.upgrades and not b.upgrades, "another unit in update mode: refused before writing")


def renumbering():
    # the restart renumbers the ports: A's input is not where it was; it is found again by its id, and B is not looked at
    bus, a, b, p = pair(after_write="FM-1_901")
    name_before = bus.in_names[bus.in_units.index(a)]
    rc, out, err = cli([p, "--yes", "--flash-id", A_FLASH], bus)
    name_after = bus.in_names[bus.in_units.index(a)]
    ok(rc == 0 and a.product == "FM-1_901" and name_before != name_after,
       f"A's port name changed during the install ({name_before!r} -> {name_after!r}) and A was found again by its id (rc {rc})")
    ok(b.product == "FM-1_900" and b.only_handshakes() and "FM-1_901  (flash 856014" in out.split("done:")[1],
       "... the other unit never changed and was never written to; the final line names A's id")


def errors():
    raw = package()
    image = I.logical_image(raw)
    p = pkgfile("ok.fwsc", raw)

    bus, dev = one(image)
    bus.names = ("IAC Driver Bus",)
    bus.enumerate([0], name="IAC Driver Bus 1")
    rc, out, err = cli([p, "--yes"], bus)
    ok(rc == 3 and "not found" in err and "IAC Driver" in err, "no FM-1 port -> exit 3, lists the MIDI inputs")
    bus, dev = one(image)
    rc, out, err = cli([p, "--yes", "--port", "Felucca"], bus)
    ok(rc == 3 and dev.upgrades == 0, "--port that matches nothing -> exit 3")
    bus = bus_of(FakeFM1(image, label="Z"))
    bus.enumerate([0], name="My Interface")
    rc, out, err = cli(["--info", "--port", "my int"], bus)
    ok(rc == 0 and "FM-1_015" in out, "--port picks a port the default match skips")

    t0 = time.monotonic()
    bus, dev = one(image, unplug_after=2)
    rc, out, err = cli([p, "--yes"], bus)
    ok(rc == 4 and "disconnected" in err and "nothing was written" in err and time.monotonic() - t0 < 3,
       "unplugged in step 1 -> exit 4 'lost', nothing written")
    t0 = time.monotonic()
    bus, dev = one(image, identity="ota-FM-1_900", unplug_after=3)
    rc, out, err = cli([p, "--yes"], bus)
    ok(rc == 4 and "run the install again" in err and time.monotonic() - t0 < 3, "unplugged during the write -> exit 4 at once")
    bus, dev = one(image, identity="ota-FM-1_900", stall_after=3)
    rc, out, err = cli([p, "--yes"], bus)
    ok(rc == 4 and "stopped answering" in err, "loader stops answering -> exit 4 after the idle time")
    bus, dev = one(image, identity="ota-FM-1_900", bad_addr=len(image))
    rc, out, err = cli([p, "--yes"], bus)
    ok(rc == 4 and "outside the package" in err, "read past the package -> exit 4")

    bus, dev = one(image, after_write="FM-1_015")
    rc, out, err = cli([p, "--yes"], bus)
    ok(rc == 6 and "reports FM-1_015" in err, "another identity after the restart -> exit 6")
    bus, dev = one(image, identity="XY-9_001")
    rc, out, err = cli([p, "--yes"], bus)
    ok(rc == 6 and dev.upgrades == 0 and dev.only_handshakes(), "another model -> exit 6, nothing sent")

    class Stuck(FakeFM1):          # the loader never shows up
        def restart(self, product, ids=True):
            if product.startswith("ota-"):
                self.present = False
                self.bus.refresh()
            else:
                super().restart(product, ids)
    dev = Stuck(image)
    rc, out, err = cli([p, "--yes"], bus_of(dev))
    ok(rc == 5 and "loader did not appear" in err, "no loader after step 1 -> exit 5")

    class Gone(FakeFM1):           # it never comes back after the write
        def restart(self, product, ids=True):
            if product.startswith("ota-"):
                super().restart(product, ids)
            else:
                self.present = False
                self.bus.refresh()
    dev = Gone(image, flash=A_FLASH)
    rc, out, err = cli([p, "--yes"], bus_of(dev))
    ok(rc == 5 and "did not come back" in err and A_FLASH in err, "no restart after the write -> exit 5, the unit's id is in the message")

    plain = pkgfile("plain.fwsc", package(marker=False))
    bus, dev = one(image)
    rc, out, err = cli([plain, "--yes"], bus)
    ok(rc == 2 and "no Felucca update loader" in err and dev.sent == [], "package without the loader marker -> exit 2, no MIDI")
    bus, dev = one(I.logical_image(package(marker=False)))
    rc, out, err = cli([plain, "--yes", "--force"], bus)
    ok(rc == 0 and dev.bad == 0, "... installs with --force")
    bus, dev = one(image)
    rc, out, err = cli([pkgfile("short.fwsc", b"\0" * 100), "--yes"], bus)
    ok(rc == 2 and "too short" in err, "not a package -> exit 2")
    rc, out, err = cli([str(TMP / "missing.fwsc"), "--yes"], bus)
    ok(rc == 2, "missing file -> exit 2")


def against_js():
    clean = ROOT / "build/felucca.fwsc"
    if not shutil.which("node") or not clean.exists():
        print("logical image vs fm1pkg.js: skipped (needs node and build/felucca.fwsc)")
        return
    js = ("import { logicalImage, productOf } from %r; import { readFileSync } from 'node:fs';"
          "const p = readFileSync(process.argv[1]); process.stderr.write(productOf(p));"
          "process.stdout.write(logicalImage(p));") % str(ROOT / "web/fm1pkg.js")
    r = subprocess.run(["node", "--input-type=module", "-e", js, str(clean)], capture_output=True, check=True)
    raw = clean.read_bytes()
    ok(I.logical_image(raw) == r.stdout and I.product_of(raw) == r.stderr.decode(),
       f"logical_image / product_of == fm1pkg.js ({clean.name}, {I.product_of(raw)})")
    ok(I.LOADER_MARK in raw, f"{clean.name} carries the Felucca loader marker")


def official():
    """#32: back to the official V15 from Felucca, without --force (only the unmodified file)"""
    v15 = ROOT / "FM-1_v15.fwsc"
    if not v15.exists():
        print("official V15 restore: skipped (needs FM-1_v15.fwsc in the repo root)")
        return
    raw = v15.read_bytes()
    bus, dev = one(I.logical_image(raw), identity="FM-1_900", after_write="FM-1_015")
    rc, out, err = cli([str(v15), "--yes"], bus)
    ok(rc == 0 and dev.bad == 0 and "FM-1_015" in out and dev.product == "FM-1_015",
       "official V15 (FM-1.fwsc) from Felucca: installed without --force, back as FM-1_015")
    bad = bytearray(raw)
    bad[-1] ^= 1
    bus, dev = one(I.logical_image(bytes(bad)), identity="FM-1_900")
    rc, out, err = cli([pkgfile("v15mod.fwsc", bytes(bad)), "--yes"], bus)
    ok(rc == 2 and "official V15" in err and dev.sent == [], "a modified V15 is still refused (no MIDI)")


wire()
port_names()
installs()
two_units()
old_firmware()
renumbering()
errors()
against_js()
official()
shutil.rmtree(TMP, ignore_errors=True)
print(f"INSTALL TESTS FAILED ({failed})" if failed else "install tests passed")
sys.exit(1 if failed else 0)

# SPDX-License-Identifier: GPL-3.0-only
"""A fake MIDI backend with several FM-1s (tools/fm1_ident.py's interface: ports / open / send / close), for the identify
and installer tests. The ports are what Windows shows: every unit "WZ FM-1" (numbered), the GS Wavetable synth in output
slot 0, ports exclusive, and everything renumbered by reenumerate()."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fm1_ident as ID  # noqa: E402


def identity_reply(text, flash=None, serial=None, tail=b""):
    """the 34-byte handshake reply F0 .. F7: the text, zeros, the serial at body 16..21, the flash id at 24..26
    (flash: 6 hex digits or 3 bytes; tail: raw bytes at body 9.. to mimic anything else a firmware puts there)"""
    body = bytearray(text.encode() + b"\0").ljust(27, b"\0")
    if serial is not None:
        body[16:22] = bytes.fromhex(serial)
    if flash is not None:
        body[24:27] = bytes.fromhex(flash) if isinstance(flash, str) else bytes(flash)
    body[9:9 + len(tail)] = tail
    body = bytes(body)
    assert len(body) == 27
    msg = bytes([0, 0x59, 0x11, 27, 0, 0]) + body
    msg += bytes([~sum(body) & 0xFF])
    return b"\xF0" + ID.pack7(msg) + b"\xF7"


class FakeUnit:
    """one FM-1: answers the handshake with `reply()`; subclasses (the installer test) add the update protocol in `rx`"""

    def __init__(self, label, product="FM-1_901", flash=None, serial=None, tail=b"", answers=True):
        self.label, self.product, self.flash, self.serial, self.tail = label, product, flash, serial, tail
        self.answers = answers
        self.sent = []                                  # every message this unit received
        self.bus = None
        self.present = True

    def reply(self):
        return identity_reply(self.product, self.flash, self.serial, self.tail)

    def rx(self, data):
        if not self.present:
            return
        self.sent.append(bytes(data))
        if data == ID.HS_QUERY and self.answers:
            self.tx(self.reply())

    def tx(self, pkt):
        self.bus.deliver(self, pkt)


class FakeBus:
    def __init__(self, units, names=("WZ FM-1",), gs=True):
        self.units, self.names, self.gs = list(units), names, gs
        for u in self.units:
            u.bus = self
        self.open_handles = []
        self.opens = 0
        self.order = list(range(len(self.units)))
        self.refresh()

    def enumerate(self, in_order, out_order=None, name=None):
        """Windows' numbering: `in_order` / `out_order` are the unit indices in port order (default: the same), each port
        named like the others and numbered by its position; the GS synth takes output 0"""
        out_order = out_order if out_order is not None else in_order
        n = name or self.names[0]
        self.in_units = [self.units[k] for k in in_order if self.units[k].present]
        self.out_units = [self.units[k] for k in out_order if self.units[k].present]
        self.in_names = [f"{n} {i}" if len(self.in_units) > 1 else n for i in range(len(self.in_units))]
        self.out_names = ([f"Microsoft GS Wavetable Synth 0"] if self.gs else []) + \
                         [f"{n} {i + 1}" if len(self.out_units) > 1 else n for i in range(len(self.out_units))]
        self.out_base = 1 if self.gs else 0

    reenumerate = enumerate

    def refresh(self, rotate=0):
        """a unit came or went: everything is numbered again (rotate: the unit order moves, as Windows may)"""
        self.order = self.order[rotate:] + self.order[:rotate]
        for h in list(self.open_handles):                 # the handles of units that left are dead
            if not h["in"].present:
                self.open_handles.remove(h)
        self.enumerate(self.order)

    def ports(self):
        return list(self.in_names), list(self.out_names)

    def open(self, i, j, sink):
        if any(h["i"] == i or h["j"] == j for h in self.open_handles):
            raise OSError("port busy (exclusive)")
        if i >= len(self.in_units) or j >= len(self.out_names):
            raise OSError("no such port")
        h = {"i": i, "j": j, "sink": sink, "in": self.in_units[i],
             "out": self.out_units[j - self.out_base] if j >= self.out_base else None}
        self.open_handles.append(h)
        self.opens += 1
        return h

    def send(self, handle, data):
        if handle["out"] is not None:
            handle["out"].rx(data)

    def close(self, handle):
        self.open_handles.remove(handle)

    def deliver(self, unit, pkt):
        for h in list(self.open_handles):
            if h["in"] is unit:
                h["sink"](bytes(pkt))

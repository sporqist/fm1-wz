#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Offline tests of the hardware test tooling: no MIDI device, no USB. Fake ports and fake units answer with replies built
to EDITOR_PROTOCOL.md or recorded from real units (fixtures/diag_replies.json: three diagnostics answers, one with the
radio down, two linked, 2026-12-09).

    python tools/hwtest/test_hwtest.py          (or: python -m unittest discover -s tools/hwtest -p "test_*.py")"""
import io
import json
import os
import struct
import sys
import tempfile
import threading
import time
import types
import unittest
from contextlib import redirect_stdout
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))

import audio  # noqa: E402
import edproto  # noqa: E402
import fm1_remote  # noqa: E402
import handsoff  # noqa: E402
import harness  # noqa: E402
import run as hwtest  # noqa: E402
import linkdiag  # noqa: E402
import silence  # noqa: E402
import slotc  # noqa: E402
import units as U  # noqa: E402

FIX = json.loads((HERE / "fixtures" / "diag_replies.json").read_text())
A_MAC, B_MAC = "f2:0e:cc:24:21:d4", "ee:bb:25:b1:31:d2"
A_FLASH, B_FLASH = "856014", "B36014"
import fm1_ident  # noqa: E402


# ---- builders: replies as the firmware writes them (EDITOR_PROTOCOL.md, remote_panel.c)
def u14(v):
    return bytes(edproto.u14(v))


def state_block(playing=0, slot=2, var=0, dirty=0, flags=0, sel=0):
    return bytes([playing, slot, var, 0x7F, 0x7F, sel, flags, 0x0F, dirty]) + b"".join(u14(1) for _ in range(4))


def info_reply(seq, firmware="1.4.0", pcount=89, state=None, minor=3, caps=0xFF):
    body = b"HORTATOR\0" + firmware.encode() + b"\0" + bytes([1, minor]) + u14(caps) + bytes([8, 64, pcount, 42, 45]) \
        + u14(151) + u14(96) + bytes([3, 4, 8]) + u14(640) + bytes([1]) + (state or state_block())
    return bytes([0xF0, 0x7D, 0x48, 0x54, edproto.INFO, seq, 0]) + body + b"\xF7"


def ed_error(cmd, seq, rc, detail, msg=""):
    return bytes([0xF0, 0x7D, 0x48, 0x54, cmd, seq, rc, detail]) + msg.encode() + b"\0\xF7"


def diag_reply(kind, now=None, phones_active=None):
    """a recorded diagnostics answer; now patched (u32 at offset 28 of the body), the headphone section's `active` flag
    patched when phones_active is given (the recordings were taken while a headset streamed), the frame re-checked"""
    sysex = bytes.fromhex(FIX[kind])
    if now is None and phones_active is None:
        return sysex
    body = bytearray(linkdiag.answer(sysex))
    if now is not None:
        struct.pack_into("<I", body, 28, now)
    if phones_active is not None:
        at = 316 + linkdiag.RING * (8 + linkdiag.SNAP)
        while at + 2 <= len(body):
            tag, size = chr(body[at]), body[at + 1]
            if tag == "H":
                struct.pack_into("<I", body, at + 2 + 4 * linkdiag.PHONES.index("active"), phones_active)
            at += 2 + size
    return linkdiag.frame(linkdiag.CMD, bytes(body))


def screen_text(rows=None, title="", status="", seq=0, linked=0, fml=0, stream=0, media=0, toast="", sel=0, menu=1):
    lines = [f"RP1 t=1000 cmds=3 ack=ok", f"menu={menu} home=0 page=0 play={seq} seq={seq} lead=-1 busy=0 route=2(OUTPUT)",
             f"fresh=1 input=-------------- notes=0 turning=-------", f"toast={toast}", "btmsg=",
             "guide=0 fail=0 sas_state=0 sas=- name=X mode=-1", f"linked={linked} fml={fml} hp=- media={media} stream={stream}"]
    if rows is None:
        lines.append("K=NONE")
    else:
        lines += ["K=LIST", f"T={title}", f"S={status}", "H=K1 EDIT", f"N={len(rows)} TOP=0 SEL={sel}"]
        lines += [f"R{i} {'>' if i == sel else ' '} {lab}" + (f" | {val}" if val else "") for i, (lab, val) in enumerate(rows)]
    return "\n".join(lines) + "\n"


AUDIO_OUT_OK = screen_text([("ROUTE", "DIGITAL ONLY"), ("SPEAKER EQ", "FLAT"), ("USB LEVEL", "MASTER"),
                            ("LIMITER", "CLASSIC"), ("MONITOR ALIGNMENT", "")], "AUDIO OUTPUT", "USB + BT / ANALOGUE OFF")
AUDIO_OUT_BAD = screen_text([("ROUTE", "PLAY WITH BT"), ("SPEAKER EQ", "FLAT")], "AUDIO OUTPUT", "ANALOGUE ENABLED")


def remote_frame(text):
    return linkdiag.frame(fm1_remote.CMD, text.encode())


# ---- fake MIDI
def hs_reply(product="FM-1_900", flash=None, serial=None):
    """the update handshake's reply: product, NUL, flash id, serial (fm1_ident.parse_identity reads it)"""
    body = bytearray(product.encode() + b"\0").ljust(27, b"\0")
    if serial:
        body[16:22] = bytes.fromhex(serial)
    if flash:
        body[24:27] = bytes.fromhex(flash)
    body = bytes(body)
    msg = bytes([0, 0x59, 0x11, 27, 0, 0]) + body + bytes([~sum(body) & 0xFF])
    return b"\xF0" + fm1_ident.pack7(msg) + b"\xF7"


class FakeDev:
    def __init__(self, name, in_index, out_index, mac=A_MAC, firmware="1.4.0", pcount=89, now=100000, diag="A_linked",
                 flash="auto", serial=None):
        self.name, self.i, self.j = name, in_index, out_index
        self.firmware, self.pcount, self.now, self.diag, self.mac = firmware, pcount, now, diag, mac
        self.received = []
        self.screen = None                      # None: AUDIO_OUT_OK with the transport state
        self.seq = 0
        self.answer_info = True
        self.answer_hs = True                   # the update handshake (every build answers it)
        self.flash = (A_FLASH if mac == A_MAC else B_FLASH) if flash == "auto" else flash   # None: a firmware before the ident build
        self.serial = serial
        self.state = state_block()
        self.ed_override = {}                   # cmd -> reply builder(seq)
        self.phones_active = 0                  # the diagnostics' headphone section: nobody is streaming

    def on(self, data):
        self.received.append(bytes(data))
        if bytes(data) == fm1_ident.HS_QUERY:
            return [hs_reply("FM-1_900", self.flash, self.serial)] if self.answer_hs else []
        e = edproto.parse(data[:-1] + b"\xF7") if data[1:4] == bytes([0x7D, 0x48, 0x54]) else None
        if data[1:4] == bytes([0x7D, 0x48, 0x54]):
            cmd, seq = data[4], data[5]
            if cmd in self.ed_override:
                return [self.ed_override[cmd](seq)]
            if cmd == edproto.INFO and self.answer_info:
                return [info_reply(seq, self.firmware, self.pcount, self.state)]
            return []
        body = linkdiag.answer(data)
        if body is not None:
            self.now += 50
            sysex = diag_reply(self.diag, self.now, self.phones_active)
            return [sysex]
        body = fm1_remote.reply_body(data, fm1_remote.CMD)
        if body is not None:
            if body[0] == 3 and body[1] == 10:                      # TAP PLAY
                self.seq ^= 1
            text = self.screen or screen_text([("ROUTE", "DIGITAL ONLY"), ("SPEAKER EQ", "FLAT"), ("USB LEVEL", "MASTER"),
                                               ("LIMITER", "CLASSIC"), ("MONITOR ALIGNMENT", "")], "AUDIO OUTPUT",
                                              "USB + BT / ANALOGUE OFF", seq=self.seq, menu=0)
            return [remote_frame(text)]
        return []


class FakeMidi:
    def __init__(self, ins, outs, devs):
        self.ins, self.outs, self.devs = ins, outs, devs
        self.log = []
        self.open_count = 0

    def ports(self):
        return list(self.ins), list(self.outs)

    def open(self, i, j, sink):
        self.open_count += 1
        return (i, j, sink)

    def send(self, handle, data):
        i, j, sink = handle
        self.log.append((j, bytes(data)))
        for d in self.devs:
            if d.j == j:
                for r in d.on(data):
                    if d.i == i:
                        sink(r)

    def close(self, handle):
        pass

    def sent_to(self, j):
        return [m for k, m in self.log if k == j]


def two_unit_midi(swap_numbers=True):
    """the Windows picture: inputs 'WZ FM-1 0/1', outputs 'WZ FM-1 1/2' behind the GS Wavetable synth. Device X is on
    input 0 and output 2 ('WZ FM-1 2'), Y on input 1 and output 1: the name numbers say the opposite pairing."""
    ins = ["WZ FM-1 0", "WZ FM-1 1", "MIDI Through"]
    outs = ["Microsoft GS Wavetable Synth 0", "WZ FM-1 1", "WZ FM-1 2"]
    x = FakeDev("X", 0, 2, mac=A_MAC, diag="A_linked")
    y = FakeDev("Y", 1, 1, mac=B_MAC, diag="B_linked")
    return FakeMidi(ins, outs, [x, y]), x, y


# ---- tests
U.HUSH_S = 0
DISC = lambda midi: U.discover(midi, timeout=0.05, settle=0.0)  # noqa: E731


class Pairing(unittest.TestCase):
    def test_ports_are_paired_by_answer_not_by_name(self):
        midi, x, y = two_unit_midi()
        pairs = DISC(midi)
        got = {(p.in_index, p.out_index) for p in pairs}
        self.assertEqual(got, {(0, 2), (1, 1)})                    # not (0,1) and (1,2), which the numbers suggest
        self.assertEqual(midi.sent_to(0), [])                      # the GS Wavetable synth never gets a byte
        self.assertTrue(all(p.info["magic"] == "HORTATOR" for p in pairs))

    def test_pairing_is_by_the_handshake(self):
        midi, x, y = two_unit_midi()
        pairs = DISC(midi)
        self.assertTrue(all(m[1] == fm1_ident.HS_QUERY or m[1][:4] == bytes([0xF0, 0x7D, 0x48, 0x54]) for m in midi.log))
        self.assertEqual({p.identity.flash_id for p in pairs}, {A_FLASH, B_FLASH})
        by_unit = {p.identity.flash_id: (p.in_index, p.out_index) for p in pairs}
        self.assertEqual(by_unit[A_FLASH], (0, 2))                 # X is A: input 0, output 2 (not the numbers' 1)
        self.assertEqual(by_unit[B_FLASH], (1, 1))

    def test_a_unit_that_does_not_answer_the_handshake_is_absent(self):
        midi, x, y = two_unit_midi()
        y.answer_hs = False
        self.assertEqual([(p.in_index, p.out_index) for p in DISC(midi)], [(0, 2)])

    def test_an_old_firmware_unit_is_paired_and_has_no_id(self):
        midi, x, y = two_unit_midi()
        x.flash = None
        pairs = {(p.in_index, p.out_index): p for p in DISC(midi)}
        self.assertEqual(set(pairs), {(0, 2), (1, 1)})
        self.assertIsNone(pairs[(0, 2)].identity.flash_id)

    def test_a_unit_that_does_not_answer_is_absent(self):
        midi, x, y = two_unit_midi()
        y.answer_info = False
        self.assertEqual([(p.in_index, p.out_index) for p in DISC(midi)], [(0, 2)])

    def test_stale_answer_with_another_sequence_number_is_ignored(self):
        midi, x, y = two_unit_midi()
        x.ed_override[edproto.INFO] = lambda seq: info_reply(seq % 126 + 1)       # an answer to someone else's query
        self.assertEqual([(p.in_index, p.out_index) for p in DISC(midi)], [(1, 1)])

    def test_update_mode_port_is_not_asked(self):
        midi, x, y = two_unit_midi()
        midi.outs[2] = "Felucca Update 2"
        self.assertEqual([(p.in_index, p.out_index) for p in DISC(midi)], [(1, 1)])
        self.assertEqual(midi.sent_to(2), [])

    def test_not_a_hortator(self):
        midi, x, y = two_unit_midi()
        x.ed_override[edproto.INFO] = lambda seq: bytes([0xF0, 0x7D, 0x48, 0x54, 1, seq, 0]) + b"FELUCCA\0" + b"1\0" + b"\xF7"
        self.assertEqual([(p.in_index, p.out_index) for p in DISC(midi)], [(1, 1)])


class Identity(unittest.TestCase):
    def rig(self, midi):
        pairs = DISC(midi)
        units = [U.Unit(midi, pp) for pp in pairs]
        for u in units:
            U.read_identity(u, bring_up_radio=False)
        return units

    def roles(self, **kw):
        return U.load_roles(str(HERE / "no-such-roles.json"), **kw)

    def test_roles_by_flash_id_whatever_the_port_order(self):
        for swap in (False, True):
            midi, x, y = two_unit_midi()
            if swap:                                               # the units re-enumerate under each other's numbers
                x.i, y.i, x.j, y.j = y.i, x.i, y.j, x.j
            units = self.rig(midi)
            m = U.assign_roles(units, self.roles(a_flash=A_FLASH, b_flash=B_FLASH))
            self.assertEqual(m["A"].ident["flash_id"], A_FLASH)
            self.assertEqual(m["B"].ident["flash_id"], B_FLASH)
            self.assertEqual(m["A"].pp.out_index, 2 if not swap else 1)   # A's own output, found by measurement

    def test_roles_by_radio_address_when_the_firmware_has_no_flash_id(self):
        for swap in (False, True):
            midi, x, y = two_unit_midi()
            x.flash = y.flash = None                               # builds before the ident build
            if swap:
                x.i, y.i, x.j, y.j = y.i, x.i, y.j, x.j
            units = self.rig(midi)
            m = U.assign_roles(units, self.roles(a_mac=A_MAC, b_mac=B_MAC))
            self.assertEqual(m["A"].ident["mac"], A_MAC)
            self.assertEqual(m["B"].ident["mac"], B_MAC)

    def test_old_firmware_without_a_radio_address_is_unknown_not_the_leftover(self):
        midi, x, y = two_unit_midi()
        x.flash = None
        x.diag = "zero"                                            # no flash id and the radio is down
        units = self.rig(midi)
        with self.assertRaises(ValueError) as e:
            U.assign_roles(units, self.roles(a_flash=A_FLASH, b_flash=B_FLASH))
        self.assertIn("unknown", str(e.exception))                 # B has its id; A is NOT assumed to be "the other one"

    def test_a_third_unit_is_an_error_not_a_guess(self):
        midi, x, y = two_unit_midi()
        units = self.rig(midi)
        with self.assertRaises(ValueError):
            U.assign_roles(units, self.roles(a_flash="123456", b_flash=B_FLASH))

    def test_b_is_not_assumed_when_no_b_id_is_listed(self):
        midi, x, y = two_unit_midi()
        with self.assertRaises(ValueError):
            U.assign_roles(self.rig(midi), self.roles(a_mac=A_MAC))

    def test_flash_id_and_radio_address_that_disagree_are_a_conflict(self):
        midi, x, y = two_unit_midi()
        units = self.rig(midi)
        with self.assertRaises(ValueError) as e:
            U.assign_roles(units, self.roles(a_flash=A_FLASH, a_mac="11:22:33:44:55:66", b_flash=B_FLASH, b_mac=B_MAC))
        self.assertIn("conflict", str(e.exception))

    def test_the_host_page_is_not_opened_when_the_flash_id_says_who_it_is(self):
        midi, x, y = two_unit_midi()
        x.diag = "zero"
        roles = self.roles(a_flash=A_FLASH, b_flash=B_FLASH)
        pairs = DISC(midi)
        u = U.Unit(midi, [p for p in pairs if p.identity.flash_id == A_FLASH][0])
        U.read_identity(u, roles=roles)                            # bring_up_radio defaults to True
        self.assertEqual(u.ident["how"], "diagnostics")
        self.assertIsNone(u.ident["mac"])
        self.assertFalse(any(b"HOST" in m for _, m in midi.log))

    def test_zero_radio_address_is_refused_when_nothing_else_tells_the_unit(self):
        midi, x, y = two_unit_midi()
        x.flash = None
        x.diag = "zero"
        units = self.rig(midi)
        with self.assertRaises(ValueError):
            U.assign_roles(units, self.roles(a_mac=A_MAC, b_mac=B_MAC))

    def test_roles_file(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "r.json"
            p.write_text(json.dumps({"A": A_MAC.upper(), "B": None}))                   # the old form
            r = U.load_roles(str(p))
            self.assertEqual((r.table["A"].mac, r.table["B"].mac), (A_MAC.replace(":", "").upper(), None))
            self.assertEqual(U.load_roles(str(p), b_mac=B_MAC).table["B"].mac, B_MAC.replace(":", "").upper())
            p.write_text(json.dumps({"A": {"flash_id": "0x856014"}, "B": {"flash_id": "B36014", "serial": "EEBB25B131D2"}}))
            r = U.load_roles(str(p), a_mac=A_MAC)
            self.assertEqual((r.table["A"].flash_id, r.table["A"].mac, r.table["B"].serial),
                             (A_FLASH, A_MAC.replace(":", "").upper(), "EEBB25B131D2"))
        ex = json.loads((HERE / "roles.example.json").read_text())
        self.assertEqual((ex["A"]["mac"], ex["A"]["flash_id"], ex["B"]["flash_id"]), (A_MAC, "0x856014", "0xB36014"))

    def test_firmware_compatibility(self):
        midi, x, y = two_unit_midi()
        u = self.rig(midi)
        m = U.assign_roles(u, U.load_roles(str(HERE / "no-such-roles.json"), a_mac=A_MAC, b_mac=B_MAC, a_flash=A_FLASH, b_flash=B_FLASH))
        self.assertTrue(U.compat(list(m.values()))["ok"])
        y.pcount = 82                                              # one unit from before the arp merge
        u = self.rig(midi)
        m = U.assign_roles(u, U.load_roles(str(HERE / "no-such-roles.json"), a_mac=A_MAC, b_mac=B_MAC, a_flash=A_FLASH, b_flash=B_FLASH))
        c = U.compat(list(m.values()))
        self.assertFalse(c["ok"])
        self.assertTrue(any("pcount" in p for p in c["problems"]), c["problems"])
        y.pcount, y.firmware = 89, "1.3.0"
        m = U.assign_roles(self.rig(midi), U.load_roles(str(HERE / "no-such-roles.json"), a_mac=A_MAC, b_mac=B_MAC, a_flash=A_FLASH, b_flash=B_FLASH))
        self.assertTrue(any("firmware" in p for p in U.compat(list(m.values()))["problems"]))
        self.assertTrue(any("expected" in p for p in U.compat(list(m.values()), expect_firmware="1.4.0")["problems"]))

    def test_different_diagnostics_layout_is_a_different_build(self):
        midi, x, y = two_unit_midi()
        x.diag = "zero"                                            # 1279 B, with the reset section; the linked ones have none
        u = self.rig(midi)
        for q in u:
            q.ident["mac"] = q.ident["mac"] or (A_MAC if q.pp.in_index == 0 else B_MAC)
        m = U.assign_roles(u, U.load_roles(str(HERE / "no-such-roles.json"), a_mac=A_MAC, b_mac=B_MAC, a_flash=A_FLASH, b_flash=B_FLASH))
        self.assertTrue(any("different builds" in p for p in U.compat(list(m.values()))["problems"]))


class SilenceRule(unittest.TestCase):
    def S(self, text):
        return fm1_remote.Screen(text)

    def test_route_verdict(self):
        self.assertTrue(silence.route_verdict(self.S(AUDIO_OUT_OK))["ok"])
        v = silence.route_verdict(self.S(AUDIO_OUT_BAD))
        self.assertFalse(v["ok"])
        self.assertIn("PLAY WITH BT", v["why"])
        # DIGITAL ONLY but the status line does not confirm the analogue output off: not accepted
        t = screen_text([("ROUTE", "DIGITAL ONLY")], "AUDIO OUTPUT", "ANALOGUE ENABLED")
        self.assertFalse(silence.route_verdict(self.S(t))["ok"])
        # the wrong page
        self.assertFalse(silence.route_verdict(self.S(screen_text([("ROUTE", "DIGITAL ONLY")], "SESSION", "ANALOGUE OFF")))["ok"])
        # an unreadable screen
        self.assertFalse(silence.route_verdict(self.S(screen_text(None)))["ok"])

    def test_phones_verdict(self):
        off = screen_text([("CONNECT", "AB12"), ("PAIR NEW", ""), ("BLUETOOTH", "ON")], "HEADPHONES", "DISCONNECTED")
        self.assertEqual(silence.phones_verdict(self.S(off)), dict(live=False, volume=None, ok=True, why="", stream="0", media="0"))
        loud = screen_text([("K1 VOLUME", "64/127"), ("DISCONNECT", "")], "BUDS", "AUDIO SENDING", stream=1)
        v = silence.phones_verdict(self.S(loud))
        self.assertEqual((v["live"], v["volume"], v["ok"]), (True, 64, False))
        zero = screen_text([("K1 VOLUME", "0/127"), ("DISCONNECT", "")], "BUDS", "AUDIO SENDING", stream=1)
        self.assertTrue(silence.phones_verdict(self.S(zero))["ok"])
        na = screen_text([("K1 VOLUME", "N/A")], "BUDS", "AUDIO SENDING", stream=1)
        v = silence.phones_verdict(self.S(na))
        self.assertFalse(v["ok"])
        self.assertEqual(v["volume"], "N/A")
        # streaming but no volume row anywhere on the page: not silent
        self.assertFalse(silence.phones_verdict(self.S(screen_text([("DISCONNECT", "")], "BUDS", "x", stream=1)))["ok"])


class StubUnit:
    """what ensure_silent() needs from a unit, and a record of what it did"""
    role, name = "A", "A:stub"

    def __init__(self, route_text=AUDIO_OUT_OK, volume=None, fixable=False):
        self.route_text, self.volume, self.fixable = route_text, volume, fixable
        self.page, self.calls, self.silent_ok, self.last_now = "", [], False, None
        self.seq = 0

    def stop_if_playing(self, force=False):
        self.calls.append("stop")
        return fm1_remote.Screen(screen_text(None, seq=self.seq))

    def nav(self, rows):
        self.page = rows[0]
        self.calls.append(("nav", rows[0]))
        return self.settle()

    def home(self):
        self.calls.append("home")

    def select(self, label):
        return self.settle()

    def turn(self, knob, n):
        self.calls.append(("turn", knob, n))
        if self.page == "HEADPHONES" and knob == "K1" and self.volume is not None:
            self.volume = max(0, self.volume + n // 2)
        if self.page == "AUDIO OUTPUT" and self.fixable:
            self.route_text = AUDIO_OUT_OK

    def settle(self, pred=None, timeout=0):
        if self.page == "AUDIO OUTPUT":
            return fm1_remote.Screen(self.route_text)
        if self.volume is None:
            t = screen_text([("CONNECT", "AB12")], "HEADPHONES", "DISCONNECTED")
        else:
            t = screen_text([("K1 VOLUME", f"{self.volume}/127")], "BUDS", "AUDIO SENDING", stream=1)
        return fm1_remote.Screen(t)

    def diag(self):
        return {"now": 5000}


class Guard(unittest.TestCase):
    def setUp(self):
        silence.VOL_WAIT_S = 0.02

    def tearDown(self):
        silence.VOL_WAIT_S = 4.0

    def test_passes_on_digital_only_without_a_headset(self):
        u = StubUnit()
        rec = silence.ensure_silent(u)
        self.assertTrue(u.silent_ok)
        self.assertEqual(rec["route"]["route"], "DIGITAL ONLY")
        self.assertFalse(rec["phones"]["live"])
        self.assertEqual(u.last_now, 5000)

    def test_aborts_on_another_route_and_changes_nothing(self):
        u = StubUnit(AUDIO_OUT_BAD)
        with self.assertRaises(silence.Unsilent):
            silence.ensure_silent(u)
        self.assertFalse(u.silent_ok)
        self.assertFalse([c for c in u.calls if c[0] == "turn"] if any(isinstance(c, tuple) for c in u.calls) else False)

    def test_fix_route_sets_it(self):
        u = StubUnit(AUDIO_OUT_BAD, fixable=True)
        rec = silence.ensure_silent(u, fix=True)
        self.assertTrue(u.silent_ok and rec["route_fixed"])

    def test_headset_volume_is_lowered_to_zero(self):
        u = StubUnit(volume=100)
        silence.ensure_silent(u)
        self.assertEqual(u.volume, 0)
        self.assertTrue(u.silent_ok)

    def test_headset_that_will_not_go_down_aborts(self):
        u = StubUnit(volume=100)
        u.turn = lambda knob, n: None
        with self.assertRaises(silence.Unsilent):
            silence.ensure_silent(u)
        self.assertFalse(u.silent_ok)

    def test_headset_without_volume_control_aborts(self):
        u = StubUnit(volume=5)
        u.settle = lambda pred=None, timeout=0: fm1_remote.Screen(screen_text([("K1 VOLUME", "N/A")], "BUDS", "x", stream=1)) \
            if u.page == "HEADPHONES" else fm1_remote.Screen(AUDIO_OUT_OK)
        with self.assertRaises(silence.Unsilent):
            silence.ensure_silent(u)

    def test_playing_unit_that_will_not_stop_aborts(self):
        u = StubUnit()
        u.seq = 1
        with self.assertRaises(silence.Unsilent):
            silence.ensure_silent(u)

    def test_one_failure_revokes_all(self):
        a, b = StubUnit(), StubUnit(AUDIO_OUT_BAD)
        with self.assertRaises(silence.Unsilent):
            silence.guard([a, b])
        self.assertFalse(a.silent_ok or b.silent_ok)


class AudibleGate(unittest.TestCase):
    def unit(self):
        midi, x, y = two_unit_midi()
        pp = DISC(midi)[0]
        midi.log.clear()
        return U.Unit(midi, pp, role="A"), midi, x

    def test_nothing_audible_is_sent_to_an_unverified_unit(self):
        u, midi, dev = self.unit()
        for fn in (lambda: u.audible_tap("PLAY"), lambda: u.audible_down("C4")):
            with self.assertRaises(U.SilenceError):
                fn()
        self.assertEqual([m for _, m in midi.log if fm1_remote.reply_body(m, fm1_remote.CMD) is not None], [])

    def test_a_restart_revokes_the_silence_mark(self):
        u, midi, dev = self.unit()
        u.silent_ok, u.last_now = True, 90000
        dev.now = 100                                              # the unit rebooted: its uptime is small again
        with self.assertRaises(U.SilenceError):
            u.audible_tap("PLAY", expect_change=False)
        self.assertFalse(u.silent_ok)

    def test_verified_and_running_unit_is_tapped(self):
        u, midi, dev = self.unit()
        u.silent_ok, u.last_now = True, 1
        u.audible_tap("PLAY", expect_change=False)
        ops = [fm1_remote.reply_body(m, fm1_remote.CMD)[0] for _, m in midi.log if fm1_remote.reply_body(m, fm1_remote.CMD) is not None]
        self.assertIn(3, ops)                                       # a TAP went out
        u.allup()


class EditorClient(unittest.TestCase):
    def setUp(self):
        self.midi, self.x, self.y = two_unit_midi()
        self.u = U.Unit(self.midi, DISC(self.midi)[0], role="A")

    def test_info(self):
        i = self.u.info()
        self.assertEqual((i["firmware"], i["pcount"], i["state"]["slot"]), ("1.4.0", 89, 2))

    def test_refusal_becomes_edcerror(self):
        self.x.ed_override[edproto.CUE] = lambda seq: ed_error(edproto.CUE, seq, 2, 4, "SLOT C EMPTY")
        with self.assertRaises(U.EdError) as c:
            self.u.ed(*edproto.req_cue(0, 2))
        self.assertEqual((c.exception.rc, c.exception.detail, c.exception.msg), (2, 4, "SLOT C EMPTY"))

    def test_timeout_when_silent(self):
        self.x.ed_override[edproto.GET] = lambda seq: b""
        t0 = time.time()
        with self.assertRaises(TimeoutError):
            self.u.ed(edproto.GET, b"\0\0\0\0\1", timeout=0.05, tries=2)
        self.assertLess(time.time() - t0, 2)

    def test_pushes_are_kept_apart_from_replies(self):
        self.u.sink(bytes([0xF0, 0x7D, 0x48, 0x54, 0x41, 0x7F]) + state_block() + b"\xF7")
        self.assertEqual(len(self.u.pushes), 1)
        self.assertEqual(self.u.info()["firmware"], "1.4.0")


class Codec(unittest.TestCase):
    def test_pack7_roundtrip(self):
        data = bytes(range(256))
        packed = edproto.pack7(data)
        self.assertEqual(len(packed), 293)                          # "256 bytes pack to 293"
        self.assertTrue(all(b < 128 for b in packed))
        self.assertEqual(edproto.unpack7(bytes(packed)), data)

    def test_info_state_and_cue(self):
        i = edproto.parse_info(info_reply(5, state=state_block(playing=1, slot=1, dirty=0b101))[7:-1])
        self.assertEqual((i["state"]["playing"], i["state"]["slot"], i["state"]["dirty"], i["state"]["vmask"]), (1, 1, 5, [1] * 4))
        self.assertEqual(i["caps"], 0xFF)
        c = edproto.parse_cue(bytes([0, 2]) + state_block(slot=2))
        self.assertEqual((c["kind"], c["n"], c["state"]["slot"]), (0, 2, 2))

    def test_dump_steps_locks_backup(self):
        v14 = lambda v: u14(v + 8192)                                       # noqa: E731
        d = edproto.parse_dump(bytes([3, 7]) + u14(100) + bytes([0, 3]) + v14(-5) + v14(0) + v14(9) + bytes([2]) + v14(1) + v14(2))
        self.assertEqual((d["track"], d["knobs"], d["globals"]), (3, [-5, 0, 9], [1, 2]))
        steps = b"".join(bytes([1 if i in (0, 4) else 0, 0, 60]) for i in range(64))
        s = edproto.parse_steps(bytes([0x7F, 0, 2, 1, 1, 16, 4, 0, 0]) + steps + bytes([64] * 64))
        self.assertEqual((s["on"], s["timing"], s["nudge"][0]), ([0, 4], [16, 4, 0, 0], 0))
        lk = edproto.parse_locks(bytes([0x7F, 2]) + u14(1) + u14(0) + bytes([1, 4, 9, 2]) + v14(-3))
        self.assertEqual(lk["events"], [(4, 9, 2, -3)])
        ent = bytes([13]) + b"".join(bytes([o, 1 if o in (3, 7) else 0]) + u14(3840) + bytes(edproto.u35(0xDEADBEEF)) +
                                     bytes(edproto.u35(7)) + bytes([1 if o == 3 else 0]) for o in range(13))
        lst = edproto.parse_backup_list(ent)
        self.assertEqual((lst[3].present, lst[3].size, lst[3].crc, lst[3].seq, edproto.backup_flags(lst[3].flags)),
                         (1, 3840, 0xDEADBEEF, 7, ["UNSAVED"]))
        piece = bytes([3]) + u14(256) + u14(5) + bytes(edproto.pack7(b"hello"))
        self.assertEqual(edproto.parse_backup_piece(piece)["data"], b"hello")

    def test_restore_requests(self):
        rec = b"FDRG" + bytes(3836)
        reqs = edproto.restore_requests(2, [rec, b"", b""])
        self.assertEqual(reqs[0][1][:3], bytes([0, 1, 2]))                  # BEGIN, project, slot C
        self.assertEqual(len(reqs), 1 + 15 + 1)                             # BEGIN, 15 pieces of 256 B, COMMIT
        self.assertEqual(reqs[-1][1], bytes([2]))
        self.assertTrue(all(len(a) <= 640 and all(b < 128 for b in a) for _, a in reqs))
        self.assertEqual(edproto.frame(19, 1, reqs[-1][1])[-1], 0xF7)

    def test_a_frame_refuses_data_bytes_over_7_bits(self):
        with self.assertRaises(AssertionError):
            edproto.frame(1, 1, bytes([0x80]))


class FakeEditorUnit:
    """the four project slots as the editor protocol shows them (record, lock bank, variations each; slot index k: objects
    1+k, 5+k, 9+k)"""
    role, name = "A", "A:fake"

    def __init__(self, present=(1, 1, 1, 1), dirty=0, loaded=0, c_present=None, c_dirty=False, other_dirty=0):
        if c_present is not None:                           # the old slot-C-only form
            present = (1, 1, int(c_present), 1)
        self.slots = {k: [b"FDRG%d" % k + bytes(40), b"LKB1%d" % k + bytes(10), b"VAR1%d" % k + bytes(5)] for k in range(4)}
        self.present = list(present)
        self.dirty = dirty | other_dirty | (4 if c_dirty else 0)
        self.loaded, self.restored = loaded, []
        self.ident, self.cue_refused = {"mac": A_MAC}, False
        self.stopped = 0
        self.also_change = None                             # slot index a restore also (wrongly) changes
        self.panel_loads, self.cues = [], []                # slots loaded from the panel / by CUE, in order
        self.panel_fails = False

    @property
    def parts(self):                                        # the old tests' view: slot C
        return self.slots[2]

    @parts.setter
    def parts(self, v):
        self.slots[2] = list(v)

    def stop_if_playing(self, force=False):
        self.stopped += 1
        return fm1_remote.Screen(screen_text(None, seq=0))

    def state(self):
        return dict(playing=0, slot=self.loaded, dirty=self.dirty, noflash=False, restoring=False)

    def backup_list(self):
        import zlib
        out = {}
        for o in range(13):
            k = (o - 1) % 4 if 1 <= o <= 12 else None
            pres = k is not None and self.present[k]
            data = self.slots[k][(o - 1) // 4] if pres else b""
            out[o] = edproto.BackupEntry(o, int(pres), len(data), zlib.crc32(data) if pres else 0, 5,
                                         1 if k is not None and self.dirty >> k & 1 else 0)
        return out

    def backup_read(self, e):
        return self.slots[(e.obj - 1) % 4][(e.obj - 1) // 4]

    def ed(self, cmd, args=b"", **kw):
        if self.cue_refused:
            raise U.EdError(cmd, 2, 4, "SLOT EMPTY")
        if self.loaded not in (0, 1, 2, 3):                 # the firmware: cue_slot with nothing loaded
            raise U.EdError(cmd, 2, 3, "SAVE TO A SLOT FIRST")
        self.loaded = args[1]
        self.cues.append(args[1])
        return type("R", (), {"body": bytes([0, 2]) + state_block(slot=self.loaded)})

    def load_slot_panel(self, slot, discard=False):
        if self.panel_fails:
            raise RuntimeError("could not load from the panel")
        self.panel_loads.append((slot, discard))
        self.loaded = slot
        self.dirty &= ~(1 << slot)
        return self.state()

    def restore_project(self, slot, parts):
        self.restored.append((slot, list(parts)))
        self.slots[slot] = list(parts)
        self.present[slot] = 1
        self.dirty &= ~(1 << slot)
        if self.also_change is not None:
            self.slots[self.also_change][0] = b"CHANGED" + bytes(5)


class SlotCGuard(unittest.TestCase):
    def test_backup_load_and_unchanged_finish(self):
        u = FakeEditorUnit()
        with tempfile.TemporaryDirectory() as d:
            sc = slotc.SlotC(u, d, lambda m: None, slot=2)
            r = sc.prepare()
            self.assertEqual((u.loaded, r["empty"], r["sizes"]), (2, False, [45, 15, 10]))
            self.assertEqual((Path(r["backup"]) / "record.bin").read_bytes(), u.parts[0])
            self.assertEqual(len(r["sha256"]), 64)                  # the backup's hash is logged
            self.assertEqual(sorted(r["others_before"]), ["A", "B", "D"])
            f = sc.finish()
            self.assertEqual(f["action"], "unchanged")
            self.assertTrue(f["others_unchanged"])
            self.assertEqual(u.restored, [])

    def test_edits_are_given_back(self):
        u = FakeEditorUnit()
        with tempfile.TemporaryDirectory() as d:
            sc = slotc.SlotC(u, d, lambda m: None, slot=2)
            sc.prepare()
            saved = list(u.parts)
            u.dirty |= 4                                            # a test edited the loaded slot
            r = sc.finish()
            self.assertEqual(r["action"], "restored")
            self.assertEqual(u.restored, [(2, saved)])              # the scratch slot only, the saved bytes
            self.assertTrue(r["verified"] and r["others_unchanged"])

    def test_any_slot_can_be_the_scratch_slot_and_only_it_is_written(self):
        for k in range(4):
            u = FakeEditorUnit()
            others = {j: list(u.slots[j]) for j in range(4) if j != k}
            with tempfile.TemporaryDirectory() as d:
                sc = slotc.ScratchSlot(u, d, lambda m: None, slot=k)
                sc.prepare()
                self.assertEqual(u.loaded, k)
                u.slots[k][0] = b"EDITED" + bytes(3)               # the test edits the loaded scratch slot
                u.dirty |= 1 << k
                r = sc.finish()
            self.assertEqual([x[0] for x in u.restored], [k])
            self.assertTrue(r["others_unchanged"] and r["verified"])
            self.assertEqual({j: u.slots[j] for j in range(4) if j != k}, others)

    def test_a_write_to_another_slot_is_detected(self):
        u = FakeEditorUnit()
        with tempfile.TemporaryDirectory() as d:
            sc = slotc.ScratchSlot(u, d, lambda m: None, slot=0)
            sc.prepare()
            u.dirty |= 1
            u.slots[0][0] = b"EDITED"
            u.also_change = 2                                       # something wrote slot C as well
            r = sc.finish()
        self.assertFalse(r["others_unchanged"])
        self.assertIn("C", r["others_changed"])

    def test_the_other_slots_are_read_before_the_first_write(self):
        u = FakeEditorUnit()
        with tempfile.TemporaryDirectory() as d:
            sc = slotc.ScratchSlot(u, d, lambda m: None, slot=0)
            sc.prepare()
            self.assertEqual(set(sc.others_before), {"B", "C", "D"})
            self.assertEqual(u.restored, [])

    def test_other_slots_with_unsaved_changes_abort(self):
        for dirty in (1, 2, 8):
            u = FakeEditorUnit(other_dirty=dirty)
            with tempfile.TemporaryDirectory() as d:
                with self.assertRaises(slotc.ScratchError):
                    slotc.SlotC(u, d, lambda m: None, slot=2).prepare()
            self.assertEqual(u.loaded, 0)                           # nothing was cued

    def test_unsaved_scratch_aborts_unless_discard(self):
        u = FakeEditorUnit(c_dirty=True)
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(slotc.ScratchError):
                slotc.SlotC(u, d, lambda m: None, slot=2).prepare()
            slotc.SlotC(u, d, lambda m: None, discard_edits=True, slot=2).prepare()

    def test_empty_scratch_cannot_be_cued_and_is_not_restored(self):
        u = FakeEditorUnit(c_present=False)
        u.cue_refused = True
        with tempfile.TemporaryDirectory() as d:
            sc = slotc.SlotC(u, d, lambda m: None, slot=2)
            with self.assertRaises(slotc.ScratchError) as e:
                sc.prepare()
            self.assertIn("seed-c", str(e.exception))
            self.assertEqual(sc.finish()["action"], "none: C was empty")
            self.assertEqual(u.restored, [])

    def test_nothing_loaded_is_loaded_from_the_panel_not_by_cue(self):
        """measured 2026-12-09: unit B had no project (state slot 127); CUE was refused with SAVE TO A SLOT FIRST"""
        u = FakeEditorUnit(loaded=127)
        with tempfile.TemporaryDirectory() as d:
            sc = slotc.ScratchSlot(u, d, lambda m: None, discard_edits=True, slot=0)
            r = sc.prepare()
            self.assertEqual((u.loaded, u.panel_loads, u.cues), (0, [(0, True)], []))
            self.assertIsNone(r["was_loaded"])
            f = sc.finish()
        self.assertEqual(f["action"], "unchanged")
        self.assertEqual((f["loaded_before"], f["loaded_after"]), (None, "A"))     # cannot unload: left, and logged
        self.assertIn("left loaded", f["note"])
        self.assertTrue(f["others_unchanged"])
        self.assertEqual(u.restored, [])

    def test_nothing_loaded_needs_discard_and_a_present_slot(self):
        u = FakeEditorUnit(loaded=127)
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(slotc.ScratchError) as e:
                slotc.ScratchSlot(u, d, lambda m: None, slot=0).prepare()          # no --discard-scratch-edits
            self.assertIn("--discard-scratch-edits", str(e.exception))
            u2 = FakeEditorUnit(present=(0, 1, 1, 1), loaded=127)
            with self.assertRaises(slotc.ScratchError) as e:
                slotc.ScratchSlot(u2, d, lambda m: None, discard_edits=True, slot=0).prepare()
            self.assertIn("seed-c", str(e.exception))
            u3 = FakeEditorUnit(loaded=127)
            u3.panel_fails = True
            with self.assertRaises(slotc.ScratchError):
                slotc.ScratchSlot(u3, d, lambda m: None, discard_edits=True, slot=0).prepare()
        for x in (u, u2, u3):
            self.assertEqual(x.restored, [])

    def test_owners_c_is_cued_away_from_and_loaded_again_and_never_written(self):
        u = FakeEditorUnit(loaded=2)
        c_before = list(u.slots[2])
        with tempfile.TemporaryDirectory() as d:
            sc = slotc.ScratchSlot(u, d, lambda m: None, discard_edits=True, slot=0)
            r = sc.prepare()
            self.assertEqual((u.loaded, u.cues, r["was_loaded"]), (0, [0], "C"))
            u.slots[0][0] = b"EDITED" + bytes(3)                                   # the test edits the scratch slot
            u.dirty |= 1
            f = sc.finish()
        self.assertEqual((f["action"], f["verified"]), ("restored", True))
        self.assertEqual((u.loaded, f["loaded_after"], f["loaded_before"], f["restored_loaded"]), (2, "C", "C", True))
        self.assertEqual(u.cues, [0, 2])
        self.assertEqual([x[0] for x in u.restored], [0])                           # slot A only
        self.assertEqual(u.slots[2], c_before)                                      # C never written
        self.assertTrue(f["others_unchanged"])

    def test_if_the_owners_slot_cannot_be_loaded_again_the_scratch_slot_stays_loaded_and_is_logged(self):
        u = FakeEditorUnit(loaded=2)
        with tempfile.TemporaryDirectory() as d:
            sc = slotc.ScratchSlot(u, d, lambda m: None, slot=0)
            sc.prepare()
            u.present[2] = 0
            f = sc.finish()
        self.assertEqual((u.loaded, f["loaded_after"], f["loaded_before"]), (0, "A", "C"))
        self.assertIn("scratch slot left loaded", f["note"])
        self.assertEqual(u.restored, [])

    def test_seed_from_any_slot_but_the_scratch_slot(self):
        for src in (0, 1, 3, 2):                                                    # C too, when C is not the scratch slot
            u = FakeEditorUnit(present=(1, 1, 1, 0))
            if src == 3:
                continue
            slotc.seed(u, src, lambda m: None, 3)
            self.assertEqual([x[0] for x in u.restored], [3])
            self.assertEqual(u.slots[3], u.slots[src])
        u = FakeEditorUnit(present=(1, 1, 1, 0))
        with self.assertRaises(slotc.ScratchError):
            slotc.seed(u, 3, lambda m: None, 3)
        p = hwtest.parser().parse_args(["seed-c", "--scratch-slot", "A", "--from", "c"])
        self.assertEqual(p.src, "C")
        with self.assertRaises(SystemExit):
            hwtest.parser().parse_args(["seed-c", "--scratch-slot", "A", "--from", "E"])

    def test_seed_never_overwrites_and_needs_a_slot(self):
        u = FakeEditorUnit()
        with self.assertRaises(slotc.ScratchError):
            slotc.seed(u, 0, lambda m: None, 2)
        with self.assertRaises(slotc.ScratchError):
            slotc.seed(u, 0, lambda m: None)                        # no scratch slot: refused
        self.assertEqual(u.restored, [])
        u = FakeEditorUnit(present=(1, 1, 0, 1))
        slotc.seed(u, 0, lambda m: None, 2)
        self.assertEqual([x[0] for x in u.restored], [2])

    # ---- no silent default
    def args(self, **kw):
        import argparse
        d = dict(scratch_slot=None, discard_c_edits=False, discard_scratch_edits=False)
        d.update(kw)
        return argparse.Namespace(**d)

    def test_a_test_that_writes_a_slot_is_refused_without_a_scratch_slot(self):
        with self.assertRaises(slotc.ScratchError) as e:
            slotc.require_scratch(self.args(), True)
        self.assertIn("--scratch-slot", str(e.exception))
        self.assertIsNone(slotc.require_scratch(self.args(), False))      # read-only tests need none
        self.assertEqual(slotc.require_scratch(self.args(scratch_slot="A"), True), 0)
        self.assertEqual(slotc.require_scratch(self.args(scratch_slot="d"), True), 3)
        with self.assertRaises(ValueError):
            slotc.require_scratch(self.args(scratch_slot="E"), True)

    def test_the_old_flag_means_slot_c(self):
        self.assertEqual(slotc.require_scratch(self.args(discard_c_edits=True), True), 2)
        with self.assertRaises(slotc.ScratchError):
            slotc.require_scratch(self.args(discard_c_edits=True, scratch_slot="A"), True)

    def run_cli(self, argv):
        import io
        import contextlib
        err, out = io.StringIO(), io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(out):
            try:
                rc = hwtest.main(argv)
            except SystemExit as e:
                rc = e.code
        return rc, out.getvalue(), err.getvalue()

    def test_run_py_refuses_before_opening_any_port(self):
        with tempfile.TemporaryDirectory() as d:
            opened = []
            real = U.open_rig
            U.open_rig = lambda *a, **k: opened.append(1) or (_ for _ in ()).throw(SystemExit("no ports"))
            try:
                for cmd in ("arp", "sync", "seed-c --from A", "overnight --rounds 1"):
                    rc, out, err = self.run_cli(cmd.split() + ["--log-dir", d])
                    self.assertNotEqual(rc, 0, cmd)
                self.assertEqual(opened, [], "no port may be opened when the scratch slot is missing")
                rc, out, err = self.run_cli(["arp", "--log-dir", d, "--scratch-slot", "A"])   # with it, the rig is opened
                self.assertEqual(len(opened), 1)
            finally:
                U.open_rig = real

    def test_only_slot_c_is_ever_the_restore_target(self):
        import inspect
        src = inspect.getsource(slotc) + inspect.getsource(hwtest) + inspect.getsource(__import__("hwtests")) \
            + inspect.getsource(__import__("hwtests_session"))
        self.assertNotIn("edproto.SAVE", src)
        self.assertNotIn("req_save", src)


class AudioAnalysis(unittest.TestCase):
    SR = 48000

    def clicks(self, times_ms, total_ms=3000, amp=12000, decay_ms=30, noise=0):
        from array import array
        n = int(self.SR * total_ms / 1000)
        x = [0] * n
        for t in times_ms:
            s = int(self.SR * t / 1000)
            for k in range(int(self.SR * decay_ms / 1000)):
                if s + k < n:
                    x[s + k] += int(amp * (1 - k / (self.SR * decay_ms / 1000)) * (1 if k % 2 else -1))
        out = array("h")
        for v in x:
            out.append(v)
            out.append(v)                                           # stereo
        return out

    def test_onsets_found_within_two_ms(self):
        want = [200, 700, 1200, 1700, 2200]
        env = audio.envelope(self.clicks(want), self.SR)
        got = audio.onsets(env)
        self.assertEqual(len(got), len(want))
        for g, w in zip(got, want):
            self.assertLess(abs(g - w), 2.5)

    def test_silence_has_no_onsets(self):
        from array import array
        self.assertEqual(audio.onsets(audio.envelope(array("h", [3, -2] * 48000), self.SR)), [])
        self.assertEqual(audio.onsets([]), [])

    def test_offsets_drift_and_jitter(self):
        a = [200 + 500 * k for k in range(40)]
        b = [t + 7.0 + 0.00005 * t for t in a]                      # +7 ms and 50 ppm
        st = audio.offset_stats(audio.pair_onsets(a, b))
        self.assertAlmostEqual(st["median_ms"], 7.5, delta=1.5)
        self.assertLess(st["jitter_p95_ms"], 1.5)
        self.assertAlmostEqual(st["drift_ppm"], 50, delta=5)
        self.assertEqual(st["n"], 40)

    def test_jitter_is_seen(self):
        a = [200 + 500 * k for k in range(40)]
        b = [t + 5 + (12 if k % 5 == 0 else 0) for k, t in enumerate(a)]
        self.assertGreater(audio.offset_stats(audio.pair_onsets(a, b))["jitter_p95_ms"], 8)

    def test_a_whole_step_apart_is_not_paired(self):
        a = [200 + 500 * k for k in range(10)]
        self.assertEqual(audio.pair_onsets(a, [t + 250 for t in a], window_ms=50), [])
        self.assertIn("error", audio.offset_stats([]))

    def test_regularity(self):
        r = audio.regularity([100 + 125 * k for k in range(20)])
        self.assertEqual((r["n"], r["median_interval_ms"], r["cv"]), (20, 125.0, 0.0))
        self.assertGreater(audio.regularity([0, 100, 300, 350, 900, 1000])["cv"], 0.2)

    # ---- identify_devices on recorded-like and fake buffers (bug 3: both devices at 0.2295, "nothing stands out")
    def stereo(self, ms, f=0.0, amp=0, dc=0, noise=0):
        """interleaved int16 buffer, ms long: a tone of f Hz and amplitude amp, a DC offset, and a deterministic noise"""
        import math
        from array import array
        out = array("h")
        for k in range(int(self.SR * ms / 1000)):
            v = dc + (amp * math.sin(2 * math.pi * f * k / self.SR) if amp else 0) + (noise if k % 3 == 0 else -noise // 2)
            out.append(int(v))
            out.append(int(v))
        return out

    def cap_with(self, quiet, driven):
        """a capture whose three mark() calls delimit a silent baseline (quiet: {index: buffer}) and the driven window"""
        from array import array

        class Cap:
            indices = sorted(quiet)
            ch = {i: 2 for i in quiet}
            sr = self.SR

            def __init__(s):
                s.b = {i: array("h") for i in quiet}
                s.calls = 0

            def mark(s):
                s.calls += 1
                if s.calls == 2:
                    for i in quiet:
                        s.b[i].extend(quiet[i])
                return {i: len(b) for i, b in s.b.items()}

            def segment(s, i, a, b):
                return s.b[i][a:b]

            def drive(s):
                for i in driven:
                    s.b[i].extend(driven[i])
        return Cap()

    def test_level_removes_dc(self):
        self.assertEqual(audio.level(self.stereo(200, dc=5000), 2, self.SR)["peak_rms"], 0.0)
        self.assertEqual(audio.level(self.stereo(200, dc=5000), 2, self.SR)["dc"], 5000.0)
        self.assertAlmostEqual(audio.level(self.stereo(200, f=440, amp=8000), 2, self.SR)["peak_rms"], 8000 / 2 ** 0.5, delta=80)

    def test_identify_devices_by_rise_over_the_silent_baseline(self):
        noise = {4: self.stereo(800, dc=40, noise=6), 9: self.stereo(800, dc=-35, noise=6)}   # same floor, other DC
        cap = self.cap_with(noise, {})
        cap.drive = lambda: (cap.b[9].extend(self.stereo(500, f=330, amp=6000, dc=-35, noise=6)),
                             cap.b[4].extend(self.stereo(500, dc=40, noise=6)))
        m = audio.identify_devices(cap, cap.drive, quiet_s=0, drive_s=0.2)
        self.assertEqual((m["A"], m["B"]), (9, 4))
        self.assertGreater(m["energy"][9], 3000)
        self.assertLess(m["energy"][4], 5)
        self.assertGreater(m["detail"][9]["gain"], 50)

    def test_identify_devices_a_short_note_in_a_long_window(self):
        cap = self.cap_with({4: self.stereo(800, noise=4), 9: self.stereo(800, noise=4)}, {})
        cap.drive = lambda: (cap.b[4].extend(self.stereo(3000, noise=4)),
                             cap.b[9].extend(self.stereo(1000, noise=4) + self.stereo(120, f=500, amp=9000, noise=4)
                                             + self.stereo(1900, noise=4)))
        self.assertEqual(audio.identify_devices(cap, cap.drive, quiet_s=0, drive_s=0.2)["A"], 9)

    def test_identify_devices_fails_on_the_recorded_silent_pair(self):
        # sync-113714.jsonl: energies {1: 0.22954565142065142, 7: 0.22951007326007325}: a tiny identical offset, no sound
        from array import array
        silent = lambda: array("h", ([0, 1] * 2 + [0, 0] * 3) * 2400)                     # noqa: E731 (mean |x| about 0.23)
        cap = self.cap_with({1: silent(), 7: silent()}, {})
        cap.drive = lambda: (cap.b[1].extend(silent()), cap.b[7].extend(silent()))
        self.assertAlmostEqual(audio.energy(silent()), 0.2, delta=0.1)
        with self.assertRaises(ValueError) as e:
            audio.identify_devices(cap, cap.drive, quiet_s=0, drive_s=0.2)
        self.assertIn("neither device carries a signal", str(e.exception))

    def test_identify_devices_same_constant_offset_is_not_a_signal(self):
        cap = self.cap_with({1: self.stereo(800, dc=3000), 7: self.stereo(800, dc=3000)}, {})
        cap.drive = lambda: (cap.b[1].extend(self.stereo(800, dc=3000)), cap.b[7].extend(self.stereo(800, dc=3000)))
        with self.assertRaises(ValueError):
            audio.identify_devices(cap, cap.drive, quiet_s=0, drive_s=0.2)

    def test_identify_devices_a_mixed_stream_is_named(self):
        cap = self.cap_with({4: self.stereo(800, noise=4), 9: self.stereo(800, noise=4)}, {})
        cap.drive = lambda: (cap.b[9].extend(self.stereo(500, f=330, amp=6000)), cap.b[4].extend(self.stereo(500, f=330, amp=5500)))
        with self.assertRaises(ValueError) as e:
            audio.identify_devices(cap, cap.drive, quiet_s=0, drive_s=0.2)
        self.assertIn("--audio-api WASAPI", str(e.exception))


class SyncOnsetsAtTheRecordedLevel(unittest.TestCase):
    """sync-122805.jsonl (hwtest-pairfix2, 2026-12-09): unit A sounded with its loudest 50 ms at 64 RMS (-54 dBFS) over a silent
    floor of 0.48 RMS, and the 60 s capture found 0 onsets on both units: audio.onsets() had a hard floor of 300 on the peak
    (-40.8 dBFS). These are synthetic captures at that level: quiet decaying 70 Hz kicks over dither."""
    SR = 48000

    def kicks(self, ms, times, amp=140, f=70, tau_ms=60, seed=1):
        import math
        import random
        from array import array
        r = random.Random(seed)
        n = int(self.SR * ms / 1000)
        x = [0.0] * n
        for t in times:
            s0 = int(self.SR * t / 1000)
            for k in range(min(int(self.SR * 0.4), n - s0)):
                x[s0 + k] += amp * math.exp(-k / (self.SR * tau_ms / 1000)) * math.sin(2 * math.pi * f * k / self.SR)
        out = array("h")
        for v in x:
            q = int(round(v + r.gauss(0, 0.48)))
            out.append(q)
            out.append(q)
        return out

    def test_the_synthetic_pattern_is_at_the_recorded_level(self):
        buf = self.kicks(3000, [200 + 500 * k for k in range(5)])
        lv = audio.level(buf, 2, self.SR)
        self.assertTrue(50 <= lv["peak_rms"] <= 90, lv)                 # the log's 64.4
        self.assertLess(max(audio.envelope(buf, self.SR)), 300)         # below the old floor

    def test_old_floor_found_nothing_the_new_one_finds_every_kick(self):
        want = [200 + 500 * k for k in range(5)]
        env = audio.envelope(self.kicks(3000, want), self.SR)
        self.assertEqual(audio.onsets(env, min_peak=300), [])           # what the hardware run reported
        got = audio.onsets(env)
        self.assertEqual(len(got), len(want))
        for g, w in zip(got, want):
            self.assertLess(abs(g - w), 2.5)

    def test_a_slow_low_note_is_one_onset_not_two(self):
        env = audio.envelope(self.kicks(2000, [300], amp=200, f=55, tau_ms=90), self.SR)
        self.assertEqual(len(audio.onsets(env)), 1)

    def test_dither_alone_and_a_hum_are_not_onsets(self):
        self.assertEqual(audio.onsets(audio.envelope(self.kicks(2000, []), self.SR)), [])
        self.assertEqual(audio.envelope_stats(audio.envelope(self.kicks(2000, []), self.SR))["peak"] < audio.MIN_PEAK, True)

    def test_two_capture_devices_on_the_shared_timeline(self):
        """the time base: B's first callback runs 30 ms after A's, B renders 12 ms late; the 60 s window is cut on the
        shared timeline, as t_sync does. Onsets pair with a median offset of 12 ms."""
        from array import array
        e = [400 * k for k in range(1, 38)]                              # A's kicks, shared timeline ms
        cap = audio.Capture.__new__(audio.Capture)
        cap.sr, cap.indices, cap.ch = self.SR, [7, 1], {7: 2, 1: 2}
        cap.t_first = {7: 100.0, 1: 100.030}
        cap.buf = {7: self.kicks(16000, e, seed=2), 1: self.kicks(16000, [t + 12 - 30 for t in e], seed=3)}
        t_from, t_to = 2000.0, 15000.0
        a, b = cap.onsets_abs(7, t_from, t_to), cap.onsets_abs(1, t_from, t_to)
        self.assertGreaterEqual(min(len(a), len(b)), 8)                  # t_sync's "found on both outputs"
        st = audio.offset_stats(audio.pair_onsets(a, b, window_ms=100.0))
        self.assertAlmostEqual(st["median_ms"], 12, delta=2.5)
        self.assertLess(st["jitter_p95_ms"], 3)
        self.assertLess(abs(st["drift_ppm"]), 100)
        self.assertGreater(cap.window_stats(7, t_from, t_to)["peak"], audio.MIN_PEAK)

    def test_window_stats_say_why_a_silent_capture_found_nothing(self):
        cap = audio.Capture.__new__(audio.Capture)
        cap.sr, cap.indices, cap.ch, cap.t_first = self.SR, [7], {7: 2}, {7: 1.0}
        cap.buf = {7: self.kicks(3000, [])}
        self.assertEqual(cap.onsets_abs(7, 500, 2500), [])
        self.assertLess(cap.window_stats(7, 500, 2500)["peak"], 10)


class SessionEditorRules(unittest.TestCase):
    """bug 1 and 2: what a guest may be asked in a session, and the arp page"""

    def dump_reply(self, seq, track=5, model=23):
        body = bytes([track, model]) + u14(18) + bytes([0, 2]) + u14(8192 + 3) + u14(8192) + bytes([1]) + u14(8192 + 7)
        return bytes([0xF0, 0x7D, 0x48, 0x54, edproto.DUMP, seq, 0]) + body + b"\xF7"

    def test_selected_track_is_a_dump_not_a_select(self):
        midi, x, y = two_unit_midi()
        x.ed_override[edproto.SELECT] = lambda seq: ed_error(edproto.SELECT, seq, 6, 0, "LEAVE SESSION")
        x.ed_override[edproto.DUMP] = lambda seq: self.dump_reply(seq, track=5)
        u = U.Unit(midi, DISC(midi)[0], role="A")
        self.assertEqual(u.selected_track(), 5)
        sent = [m[4] for m in midi.sent_to(2) if m[1:4] == bytes([0x7D, 0x48, 0x54])]
        self.assertIn(edproto.DUMP, sent)
        self.assertNotIn(edproto.SELECT, sent)
        with self.assertRaises(U.EdError) as c:                    # while the real SELECT is what a guest refuses
            u.select_track(2)
        self.assertEqual((c.exception.rc, c.exception.msg), (6, "LEAVE SESSION"))

    def test_the_firmware_refuses_what_the_tests_avoid_in_a_session(self):
        src = (HERE.parent.parent / "firmware" / "src" / "editor.c")
        if not src.exists():
            self.skipTest("firmware source not here")
        text = src.read_text()
        w = text[text.index("static int ed_is_write"):][:400]
        self.assertIn("cmd == ED_SELECT", w)                       # a write: refused on a guest in a session
        self.assertNotIn("ED_DUMP", w)                             # a read
        self.assertNotIn("ED_STEPS_GET", w)
        self.assertNotIn("ED_LOCKS_GET", w)
        self.assertIn("ws.mode == WS_EDIT && ed_is_write(cmd)", text)

    def test_no_editor_write_after_the_link_in_a_session_test(self):
        import inspect
        import hwtests_session as S
        fc = inspect.getsource(S._fullctl_session)
        for w in ("edproto.SELECT", "select_track", "STEPS_SET", "edproto.SET", "LOCK_EDIT", "PRESET_LOAD", "edproto.CUE"):
            self.assertNotIn(w, fc)
        arp = inspect.getsource(S.t_arp)
        in_session = arp[arp.index('link(ctx, host, guest, "arp")'):arp.index("    finally:")]
        for w in ("edproto.SELECT", "select_track", "pick_arp_track"):
            self.assertNotIn(w, in_session)
        sync = inspect.getsource(S.t_sync)
        self.assertNotIn("edproto.SELECT", sync[sync.index('link(ctx, host, guest, "sync")'):])

    def test_arp_page_ids_are_the_pages_table(self):
        import re
        import hwtests_session as S
        src = HERE.parent.parent / "firmware" / "src" / "pages.c"
        if not src.exists():
            self.skipTest("firmware source not here")
        t = src.read_text()
        body = t[t.index("static const page_t PAGES[]"):t.index("#define NPAGES")]
        names = re.findall(r'^\s*\{"(\w+)", FAM_', body, re.M)
        self.assertEqual([i for i, n in enumerate(names) if n == "ARP"], list(S.ARP_PAGES))
        self.assertEqual([i for i, n in enumerate(names) if n == "GRIDS"], list(S.GRIDS_PAGES))

    # a fake panel as measured 2026-12-09: ARP from another page lands on GRIDS 1/2 (31); more ARP taps go round the ARP pages
    # (38, 39) with KEYS on, or the GRIDS pages (31, 32) with KEYS off
    class Panel:
        def __init__(self, keys=False, scl_dead=0):
            self.keys, self.page, self.scl_dead, self.taps = keys, 0, scl_dead, []

        def home(self):
            self.page = 0

        def tap(self, key, **kw):
            self.taps.append(key)
            if key == "ENV":
                self.keys = False
            elif key == "SCL":
                if self.scl_dead:
                    self.scl_dead -= 1                              # (a press that did not take, as on unit A)
                else:
                    self.keys = not self.keys
            elif key == "ARP":
                if self.page in (38, 39):
                    self.page = 39 if self.page == 38 else 38
                elif self.page == 31 and not self.keys:
                    self.page = 32
                elif self.page == 32 and not self.keys:
                    self.page = 31
                elif self.page == 31 and self.keys:
                    self.page = 38
                else:
                    self.page = 31

        def screen(self):
            return fm1_remote.Screen(screen_text(None).replace("page=0", f"page={self.page}"))

    def test_open_arp_page_with_keys_on(self):
        import hwtests_session as S
        p = self.Panel()
        self.assertEqual(S.open_arp_page(p), (True, 38))

    def test_open_arp_page_recovers_from_grids(self):
        import hwtests_session as S
        p = self.Panel(scl_dead=1)                                  # KEYS stays off: ARP opens GRIDS (31), the old failure
        ok, page = S.open_arp_page(p)
        self.assertEqual((ok, page), (True, 38))
        self.assertIn("SCL", p.taps[p.taps.index("ENV") + 2:])         # KEYS toggled once GRIDS 1/2 and 2/2 had both come round

    def test_open_arp_page_reports_failure_never_grids_as_arp(self):
        import hwtests_session as S
        p = self.Panel(scl_dead=99)
        ok, page = S.open_arp_page(p)
        self.assertFalse(ok)
        self.assertIn(page, S.GRIDS_PAGES)                          # never reported as the ARP page

    class Dumper:
        """models by track, a selection, and SELECT as the editor does it"""
        def __init__(self, models, sel):
            self.models, self.sel, self.log = models, sel, []

        def selected_track(self):
            return self.sel

        def dump(self, k):
            return {"model": self.models[k], "track": k}

        def ed(self, cmd, args=b"", **kw):
            self.log.append((cmd, args))
            self.sel = args[0]

    def test_pick_arp_track_prefers_a_pitched_model_and_keeps_the_original(self):
        import hwtests_session as S
        u = self.Dumper([24, 24, 32, 32, 32, 23, 24, 14], sel=4)      # the log's unit B: track 4 model 32; ACID on 5
        t, orig, models = S.pick_arp_track(u)
        self.assertEqual((t, orig, u.sel), (5, 4, 5))
        self.assertEqual(u.log, [(edproto.SELECT, bytes([5]))])
        u2 = self.Dumper([24] * 8, sel=0)                             # nothing pitched: stay, select nothing
        self.assertEqual(S.pick_arp_track(u2)[:2], (0, 0))
        self.assertEqual(u2.log, [])

    def test_restore_selection_puts_it_back(self):
        import hwtests_session as S

        class Ctx:
            def info(self, **kw):
                self.i = kw
        u = self.Dumper([24] * 8, sel=5)
        S.restore_selection(Ctx(), [(u, 4)])
        self.assertEqual(u.sel, 4)
        u3 = self.Dumper([24] * 8, sel=4)
        S.restore_selection(Ctx(), [(u3, 4)])
        self.assertEqual(u3.log, [])


class HarnessPieces(unittest.TestCase):
    def test_log_and_checks(self):
        with tempfile.TemporaryDirectory() as d:
            log = harness.Log(Path(d) / "t.jsonl", "demo", echo=False)
            ctx = harness.Ctx("demo", None, None, log)
            ctx.check("good", True, limit="<= 5", value=3)
            ctx.check("bad", False, limit="<= 5", value=9)
            res = harness.summarize(ctx, "fail")
            log.write("result", **res)
            log.close()
            recs = [json.loads(l) for l in (Path(d) / "t.jsonl").read_text().splitlines()]
            self.assertEqual([r["kind"] for r in recs], ["check", "check", "result"])
            self.assertEqual(recs[1]["measured"], {"value": 9})
            self.assertFalse(recs[1]["pass"])
            self.assertEqual((res["failed"], res["checks"], res["pass"]), (["bad"], 2, False))
            self.assertTrue(all(r["test"] == "demo" and "t" in r for r in recs))

    def test_guarded_turns_an_exception_into_a_failed_check(self):
        with tempfile.TemporaryDirectory() as d:
            ctx = harness.Ctx("demo", None, None, harness.Log(Path(d) / "t.jsonl", "demo", echo=False))
            self.assertIsNone(ctx.guarded("step", lambda: 1 / 0))
            self.assertEqual(ctx.failed, ["step"])
            with self.assertRaises(KeyboardInterrupt):
                ctx.guarded("step2", lambda: (_ for _ in ()).throw(KeyboardInterrupt()))
            ctx.log.close()

    def cleanup_rig(self, started):
        """a running unit A; cleanup with or without the run having started its playback"""
        class Rig:
            def __init__(s, units):
                s.u = units
                s.own = handsoff.Ownership()

            def all(s):
                return s.u

        class U1:
            role = "A"
            name = "A"

            def __init__(s, own):
                s.seq, s.up, s.own = 1, 0, own

            def stop_if_playing(s, force=False):
                if s.own.may_stop(s.role) or force:
                    s.seq = 0
                return fm1_remote.Screen(screen_text(None, seq=s.seq))

            def allup(s):
                s.up += 1

            def screen(s):
                return fm1_remote.Screen(screen_text(None, seq=s.seq))
        d = tempfile.mkdtemp()
        rig = Rig([])
        u = U1(rig.own)
        rig.u = [u]
        if started:
            rig.own.started_play("A")
        ctx = harness.Ctx("demo", None, rig, harness.Log(Path(d) / "t.jsonl", "demo", echo=False))
        rec = harness.cleanup(ctx)
        ctx.log.close()
        return u, rec

    def test_cleanup_stops_playback_it_started_and_reports(self):
        u, rec = self.cleanup_rig(True)
        self.assertEqual((u.seq, u.up, rec["units"]["A"]["final_seq"]), (0, 1, 0))

    def test_cleanup_never_stops_playback_it_did_not_start(self):
        u, rec = self.cleanup_rig(False)
        self.assertEqual(u.seq, 1)                                  # still playing: the owner's
        self.assertTrue(rec["units"]["A"]["left_running_not_ours"])

    def test_sample_reads_recorded_diagnostics(self):
        import hwtests

        class U2:
            role = "A"

            def screen(s):
                return fm1_remote.Screen(screen_text(None, linked=1, fml=1, seq=1))

            def diag(s):
                return linkdiag.decode(linkdiag.answer(bytes.fromhex(FIX["zero"])))
        smp = hwtests.sample(U2())
        self.assertEqual((smp["linked"], smp["seq"], smp["tx_err"]), (1, 1, 0))
        self.assertIsNotNone(smp["boots"])


class EndToEnd(unittest.TestCase):
    """run_test() on a fake rig: discovery, roles, silence guard, the test body, cleanup, the log. Menu navigation is
    patched out (the fake has no menus); everything else is the real code path."""

    def run_transport(self, devs, mutate=None):
        from unittest import mock
        midi = FakeMidi(["WZ FM-1 0", "WZ FM-1 1"], ["Microsoft GS Wavetable Synth 0", "WZ FM-1 1", "WZ FM-1 2"], devs)
        d = tempfile.mkdtemp()
        patches = [mock.patch.object(linkdiag, "backend", lambda name: midi),
                   mock.patch.object(U.Unit, "nav", lambda self, rows: self.settle()),
                   mock.patch.object(U.Unit, "home", lambda self: self.screen()),
                   mock.patch.object(fm1_remote, "leave_session", lambda u: None)]
        for p in patches:
            p.start()
        try:
            if mutate:
                mutate(midi)
            with redirect_stdout(io.StringIO()):
                code = hwtest.main(["transport", "--log-dir", d, "--a-mac", A_MAC, "--b-mac", B_MAC])
        finally:
            for p in patches:
                p.stop()
        recs = [json.loads(l) for f in Path(d).glob("transport-*.jsonl") for l in f.read_text().splitlines()]
        return code, recs, midi

    def test_one_unit_transport_passes_and_leaves_it_stopped(self):
        x = FakeDev("X", 0, 2)
        code, recs, midi = self.run_transport([x])
        self.assertEqual(code, 0, [r for r in recs if r["kind"] in ("check", "result") and not r.get("pass", True)])
        kinds = [r["kind"] for r in recs]
        self.assertLess(kinds.index("silence"), kinds.index("check"))   # the guard ran before anything was played
        taps = [i for i, (j, m) in enumerate(midi.log) if (fm1_remote.reply_body(m, fm1_remote.CMD) or bytes([255]))[0] == 3]
        self.assertTrue(taps)                                           # PLAY was pressed...
        self.assertEqual(x.seq, 0)                                      # ...and the unit is stopped
        checks = [r for r in recs if r["kind"] == "check"]
        self.assertEqual(len(checks), 3)
        self.assertTrue(all(c["pass"] and "start_s" in c["measured"] for c in checks))
        self.assertEqual(recs[-1]["outcome"], "pass")
        cleanup = next(r for r in recs if r["kind"] == "cleanup")
        self.assertEqual(cleanup["units"]["A"]["final_seq"], 0)

    def test_wrong_route_aborts_before_any_play(self):
        x = FakeDev("X", 0, 2)
        x.screen = AUDIO_OUT_BAD.replace("menu=1", "menu=0")
        code, recs, midi = self.run_transport([x])
        self.assertEqual(code, 2)
        self.assertEqual(recs[-1]["outcome"], "aborted")
        self.assertIn("SILENCE GUARD", recs[-1]["detail"])
        self.assertEqual(x.seq, 0)
        self.assertFalse([1 for j, m in midi.log if (fm1_remote.reply_body(m, fm1_remote.CMD) or bytes([255]))[0] == 3])

    def test_interrupt_still_stops_the_unit(self):
        x = FakeDev("X", 0, 2)
        real_sleep = time.sleep
        n = {"k": 0}

        def sleepy(s):
            n["k"] += 1
            if x.seq and n["k"] > 3:
                raise KeyboardInterrupt("Ctrl+C")                       # while the unit is playing
            real_sleep(min(s, 0.01))
        from unittest import mock
        with mock.patch("hwtests.time.sleep", sleepy):
            code, recs, midi = self.run_transport([x])
        self.assertEqual(code, 130)
        self.assertEqual(x.seq, 0)
        self.assertEqual(recs[-1]["outcome"], "interrupted")

    def test_two_units_roles_and_one_firmware(self):
        x, y = FakeDev("X", 0, 2, mac=A_MAC, diag="A_linked"), FakeDev("Y", 1, 1, mac=B_MAC, diag="B_linked")
        y.pcount = 82
        code, recs, midi = self.run_transport([x, y])
        self.assertEqual(code, 2)                                       # different firmware: nothing played
        self.assertIn("one firmware", recs[-1]["detail"])
        self.assertEqual((x.seq, y.seq), (0, 0))


# ---- the hands-off gate and ownership (handsoff.py): mocked unit states, nothing opened
def gate_screen(seq=0, linked=0, fml=0, guide=0, stream=0, media=0, menu=0, page=7, inp="--------------", notes=0, turning="-------",
                hp="SCAN", toast=""):
    return (f"RP1 t=1000 cmds=3 ack=ok\nmenu={menu} home=0 page={page} play={seq} seq={seq} lead=-1 busy=0 route=0(ROOT)\n"
            f"fresh=1 input={inp} notes={notes} turning={turning}\ntoast={toast}\nbtmsg=\n"
            f"guide={guide} fail=0 sas_state=0 sas=- name= mode=-1\nlinked={linked} fml={fml} hp={hp} media={media} stream={stream}\nK=NONE\n")


class GateUnit:
    """a unit as the gate sees it: a list of screens (the last repeats), INFO state, a diagnostics record. Records every
    call: the gate may only read."""
    def __init__(self, name="A", screens=None, playing=0, phones_active=0, fail=None, **kw):
        self.name, self.pp = name, None
        self.screens = screens or [gate_screen(**kw)]
        self.playing, self.phones_active, self.fail = playing, phones_active, fail
        self.calls = []
        self.n = 0

    def screen(self):
        self.calls.append("screen")
        if self.fail:
            raise TimeoutError(self.fail)
        t = self.screens[min(self.n, len(self.screens) - 1)]
        self.n += 1
        return fm1_remote.Screen(t)

    def info(self):
        self.calls.append("info")
        return {"state": {"playing": self.playing}}

    def diag(self):
        self.calls.append("diag")
        return {"now": 5000, "role": 0, "connected": 0, "pairing": 0, "phones": {"active": self.phones_active}}


def gate(units, **kw):
    return handsoff.check_units(units, polls=3, gap=0, sleep=lambda s: None, **kw)


class HandsOffGate(unittest.TestCase):
    def codes(self, **kw):
        u = GateUnit(**kw)
        try:
            gate([u])
        except handsoff.Busy as b:
            return [c for f in b.findings for c, _ in f["reasons"]], u
        return [], u

    def test_free_units_pass_and_only_read(self):
        a, b = GateUnit("A"), GateUnit("B")
        rec = gate([a, b])
        self.assertTrue(rec["ok"])
        self.assertEqual(set(a.calls + b.calls), {"screen", "info", "diag"})        # reads only: no tap, turn, send

    def test_a_playing_unit_refuses_the_run(self):
        self.assertEqual(self.codes(seq=1)[0], ["playing"])
        self.assertEqual(self.codes(playing=1)[0], ["playing"])                      # INFO alone is enough

    def test_one_busy_unit_refuses_both(self):
        a, b = GateUnit("A"), GateUnit("B", seq=1)
        with self.assertRaises(handsoff.Busy) as c:
            gate([a, b])
        self.assertEqual([f["unit"] for f in c.exception.findings], ["B"])
        self.assertIn("no key, knob, session, install or playback", str(c.exception))
        self.assertIn("B", str(c.exception))

    def test_a_session_this_run_did_not_create_refuses(self):
        self.assertEqual(self.codes(linked=1, fml=1)[0], ["session"])               # the owner's B-hosted session
        self.assertEqual(self.codes(guide=1)[0], ["session"])                        # a pairing in progress

    def test_a_headset_streaming_refuses(self):
        self.assertEqual(self.codes(stream=1)[0], ["headset"])
        self.assertEqual(self.codes(media=1)[0], ["headset"])
        self.assertEqual(self.codes(phones_active=1)[0], ["headset"])

    def test_panel_activity_refuses(self):
        self.assertEqual(self.codes(menu=3)[0], ["panel"])                           # the headphone menu is open
        self.assertEqual(self.codes(inp="B-------------")[0], ["panel"])
        self.assertEqual(self.codes(turning="--T----")[0], ["panel"])
        moved = [gate_screen(page=7), gate_screen(page=7), gate_screen(page=9)]      # the page changed while watched
        self.assertEqual(self.codes(screens=moved)[0], ["panel"])

    def test_a_toast_or_a_quiet_page_is_not_activity(self):
        self.assertEqual(self.codes(toast="FM-LINK: LEFT")[0], [])

    def test_an_unreadable_unit_is_refused(self):
        codes, u = self.codes(fail="no answer")
        self.assertEqual(codes, ["unreadable"])

    def test_units_free_allows_a_stale_session_and_panel_but_never_playing_or_a_headset(self):
        u = GateUnit(linked=1, fml=1, menu=1)
        rec = gate([u], units_free=True)
        self.assertEqual(rec["overridden"][0]["codes"], ["session", "panel"])
        for kw in ({"seq": 1}, {"playing": 1}, {"stream": 1}, {"phones_active": 1}):
            with self.assertRaises(handsoff.Busy, msg=str(kw)):
                gate([GateUnit(linked=1, **kw)], units_free=True)
        with self.assertRaises(handsoff.Busy):
            gate([GateUnit(fail="x")], units_free=True)

    def test_the_gate_is_logged_with_the_facts(self):
        class Rec:
            def __init__(s):
                s.r = []

            def write(s, **kw):
                s.r.append(kw)
        rec = Rec()
        with self.assertRaises(handsoff.Busy):
            gate([GateUnit("B", seq=1, linked=1)], rec=rec)
        w = rec.r[0]
        self.assertEqual((w["kind"], w["ok"]), ("gate", False))
        self.assertEqual(w["units"]["B"]["reasons"], ["playing", "session"])
        self.assertEqual(w["units"]["B"]["facts"]["linked"], 1)


class HandsOffRun(unittest.TestCase):
    """the whole command on a fake rig: a busy unit gets nothing but reads"""

    def run_cmd(self, argv, devs):
        from unittest import mock
        midi = FakeMidi(["WZ FM-1 0", "WZ FM-1 1"], ["Microsoft GS Wavetable Synth 0", "WZ FM-1 1", "WZ FM-1 2"], devs)
        d = tempfile.mkdtemp()
        with mock.patch.object(linkdiag, "backend", lambda name: midi), mock.patch.object(handsoff, "GAP_S", 0.0), \
                mock.patch.object(fm1_remote, "leave_session", lambda u: self.fail("a session was left")):
            with redirect_stdout(io.StringIO()):
                code = hwtest.main(argv + ["--log-dir", d, "--a-mac", A_MAC, "--b-mac", B_MAC, "--scratch-slot", "C"])
        recs = [json.loads(l) for f in Path(d).glob("*.jsonl") for l in f.read_text().splitlines()]
        return code, recs, midi

    def writes(self, midi):
        """remote-panel ops other than SCREEN (op 0), plus editor commands other than INFO"""
        out = []
        for _, m in midi.log:
            b = fm1_remote.reply_body(m, fm1_remote.CMD)
            if b is not None and b[0] != 0:
                out.append(("op", b[0]))
            elif m[1:4] == bytes([0x7D, 0x48, 0x54]) and m[4] != edproto.INFO:
                out.append(("ed", m[4]))
        return out

    def test_owner_playing_on_b_aborts_everything_and_sends_no_write(self):
        x, y = FakeDev("X", 0, 2, mac=A_MAC, diag="A_linked"), FakeDev("Y", 1, 1, mac=B_MAC, diag="B_linked")
        y.seq = 1
        y.state = state_block(playing=1)
        for cmd in ("transport", "fullctl", "preflight", "sync"):
            code, recs, midi = self.run_cmd([cmd], [x, y])
            self.assertEqual(code, 2, cmd)
            self.assertEqual(self.writes(midi), [], cmd)
            self.assertEqual(y.seq, 1)                                               # still playing
            res = [r for r in recs if r["kind"] == "result"][-1]
            self.assertEqual(res["outcome"], "aborted")
            self.assertIn("HANDS-OFF GATE", res["detail"])
            gate_rec = [r for r in recs if r["kind"] == "gate"][-1]
            self.assertFalse(gate_rec["ok"])
            self.assertNotIn("silence", [r["kind"] for r in recs])                   # the guard (which navigates) never ran

    def test_owner_session_on_both_aborts_and_units_free_does_not_override_playing(self):
        x, y = FakeDev("X", 0, 2, mac=A_MAC, diag="A_linked"), FakeDev("Y", 1, 1, mac=B_MAC, diag="B_linked")
        x.screen = screen_text(None, linked=1, fml=1, menu=0)
        y.screen = screen_text(None, linked=1, fml=1, menu=0, seq=1)
        code, recs, midi = self.run_cmd(["fullctl", "--units-free"], [x, y])
        self.assertEqual((code, self.writes(midi)), (2, []))                         # B plays: refused despite --units-free
        gate_rec = [r for r in recs if r["kind"] == "gate"][-1]
        self.assertIn(["playing", "session"], [v["reasons"] for v in gate_rec["units"].values()])
        self.assertIn(["session"], [v["reasons"] for v in gate_rec["units"].values()])

    def test_the_stop_command_is_explicit_and_stops_what_plays(self):
        from unittest import mock
        x = FakeDev("X", 0, 2)
        x.seq = 1
        midi = FakeMidi(["WZ FM-1 0"], ["Microsoft GS Wavetable Synth 0", "WZ FM-1 1", "WZ FM-1 2"], [x])
        with mock.patch.object(linkdiag, "backend", lambda name: midi), mock.patch.object(U.Unit, "home", lambda s: s.screen()):
            with redirect_stdout(io.StringIO()):
                self.assertEqual(hwtest.main(["stop", "--log-dir", tempfile.mkdtemp()]), 0)
        self.assertEqual(x.seq, 0)


class Ownership(unittest.TestCase):
    def unit(self, seq=0):
        midi, x, y = two_unit_midi()
        x.seq = seq
        u = U.Unit(midi, DISC(midi)[0], role="A")
        u.own = handsoff.Ownership()
        midi.log.clear()
        return u, midi, x

    def taps(self, midi):
        return [1 for _, m in midi.log if (fm1_remote.reply_body(m, fm1_remote.CMD) or b"\xff")[0] == 3]

    def test_pressing_play_on_a_stopped_unit_makes_it_ours_and_stoppable(self):
        u, midi, x = self.unit(0)
        u.tap("PLAY", expect_change=False)
        self.assertEqual((x.seq, u.own.may_stop("A")), (1, True))
        u.tap("PLAY", expect_change=False)
        self.assertEqual(x.seq, 0)

    def test_play_on_a_unit_that_plays_and_is_not_ours_sends_nothing(self):
        u, midi, x = self.unit(1)
        with self.assertRaises(handsoff.NotOwned):
            u.tap("PLAY", expect_change=False)
        self.assertEqual((x.seq, self.taps(midi)), (1, []))

    def test_stop_if_playing_leaves_the_owners_playback_unless_forced(self):
        u, midi, x = self.unit(1)
        self.assertEqual(u.stop_if_playing().seq, 1)
        self.assertEqual(self.taps(midi), [])
        self.assertEqual(u.stop_if_playing(force=True).seq, 0)

    def test_a_follower_of_our_host_is_ours_a_foreign_one_is_not(self):
        o = handsoff.Ownership()
        o.claim_session("A", "B")
        self.assertFalse(o.may_stop("B"))                                            # nobody here started anything
        o.started_play("A")
        self.assertTrue(o.may_stop("A") and o.may_stop("B"))
        lone = handsoff.Ownership()
        lone.started_play("A")
        self.assertFalse(lone.may_stop("B"))                                         # B is in no session of ours

    def test_the_silence_guard_does_not_stop_the_owners_playback(self):
        u = StubUnit()
        u.seq = 1
        u.stop_if_playing = lambda force=False: fm1_remote.Screen(screen_text(None, seq=1))
        with self.assertRaises(silence.Unsilent) as c:
            silence.ensure_silent(u)
        self.assertIn("not ours", str(c.exception))

    def test_cleanup_leaves_only_a_session_the_run_created(self):
        from unittest import mock
        left = []

        class Rig:
            def __init__(s):
                s.own = handsoff.Ownership()
                s.u = [GateUnit("A"), GateUnit("B")]
                for k, u in zip("AB", s.u):
                    u.role, u.stop_if_playing, u.allup, u.home = k, (lambda force=False, u=u: u.screen()), (lambda: None), (lambda: None)

            def all(s):
                return s.u
        for claimed, want in ((False, []), (True, ["A", "B"])):
            rig, left[:] = Rig(), []
            if claimed:
                rig.own.claim_session("A", "B")
            ctx = harness.Ctx("demo", None, rig, harness.Log(Path(tempfile.mkdtemp()) / "t.jsonl", "demo", echo=False))
            with mock.patch.object(fm1_remote, "leave_session", lambda u: left.append(u.role)):
                harness.cleanup(ctx)
            ctx.log.close()
            self.assertEqual(left, want)

    def stub_ctx(self, free):
        import types
        import hwtests_session as S

        class SUnit(GateUnit):
            def __init__(s, role):
                super().__init__(role, linked=1)
                s.role, s.left = role, False

            def home(s):
                raise RuntimeError("past step 0")
        host, guest = SUnit("A"), SUnit("B")
        ctx = types.SimpleNamespace(A=host, B=guest, args=types.SimpleNamespace(units_free=free), step=lambda *a, **k: None,
                                    info=lambda **k: None)
        return S, ctx

    def test_fullctl_step0_does_not_leave_a_foreign_session(self):
        from unittest import mock
        S, ctx = self.stub_ctx(False)
        with mock.patch.object(fm1_remote, "leave_session", lambda u: self.fail("left a foreign session")):
            with self.assertRaises(harness.Abort) as c:
                S.t_fullctl(ctx)
        self.assertIn("HANDS-OFF", str(c.exception))

    def test_fullctl_step0_leaves_a_stale_session_only_with_units_free(self):
        from unittest import mock
        S, ctx = self.stub_ctx(True)
        left = []
        with mock.patch.object(fm1_remote, "leave_session", lambda u: left.append(u.role)):
            with self.assertRaises(RuntimeError):
                S.t_fullctl(ctx)
        self.assertEqual(left, ["A", "B"])

    def test_link_refuses_a_session_that_is_not_ours(self):
        import types
        u = types.SimpleNamespace(role="A", name="A", screen=lambda: fm1_remote.Screen(gate_screen(linked=1)))
        ctx = harness.Ctx("demo", types.SimpleNamespace(units_free=False), None,
                          harness.Log(Path(tempfile.mkdtemp()) / "t.jsonl", "demo", echo=False))
        with self.assertRaises(harness.Abort):
            ctx.claim_session(u)
        self.assertFalse(ctx.sessions)
        ctx.args.units_free = True
        ctx.claim_session(u)
        self.assertTrue(ctx.sessions)
        ctx.log.close()


class CommandLine(unittest.TestCase):
    def test_dry_run_touches_no_midi(self):
        orig = linkdiag.backend
        linkdiag.backend = lambda name: (_ for _ in ()).throw(AssertionError("MIDI touched in a dry run"))
        try:
            for argv in (["overnight", "--dry-run"], ["soak", "--dry-run", "--minutes", "20"], ["fullctl", "--dry-run"],
                         ["discover", "--dry-run"], ["stop", "--dry-run"], ["seed-c", "--from", "A", "--dry-run"]):
                buf = io.StringIO()
                with redirect_stdout(buf):
                    self.assertEqual(hwtest.main(argv), 0)
                self.assertIn("DRY RUN", buf.getvalue())
            buf = io.StringIO()
            with redirect_stdout(buf):
                hwtest.main(["soak", "--dry-run", "--minutes", "20"])
            self.assertIn("about 22 min", buf.getvalue())
        finally:
            linkdiag.backend = orig

    def test_every_test_has_steps_a_duration_and_a_need(self):
        class A:
            runs, minutes, seconds, sync_seconds = 3, 15, 300, 60
        for s in hwtest.SPECS:
            self.assertTrue(s.steps and s.summary and s.proves, s.name)
            self.assertGreater(s.minutes(A), 0)
            self.assertIn(s.needs, ("1", "2"))
        self.assertEqual({s.name for s in hwtest.SPECS}, set(hwtest.BY_NAME))
        self.assertTrue(set(hwtest.OVERNIGHT) <= set(hwtest.BY_NAME))

    def test_a_run_with_no_units_is_skipped_not_passed_and_plays_nothing(self):
        midi = FakeMidi(["MIDI Through"], ["Microsoft GS Wavetable Synth 0"], [])
        orig = linkdiag.backend
        linkdiag.backend = lambda name: midi
        try:
            with tempfile.TemporaryDirectory() as d:
                buf = io.StringIO()
                with redirect_stdout(buf):
                    code = hwtest.main(["transport", "--log-dir", d])
                self.assertEqual(code, 2)
                self.assertEqual(midi.log, [])                      # no port that is not an FM-1 was written to
                res = [json.loads(l) for f in Path(d).glob("transport-*.jsonl") for l in f.read_text().splitlines()
                       if '"result"' in l]
                self.assertEqual(res[-1]["outcome"], "aborted")
        finally:
            linkdiag.backend = orig



class CrashCheck(unittest.TestCase):
    """harness.crash_check: after the run, a unit whose boot counter went up or that stopped answering is a FAIL whose
    line carries its reset record through tools/fm1_crash.py (a fake reader here: no MIDI)"""
    REC = {"rst_p33": 0x40, "rst_src": 1, "boots": 3, "prev_stage": 9, "prev_page": 37, "prev_home": 0,
           "prev_frames": 76189, "wdt_boot": 0, "bt_fault": 0, "cpu_count": 1, "cpu_vec": 1, "cpu_pc": 0x2400470,
           "cpu_rets": 0x20392A2, "cpu_emu": 0, "cpu_dbg": 0x1000, "cpu_sp": 0x1C7BFFC, "cpu_uptime_ms": 57309,
           "cpu_etm0": 0x240046F, "cpu_etm1": 0x2025504, "cpu_etm2": 0x20254F2, "cpu_etm3": 0x203927E}

    def setUp(self):
        import tempfile
        self.tmp = tempfile.TemporaryDirectory()
        self.old = os.environ.get("WZ_PKG_DIR")
        os.environ["WZ_PKG_DIR"] = self.tmp.name             # an empty packages folder: raw addresses
        self.checks, self.logged = [], []
        mk = lambda role, port, fid, boots: types.SimpleNamespace(                       # noqa: E731
            role=role, name=f"{role}:{port}", pp=types.SimpleNamespace(out_name=port),
            ident={"flash_id": fid, "boots": boots})
        self.units = [mk("A", "3 - WZ FM-1 1", "856014", 7), mk("B", "4 - WZ FM-1 2", "B36014", 2)]
        self.ctx = types.SimpleNamespace(
            units=self.units, check=lambda name, ok, **kw: self.checks.append((name, ok, kw)),
            log=types.SimpleNamespace(write=lambda kind, **kw: self.logged.append((kind, kw))))

    def tearDown(self):
        if self.old is None:
            os.environ.pop("WZ_PKG_DIR", None)
        else:
            os.environ["WZ_PKG_DIR"] = self.old
        self.tmp.cleanup()

    def reader(self, recs):
        import fm1_crash
        return lambda fid: [(fm1_crash.Unit("FM-1_914", fid, "1.4.0-pre-WZ1.0-RC1"), recs.get(fid))] if fid in recs else []

    def test_a_restart_is_a_fail_with_the_record(self):
        harness.crash_check(self.ctx, {"units": {}}, "", self.reader({"856014": dict(self.REC, boots=7, cpu_count=0),
                                                                    "B36014": self.REC}), wait=0)
        self.assertEqual([(n, ok) for n, ok, _ in self.checks], [("B: no restart during the run", False)])
        line = self.checks[0][2]["crash"]
        self.assertIn("reset: soft", line)
        self.assertIn("stage 9 page 37", line)
        self.assertIn("rets 0x020392a2", line)
        self.assertEqual([k for k, _ in self.logged], ["crash"])
        self.assertTrue(any("PC limit" in t for t in self.logged[0][1]["text"]))

    def test_no_restart_no_check(self):
        harness.crash_check(self.ctx, {"units": {}}, "", self.reader({"856014": dict(self.REC, boots=7),
                                                                    "B36014": dict(self.REC, boots=2)}), wait=0)
        self.assertEqual(self.checks, [])

    def test_a_silent_unit_that_never_comes_back(self):
        harness.crash_check(self.ctx, {"units": {"B": {"final_error": "SystemError: MidiOutWinMM"}}}, "",
                            self.reader({"856014": dict(self.REC, boots=7)}), wait=0)
        self.assertEqual([(n, ok) for n, ok, _ in self.checks], [("B: answers after the run", False)])

    def test_a_silent_unit_named_in_the_error_is_read_even_without_a_restart(self):
        harness.crash_check(self.ctx, {"units": {}}, "TimeoutError: B:4 - WZ FM-1 2: no editor answer",
                            self.reader({"856014": dict(self.REC, boots=7), "B36014": dict(self.REC, boots=2)}), wait=0)
        self.assertEqual([(n, ok) for n, ok, _ in self.checks], [("B: kept answering", False)])

    def test_a_reader_that_raises_is_logged_not_raised(self):
        def boom(fid):
            raise OSError("port busy")
        harness.crash_check(self.ctx, {"units": {}}, "", boom, wait=0)
        self.assertEqual(self.checks, [])
        self.assertEqual({k for k, _ in self.logged}, {"crash_error"})


if __name__ == "__main__":
    unittest.main(verbosity=1)

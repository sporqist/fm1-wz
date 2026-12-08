#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The dataflow ROM guard (tools/rom_guard.py): real dereferences fail, arithmetic passes.

Synthetic listings in JieLi's objdump form, the open builds' own functions (tests/rom_guard/*.dis.gz, from
llvm-objdump through tools/llvm_listing.py) and mutations of them. With the pinned open toolchain present
(tools/llvm_tc.py) C that reads, writes or calls the ROM is compiled, linked and must fail too."""
import gzip
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import llvm_listing  # noqa: E402
import rom_guard  # noqa: E402

ROM = 4291035136            # 0xFFC40000, an address in the chip ROM
ROM_NEG = -3932160          # the same, as JieLi's objdump prints it


def listing(*functions):
    """`name:` blocks of `text` lines (or (bytes, text)) at increasing addresses"""
    out, addr = [], 0x2000200
    for name, lines in functions:
        out.append(f"{name}:")
        for line in lines:
            enc, text = line if isinstance(line, tuple) else (None, line)
            if enc is None:
                enc = "c0 ff 00 00 00 00" if re.search(r"= -?\d{5,}", text) else "00 00"
            out.append(f"  {addr:x}:    {enc} \t{text}")
            addr += len(enc.split())
        addr = (addr + 0xF) & ~0xF
    return "\n".join(out) + "\n"


def at(name, offset):
    return f"<{name}+0x{offset:X} : {0x2000200 + offset:x} >"


def errors(text):
    return rom_guard.audit(text)[0]


def real(name):
    return gzip.decompress((ROOT / "tests/rom_guard" / name).read_bytes()).decode()


class Dereferences(unittest.TestCase):
    """every one of these reads, writes or jumps through a ROM address and must fail"""

    def fails(self, text, what):
        found = errors(text)
        self.assertTrue(any(what in e for e in found), f"expected {what!r} in {found}")

    def test_direct_load(self):
        self.fails(listing(("f", [f"r0 = {ROM}", "r1 = [r0+0]", "rts"])), "memory address")

    def test_vendor_form(self):
        self.fails(listing(("f", [f"r0 = {ROM_NEG} <_data_load+0x1 : ffc40000 >", "r1 = [r0+4]", "rts"])),
                   "memory address")

    def test_register_copy(self):
        self.fails(listing(("f", [f"r0 = {ROM}", "r2 = r0", "r0 = 0", "r1 = h[r2+4] (u)", "rts"])),
                   "r2 may hold a ROM address (memory address)")

    def test_add_offset_then_load(self):
        self.fails(listing(("f", [f"r0 = {ROM}", "r0 += 16", "r1 = b[r0+0] (u)", "rts"])), "memory address")
        self.fails(listing(("f", [f"r3 = {ROM}", "r3 = r3 + r4", "r1 = [r3+0]", "rts"])), "memory address")
        self.fails(listing(("f", [f"r3 = {ROM}", "r2 = r3 + 8", "[r2+0] = r1", "rts"])), "memory address")
        self.fails(listing(("f", [f"r3 = {ROM}", "r1 = [r3+r0<<2]", "rts"])), "memory address")

    def test_across_a_basic_block(self):
        code = [f"r4 = {ROM}", f"if (r1 == 0) goto 4 {at('f', 0xc)}", "r2 = 1", "r3 = 2",
                "r0 = [r4+0]", "rts"]
        self.fails(listing(("f", code)), "memory address")
        # through an `if (...) {` block whose then-part does not overwrite it on every path
        block = [f"r4 = {ROM}", ("3b e8 00 00", "if (r1 == 0) {"), "r4 = 0", "r0 = [r4+0]", "rts"]
        self.fails(listing(("f", block)), "memory address")

    def test_loop_pointer(self):
        code = [f"r0 = {ROM}", "r2 = 8", "r1 = [r0++=4]", f"if (--r2 != 0) goto -6 {at('f', 0xa)}", "rts"]
        self.fails(listing(("f", code)), "memory address")

    def test_store_through(self):
        self.fails(listing(("f", [f"r5 = {ROM}", "[r5+8] = r1", "rts"])), "memory address")
        self.fails(listing(("f", [f"r5 = {ROM}", "[r5+0] |= 1", "rts"])), "memory address")

    def test_call_and_goto_through(self):
        self.fails(listing(("f", [f"r1 = {ROM}", "call r1", "rts"])), "call target")
        self.fails(listing(("f", [f"r1 = {ROM}", "goto r1"])), "goto target")
        self.fails(listing(("f", [f"call -4 <rom : {ROM:x} >", "rts"])), "call to ROM address")

    def test_escapes(self):
        self.fails(listing(("f", [f"r1 = {ROM}", "[sp+4] = r1", "rts"])), "stored to memory")
        self.fails(listing(("f", [f"r5 = {ROM}", "[--sp] = {rets, r15-r4}", "rts"])), "stored to memory")
        self.fails(listing(("f", [f"r0 = {ROM}", "rts"])), "returned value")
        self.fails(listing(("f", [f"r4 = {ROM}", "sp = r4", "rts"])), "written to sp")
        self.fails(listing(("f", [f"r4 = {ROM}", "r4 = r4 | r5", "[r6+0] = r4", "rts"])), "stored to memory")

    def test_argument_followed_into_the_callee(self):
        deref = ("g", ["r1 = [r0+0]", "rts"])
        self.fails(listing(("f", [f"r0 = {ROM}", f"call 26 {at('g', 0x10)}", "rts"]), deref),
                   "argument of a call")
        relay = ("g", ["r4 = r0", f"call 10 {at('h', 0x20)}", "r0 = [r4+0]", "rts"])
        self.fails(listing(("f", [f"r0 = {ROM}", f"call 26 {at('g', 0x10)}", "rts"]), relay, ("h", ["rts"])),
                   "argument of a call")

    def test_rom_offset_in_memory_operand(self):
        self.fails(listing(("f", [f"r1 = [r0+{ROM_NEG}]", "rts"])), "memory operand")

    def test_unknown_form(self):
        self.fails(listing(("f", [f"r1 = {ROM}", "pfetch r1", "rts"])), "does not model")


class Arithmetic(unittest.TestCase):
    """ROM-window numbers that only ever take part in arithmetic or comparisons pass"""

    def passes(self, text):
        self.assertEqual(errors(text), [])

    def test_compare_only(self):
        self.passes(listing(("f", [f"r2 = {ROM}", f"if (r1 < r2) goto 2 {at('f', 0xa)}", "r0 = 1", "r0 = 0",
                                   "r2 = 0", "rts"])))

    def test_overwritten(self):
        self.passes(listing(("f", [f"r1 = {ROM}", "r0 = r0 + r1", "r0 = r0 * r3", "r1 = r2",
                                   "[r6+0] = r0", "r0 = 0", "rts"])))

    def test_range_proves_value_outside(self):
        # ssnap_trigger's form: a clamped signal plus a constant pair, stored: its interval is [0, 2^24]
        self.passes(listing(("f", ["r1 = -1677721", "r9 = 2516582", "r1 += r9", "r0 = smax(r0, r1)",
                                   "r1 = 15099495", "r1 += r9", "r0 = smin(r0, r1)", "r0 += r9",
                                   "r1 = -3355443", "r0 = r0 + r1", "[r6+-8] = r0", "r1 = r8", "rts"])))

    def test_unbounded_sum_is_still_refused(self):
        found = errors(listing(("f", ["r1 = -3355443", "r0 = r0 + r1", "[r6+-8] = r0", "r1 = r8", "rts"])))
        self.assertTrue(found)

    def test_argument_followed_into_arithmetic_callee(self):
        qm = ("qm", ["[--sp] = {r4}", "r3_r2 = r1 * r0 (s)", "r0 = 8388608", "r4 = 0", "r0 = r2 + r0",
                     "r1 = r3 + r4 + c", "r1_r0 >>= 24", "{r4} = [sp++]", "rts"])
        self.passes(listing(("f", [f"r1 = {ROM}", "r0 = r0 + r1", "r1 = r7", f"call 10 {at('qm', 0x10)}",
                                   "r0 = 0", "rts"]), qm))

    def test_and_mask(self):
        self.passes(listing(("f", [f"r2 = r2 & {ROM}", "r1 |= r2", "[r6+-20] = r1", "rts"])))
        self.passes(listing(("f", [f"[r6+-76] &= {ROM}", "rts"])))
        # a ROM address in a register, masked, is still one
        found = errors(listing(("f", [f"r2 = {ROM}", "r2 = r2 & -4", "r1 = [r2+0]", "rts"])))
        self.assertTrue(found)

    def test_unreachable_bytes_are_notes(self):
        text = listing(("f", ["rts", f"r1 = {ROM}", "r2 = [r1+0]"]))
        found, notes, _ = rom_guard.audit(text)
        self.assertEqual(found, [])
        self.assertTrue(any("no entry reaches" in n for n in notes))
        # unless something branches there
        text = listing(("f", [f"goto 2 {at('f', 0x4)}", "rts", f"r1 = {ROM}", "r2 = [r1+0]", "rts"]))
        self.assertTrue(errors(text))

    def test_xip_to_ram_call_is_not_a_constant(self):
        self.passes(listing(("f", ["call -4174336 <ram_fn : 1c05000 >", "rts"])))


class RealBuilds(unittest.TestCase):
    """the open builds' own functions with ROM-window numbers, and the same code made to dereference them"""

    def test_classic_functions_pass(self):
        found, notes, names = rom_guard.audit(real("llvm-wz26.dis.gz"))
        self.assertEqual(found, [])
        self.assertEqual(set(names), {"core_fml_rx", "ssnap_trigger", "scrak_render", "hci_controller_init"})
        self.assertEqual(sum("followed, not used as an address" in n for n in notes), 5)

    def test_wifi_function_passes(self):
        found, _, names = rom_guard.audit(real("llvm-wifi.dis.gz"))
        self.assertEqual((found, names), ([], ["bt_fml_rx"]))

    def mutated(self, name, old, new):
        text = real(name)
        self.assertEqual(text.count(old), 1, old)
        return errors(text.replace(old, new))

    def test_window_compare_made_a_load(self):
        found = self.mutated("llvm-wz26.dis.gz", "if (r1 < r2) goto 4452", "r1 = [r2+0]")
        self.assertTrue(any("core_fml_rx" in e and "memory address" in e for e in found), found)
        found = self.mutated("llvm-wifi.dis.gz", "r3 = r1 + r2\n", "r3 = [r2+0]\n")
        self.assertTrue(any("bt_fml_rx" in e for e in found), found)

    def test_snare_store_through_the_constant(self):
        found = self.mutated("llvm-wz26.dis.gz", "08 1c \tr0 = r0 + r1\n  200e8ea:    e0 7e \t[r6+-8] = r0",
                             "08 1c \tr0 = r0 + r1\n  200e8ea:    e0 7e \t[r1+-8] = r0")
        self.assertTrue(any("ssnap_trigger" in e and "memory address" in e for e in found), found)

    def test_snare_sum_with_unproven_range(self):
        found = self.mutated("llvm-wz26.dis.gz", "08 1c \tr0 = r0 + r1\n  200e8ea", "08 1c \tr0 = r5 + r1\n  200e8ea")
        self.assertTrue(any("ssnap_trigger" in e and "stored to memory" in e for e in found), found)

    def test_callee_that_dereferences(self):
        found = self.mutated("llvm-wz26.dis.gz", "r3_r2 = r1 * r0 (s)", "r3_r2 = [r0+0]")
        self.assertTrue(any("scrak_render" in e and "qm" in e for e in found), found)


class Listing(unittest.TestCase):
    """llvm-objdump's listing in JieLi's form: branch targets computed and checked, constants noted"""
    SYMS = ("02000200 g     F .text\t00000010 f\n02000300 l     F .text\t00000004 g\n"
            "01c08000 g     O .bss\t00000004 counter\n")

    def test_targets_and_notes(self):
        dis = ("02000200 <f>:\n 2000200: 80 ea 7e 00  \t\tcall 252 <g>\n"
               " 2000204: c0 ff 00 80 c0 01    \t\tr0 = 29392896\n 200020a: 00 0f        \t\tgoto -12 <f>\n")
        out = llvm_listing.vendorize(dis, self.SYMS)
        self.assertIn("call 252 <g : 2000300 >", out)
        self.assertIn("r0 = 29392896 <counter : 1c08000 >", out)
        self.assertIn("goto -12 <f : 2000200 >", out)
        self.assertIn("f:\n", out)

    def test_disagreement_stops(self):
        dis = "02000200 <f>:\n 2000200: 80 ea 7e 00  \t\tcall 250 <g>\n"
        with self.assertRaises(ValueError):
            llvm_listing.vendorize(dis, self.SYMS)

    def test_hex_to_decimal(self):
        dis = "02000200 <f>:\n 2000200: 60 e0 a8 14  \t\tr1 = 0xFFC40000\n"
        self.assertIn(f"r1 = {ROM}", llvm_listing.vendorize(dis, self.SYMS))


class OpenToolchain(unittest.TestCase):
    """C compiled and linked by the pinned open toolchain: real ROM accesses fail, arithmetic passes"""
    SOURCE = r"""
#define ROM ((volatile unsigned *)0xFFC40000u)
volatile unsigned sink;
unsigned *volatile slot;
__attribute__((noinline)) unsigned peek(volatile unsigned *p) { return p[3]; }
__attribute__((noinline)) int window(int x) { return x < -4080001; }
unsigned load(void) { return ROM[1]; }
unsigned indexed(unsigned i) { return ROM[i]; }
unsigned branch(int c) { volatile unsigned *p = c ? ROM : (volatile unsigned *)&sink; return *p; }
unsigned argument(void) { return peek(ROM); }
void escape(void) { slot = (unsigned *)ROM; }
void call(void) { ((void (*)(void))0xFFC40100u)(); }
int arithmetic(int x) { sink = window(x); return 0; }
"""
    EXPECT = {"load", "indexed", "branch", "argument", "escape", "call"}

    def test_compiled(self):
        try:
            import llvm_tc
            llvm_tc.check()
        except SystemExit as e:
            self.skipTest(f"open toolchain not installed: {e}")
        with tempfile.TemporaryDirectory() as tmp:
            src, obj, elf = (Path(tmp) / n for n in ("rom.c", "rom.o", "rom.elf"))
            src.write_text(self.SOURCE)
            subprocess.run([llvm_tc.exe("cc"), "-mcpu=r3", "-Oz", "-ffreestanding", "-c", src, "-o", obj], check=True)
            subprocess.run([llvm_tc.exe("ld"), "-e", "load", "-Ttext=0x2000120", obj, "-o", elf], check=True)
            dis = subprocess.run([llvm_tc.exe("objdump"), "-d", elf], capture_output=True, text=True, check=True)
            syms = subprocess.run([llvm_tc.exe("objdump"), "-t", elf], capture_output=True, text=True, check=True)
        found = rom_guard.audit(llvm_listing.vendorize(dis.stdout, syms.stdout))[0]
        failing = {e.split(":")[0] for e in found}
        self.assertEqual(failing, self.EXPECT, found)


if __name__ == "__main__":
    unittest.main()

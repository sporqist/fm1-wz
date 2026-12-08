# SPDX-License-Identifier: GPL-3.0-only
"""Rewrite an `llvm-objdump -d` listing of a pi32v2 ELF in the form of JieLi's objdump, so the release gates
(build.check, check_update_path, check_ble_boot, stack_depth, rom_guard) read both toolchains' output alike.

JieLi's objdump prints `name:` headers, `  ADDR:    BYTES \tTEXT` lines and annotates branch targets and
address-like constants as `N <sym+0xOFF : addr >`. llvm-objdump prints `ADDR <name>:` headers, branch targets as
`N <sym+0xoff>` and constants without notes, some in hex. This module:
  - computes every branch and call target from the instruction's own address, length and displacement and checks
    it against llvm-objdump's own symbolic note (a disagreement stops the build);
  - prints every immediate in decimal, and notes each one in the RAM or XIP window with its nearest symbol, as
    JieLi's objdump does (gate 3 needs `rN = <fn : addr>` for an address load before `call rN`).
Nothing else is changed: the instruction text is llvm-objdump's."""
import bisect
import re

HEADER = re.compile(r"^([0-9a-f]+) <(.+)>:\s*$")
LINE = re.compile(r"^\s*([0-9a-f]+):\s((?:[0-9a-f]{2} )+)\s*\t+(.*)$")
TARGET = re.compile(r"(-?\d+) <([^<>]+)>")
SYMBOL = re.compile(r"^([0-9a-f]{8})\s+(\S*)\s+(\S*)\s+(\S+)\s+([0-9a-f]{8})\s+(.+)$")
NUMBER = re.compile(r"(?<![\w.])(-?)(0x[0-9a-fA-F]+|\d+)(?![\w])")
ADDRESSES = (0x01C00000, 0x02100000)


class Symbols:
    def __init__(self, table):
        rows = []
        for line in table.splitlines():
            m = SYMBOL.match(line.rstrip())
            if not m:
                continue
            value, _, kind, section, _, name = m.groups()
            if kind == "df" or name.startswith(".L") or section in ("*ABS*", "*UND*") or not name.strip():
                continue
            # prefer functions, then objects, then other labels; then the name, so the choice is stable
            rank = {"F": 0, "O": 1}.get(kind, 2)
            rows.append((int(value, 16), rank, name.strip()))
        rows.sort()
        self.values = [r[0] for r in rows]
        self.rows = rows
        self.by_name = {}
        for value, rank, name in rows:              # (local names repeat: static functions of several units)
            self.by_name.setdefault(name, set()).add(value)

    def near(self, addr):
        i = bisect.bisect_right(self.values, addr)
        if not i:
            return None
        value = self.values[i - 1]
        j = bisect.bisect_left(self.values, value)
        _, _, name = min(self.rows[j:i], key=lambda r: (r[1], r[2]))
        return name, addr - value

    def note(self, addr):
        near = self.near(addr)
        if near is None:
            return f"<{addr:x}>"
        name, off = near
        return f"<{name}{f'+0x{off:X}' if off else ''} : {addr:x} >"

    def names(self, text, addr):
        """whether the symbolic note `text` (`sym` or `sym+0xoff`) can name `addr`; None: an unknown symbol"""
        name, _, off = text.partition("+")
        if name not in self.by_name:
            return None
        return any(v + (int(off, 16) if off else 0) == addr for v in self.by_name[name])


def _decimal(text):
    def one(m):
        sign, digits = m.groups()
        value = int(digits, 0)
        return str(-value if sign else value)
    return NUMBER.sub(one, text)


def _rewrite(addr, size, text, symbols):
    branch = re.search(r"\b(goto|call)\b", text)
    target = TARGET.search(text) if branch else None
    if target:
        disp, llvm_note = int(target.group(1)), target.group(2)
        dest = addr + size + disp
        if symbols.names(llvm_note, dest) is False:
            raise ValueError(f"{addr:x}: branch to {dest:x} but llvm-objdump names {llvm_note}")
        head, tail = text[:target.start()], text[target.end():]
        return f"{_decimal(head)}{disp} {symbols.note(dest)}{_decimal(tail)}"
    if TARGET.search(text):
        raise ValueError(f"{addr:x}: unexpected symbolic operand in {text!r}")
    text = _decimal(text)

    def note(m):
        value = int(m.group(0)) & 0xFFFFFFFF
        inside = text.count("[", 0, m.start()) > text.count("]", 0, m.start())
        if inside or not ADDRESSES[0] <= value < ADDRESSES[1]:
            return m.group(0)
        return f"{m.group(0)} {symbols.note(value)}"
    return re.sub(r"(?<![\w.+])-?\d+(?![\w])", note, text)


def vendorize(listing, table):
    """the JieLi-style listing of `llvm-objdump -d` output `listing`, `table` being `llvm-objdump -t`"""
    symbols = Symbols(table)
    out = []
    for raw in listing.splitlines():
        m = HEADER.match(raw)
        if m:
            out.append(f"{m.group(2)}:")
            continue
        m = LINE.match(raw)
        if not m:
            out.append(raw)
            continue
        addr, encoding, text = int(m.group(1), 16), m.group(2).split(), m.group(3).strip()
        if text != "<unknown>":
            text = _rewrite(addr, len(encoding), text, symbols)
        out.append(f"  {addr:x}:    {' '.join(encoding)} \t{text}")
    return "\n".join(out) + "\n"

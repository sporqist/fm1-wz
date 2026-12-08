# SPDX-License-Identifier: GPL-3.0-only
"""The ROM guard: nothing in the application may call, jump into, load from or store to the chip ROM
(0xFFC00000-0xFFCFFFFF), and no value that may be a ROM address may leave a function where the guard cannot follow it.

The earlier guard refused every instruction that wrote a ROM-window number. Clang 23 also writes such numbers as
plain arithmetic constants (-3355443 is 0xFFCCCCCD), so this guard follows each one by dataflow instead, over a
JieLi-style listing (JieLi's objdump, or llvm-objdump through llvm_listing.vendorize):

  - Per function, a forward analysis over its control flow: branches, `if (...) {` blocks (their lengths decoded from
    the encoding), loops to a fixpoint, and every instruction reachable at once with the joined state after an
    indirect jump (`goto rN`, `tbb`, `tbh`). Entries: each function's start and every address that a call, a branch
    from another function or a constant names inside code.
  - Each register holds a signed interval and a mark: the value came from a ROM-window immediate. The mark and the
    interval pass through copies, + and -, &, |, ^, insert, smin and smax, increments of a pointer, and pairs. Any
    other operation, and a load, gives an unmarked unknown value. A ROM-window immediate inside a memory operand is
    refused outright.
  - A register MAY BE ROM when it is marked and its interval meets the ROM window, or when its interval is known
    (not the full range) and meets the window (an address built from other constants).
  - Refused uses of such a register: a memory base or index (load, store, prefetch, table branch, test-and-set), a
    call or goto target, a write to sp or a special register. Refused escapes, which the guard does not follow:
    a store of it as a value (to any memory, including the stack and push lists), r0-r3 at a call, r0-r1 at a
    return, any register at a branch into another function. Refused also: a direct call or goto to a ROM address,
    and any instruction form the guard does not know that reads such a register.
  - A ROM-window immediate that no entry reaches is data inside .text (llvm-objdump decodes jump tables as code); it
    is reported as a note.
Pure arithmetic and comparison pass: a marked value compared, multiplied, shifted, overwritten, or stored only once
its interval proves it lies outside the window.

  rom_guard.py LISTING    report on a listing (exit 1 on any finding)"""
import re
import sys

ROM = (0xFFC00000, 0xFFD00000)
WIN = (ROM[0] - (1 << 32), ROM[1] - 1 - (1 << 32))      # the window as signed 32-bit values
LO, HI = -(1 << 31), (1 << 31) - 1
TOP = (LO, HI)
GPR = [f"r{i}" for i in range(16)]
ARGS, RESULTS = GPR[:4], GPR[:2]
LABEL = re.compile(r"^([A-Za-z_.$][\w.$]*):\s*$")
LINE = re.compile(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*\t(.*)$")
NOTE = re.compile(r"\s*#?\s*<[^<>]*>")
TARGET = re.compile(r"<[^<>:]*:\s*([0-9a-f]+)\s*>")
MEM = re.compile(r"[bhw]?\[[^\]]*\]")
REG = re.compile(r"\b(r\d+(?:_r\d+)?|sp|ssp|usp|rets|reti|retx|rete|psr|pc|icfg|maccl|macch|q)\b")
OPS = (">>>=", "<<=", ">>=", "+=", "-=", "&=", "|=", "^=", "*=", "/=", "<=", "=")
NUM = r"-?\d+"
OPND = rf"(r\d+|{NUM})"


def s32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v & 0x80000000 else v


def in_rom(v):
    return ROM[0] <= (v & 0xFFFFFFFF) < ROM[1]


def meets(iv):
    return iv[0] <= WIN[1] and iv[1] >= WIN[0]


class Val:
    __slots__ = ("mark", "lo", "hi")

    def __init__(self, mark=False, lo=LO, hi=HI):
        self.mark, self.lo, self.hi = mark, lo, hi

    def rom(self):
        return meets((self.lo, self.hi)) and (self.mark or self.lo == self.hi)

    def key(self):
        return (self.mark, self.lo, self.hi)


UNKNOWN = Val()


def const(v):
    v = s32(v)
    return Val(in_rom(v), v, v)


def join(a, b):
    return Val(a.mark or b.mark, min(a.lo, b.lo), max(a.hi, b.hi))


def add(a, b, sign=1):
    lo, hi = (a.lo + b.lo, a.hi + b.hi) if sign > 0 else (a.lo - b.hi, a.hi - b.lo)
    if (a.lo, a.hi) == TOP or (b.lo, b.hi) == TOP or lo < LO or hi > HI:
        lo, hi = TOP
    return Val(a.mark or b.mark, lo, hi)


def bitwise(vals):
    return Val(any(v.mark for v in vals))


def minmax(op, a, b):
    mark = a.mark or b.mark
    if op == "smax":
        return Val(mark, max(a.lo, b.lo), max(a.hi, b.hi))
    if op == "smin":
        return Val(mark, min(a.lo, b.lo), min(a.hi, b.hi))
    return Val(mark)                                  # unsigned: no signed interval


class Finding(Exception):
    pass


class Insn:
    __slots__ = ("addr", "size", "enc", "text", "plain", "target", "pair")

    def __init__(self, addr, enc, text):
        self.addr, self.enc, self.size = addr, enc, len(enc)
        self.text = text
        t = TARGET.search(text)
        self.target = int(t.group(1), 16) if t and re.search(r"\b(goto|call)\b", text) else None
        self.plain = NOTE.sub("", text).strip()
        self.pair = self.plain.endswith("#")
        self.plain = self.plain.rstrip("# ").strip()

    def where(self):
        return f"{self.addr:x}: {self.text.strip()}"


def functions(listing):
    out, name = [], None
    for line in listing.splitlines():
        m = LABEL.match(line)
        if m:
            if m.group(1).startswith(".") and name is not None:
                continue
            name = m.group(1)
            out.append((name, []))
            continue
        m = LINE.match(line)
        if m and name is not None:
            out[-1][1].append(Insn(int(m.group(1), 16), m.group(2).split(), m.group(3)))
    return [(n, body) for n, body in out if body]


def numbers(text, memory=False):
    """the immediates of an instruction, except branch displacements (a call from XIP to RAM code is about -4 MiB
    away, inside the window as a number), and except memory operands' offsets unless `memory`"""
    text = re.sub(rf"\b(call|goto)\s+{NUM}", r"\1", text if memory else MEM.sub(" ", text))
    return [int(x) for x in re.findall(rf"(?<![\w.])({NUM})(?![\w])", text)]


def regs(text):
    out = []
    for r in REG.findall(text):
        out.extend(r.split("_") if r.startswith("r") else [r])
    return out


def reglist(text):
    out = []
    for part in text.strip("{} ").split(","):
        part = part.strip()
        m = re.fullmatch(r"r(\d+)-r(\d+)", part)
        if m:
            a, b = sorted((int(m.group(1)), int(m.group(2))))
            out.extend(f"r{i}" for i in range(a, b + 1))
        elif part:
            out.append(part)
    return out


def split(text):
    """(lhs, op, rhs) at the assignment outside memory operands, or None"""
    depth = 0
    i = 0
    while i < len(text):
        c = text[i]
        if c in "[(":
            depth += 1
        elif c in "])":
            depth -= 1
        elif depth == 0:
            for op in OPS:
                if text.startswith(op, i):
                    before, after = text[i - 1:i], text[i + len(op):i + len(op) + 1]
                    if op == "=" and (before in "=!<>" or after == "="):
                        break
                    if op == "<=" and not re.search(r"\binsert\(", text):
                        break                         # a comparison, not insert's write
                    return text[:i].strip(), op, text[i + len(op):].strip()
        i += 1
    return None


class Function:
    """one analysis of a function's instructions from some entries, with given entry states"""

    def __init__(self, guard, name, body, starts, init=None, standalone=True):
        self.guard, self.name, self.body = guard, name, body
        self.index = {insn.addr: i for i, insn in enumerate(body)}
        self.lo, self.hi = body[0].addr, body[-1].addr + body[-1].size
        self.starts = starts
        self.init = init or {}
        self.standalone = standalone
        self.findings = []
        self.reached = set()
        self.indirect = False
        self.tolerant = False

    # ---- control flow

    def block_ends(self):
        """{opener index: (then start, else start, after)} for `if (...) {` blocks, sizes from the encoding"""
        ends = {}
        for i, insn in enumerate(self.body):
            if re.match(r"^if[sf]?\b.*\{$", insn.plain) and insn.size >= 4:
                word = int(insn.enc[3] + insn.enc[2], 16)
                then, other = (word >> 14 & 3) + 1, word >> 12 & 3
                k = i + 1
                for _ in range(then):
                    k = self.skip(k)
                e = k
                for _ in range(other):
                    e = self.skip(e)
                ends[i] = (i + 1, k, e)
        return ends

    def skip(self, k):
        """index after the block instruction at k (a parallel pair counts once)"""
        if k < len(self.body) and self.body[k].pair:
            k += 1
        return k + 1

    # ---- transfer

    def check(self, insn, state, names, what):
        bad = [r for r in names if state.get(r, UNKNOWN).rom()]
        for r in bad:
            self.findings.append(f"{self.name}: {r} may hold a ROM address ({what}) at {insn.where()}")
        return bad

    def operand(self, state, x):
        return const(int(x)) if re.fullmatch(NUM, x) else state.get(x, UNKNOWN)

    def hand_over(self, insn, state, target, names, what):
        """values that may be ROM passed to code at `target`: follow them there"""
        marked = {r: state[r] for r in names if state.get(r, UNKNOWN).rom()}
        if not marked:
            return
        if target is None:
            self.check(insn, state, names, what)
            return
        for line in self.guard.follow(target, marked):
            self.findings.append(f"{self.name}: {what} at {insn.where()} -> {line}")

    def step(self, insn, state):
        """(state after insn, kind, target); kind None, 'goto', 'cond', 'ret', 'tail', 'indirect', 'block', 'stop'"""
        t = insn.plain
        s = dict(state)
        if t == "<unknown>":
            return s, "stop", None
        for m in MEM.finditer(t):
            if any(in_rom(int(x)) for x in re.findall(rf"(?<![\w.])({NUM})(?![\w])", m.group(0))):
                self.findings.append(f"{self.name}: ROM-window offset in a memory operand at {insn.where()}")
            self.check(insn, state, regs(m.group(0)), "memory address")
        if insn.target is not None and in_rom(insn.target):
            self.findings.append(f"{self.name}: branch or call to ROM address {insn.target:#010x} at {insn.where()}")
        if re.match(r"^call\b", t):
            if insn.target is None:
                self.check(insn, state, regs(t), "call target")
            self.hand_over(insn, state, insn.target, ARGS, "argument of a call")
            for r in ARGS:
                s[r] = UNKNOWN
            return s, None, None
        m = re.match(r"^(?:if[sf]?\s*\((.*)\)\s*)?goto\b(.*)$", t)
        if m:
            cond, rest = m.groups()
            if insn.target is None:
                self.check(insn, state, regs(rest), "goto target")
                return s, "indirect", None
            dec = re.search(r"--(r\d+)", cond or "")
            if dec:
                s[dec.group(1)] = add(state.get(dec.group(1), UNKNOWN), const(1), -1)
            if not self.lo <= insn.target < self.hi:
                self.hand_over(insn, s, insn.target, GPR, "branch into another function")
                return s, "cond-tail" if cond else "tail", insn.target
            return s, "cond" if cond else "goto", insn.target
        if re.match(r"^if[sf]?\b.*\{$", t):
            dec = re.search(r"--(r\d+)", t)
            if dec:
                s[dec.group(1)] = add(state.get(dec.group(1), UNKNOWN), const(1), -1)
            return s, "block", None
        if t in ("rts", "rti", "rtx", "rte") or re.match(r"^(pc = \[sp\+\+\]|\{[^}]*\bpc\b[^}]*\} = \[sp\+\+\])$", t):
            self.check(insn, state, RESULTS, "returned value")
            return s, "ret", None
        if re.match(r"^(tbb|tbh)\b", t):
            return s, "indirect", None
        parts = split(t)
        if parts is None:
            self.check(insn, state, regs(MEM.sub(" ", t)), "operand of an instruction the guard does not model")
            if re.match(r"^rep\b", t) and not self.tolerant:
                self.findings.append(f"{self.name}: rep block (not modelled) in an analysed function at "
                                     f"{insn.where()}")
            return s, None, None
        lhs, op, rhs = parts
        # pre/post increments in memory operands: the base stays a pointer, moved
        for mm in re.finditer(r"\[(\+\+|--)?(r\d+|sp)(\+\+|--)?=(-?\d+|r\d+)\]", t):
            base = mm.group(2)
            sign = -1 if "--" in (mm.group(1) or "") + (mm.group(3) or "") else 1
            if base != "sp":
                s[base] = add(state.get(base, UNKNOWN), self.operand(state, mm.group(4)), sign)
        if MEM.match(lhs):                                 # a store, a push, a read-modify-write
            values = reglist(rhs) if rhs.startswith("{") else regs(rhs)
            self.check(insn, state, values, "value stored to memory")
            return s, None, None
        if lhs.startswith("{"):                           # a pop
            for r in reglist(lhs):
                if r in GPR:
                    s[r] = UNKNOWN
            return s, None, None
        dests = lhs.split("_") if re.fullmatch(r"r\d+_r\d+", lhs) else [lhs]
        if any(d not in GPR for d in dests):
            if dests == ["sp"] and re.fullmatch(NUM, rhs) and op in ("+=", "-="):
                return s, None, None
            self.check(insn, state, regs(MEM.sub(" ", rhs)), f"written to {lhs}")
            return s, None, None
        if MEM.search(rhs):                               # a load: a fresh value
            for d in dests:
                s[d] = UNKNOWN
            return s, None, None
        value = self.value(state, dests, op, rhs)
        for i, d in enumerate(dests):
            s[d] = value[i] if value else UNKNOWN
        return s, None, None

    def value(self, state, dests, op, rhs):
        get = lambda x: self.operand(state, x)

        def mask(a, b, which):
            # an AND with an immediate keeps only bits of the register: the immediate is a mask, not a value
            # that can make an address; with two registers both may carry one
            if which == "&" and re.fullmatch(NUM, b) and not re.fullmatch(NUM, a):
                v = get(a)
                return Val(v.mark)
            both = [get(a), get(b)]
            if all(v.lo == v.hi for v in both):
                x, y = both[0].lo, both[1].lo
                return const({"&": x & y, "|": x | y, "^": x ^ y}[which])
            return bitwise(both)
        if len(dests) == 2:
            m = re.fullmatch(r"(r\d+)_(r\d+)", rhs)
            return [get(m.group(1)), get(m.group(2))] if m and op == "=" else None
        d = dests[0]
        if op in ("+=", "-="):
            m = re.fullmatch(OPND, rhs)
            return [add(get(d), get(m.group(1)), 1 if op == "+=" else -1)] if m else None
        if op in ("&=", "|=", "^="):
            m = re.fullmatch(rf"(~?){OPND}", rhs)
            if not m:
                return None
            if m.group(1):
                return [bitwise([get(d), get(m.group(2))])]
            return [mask(d, m.group(2), op[0])]
        if op == "<=":                                     # insert(src, p:N, l:N) into d
            m = re.fullmatch(r"insert\((r\d+),.*\)", rhs)
            return [bitwise([get(d), get(m.group(1))])] if m else None
        if op != "=":
            return None                                   # shifts, multiplies, divisions: arithmetic
        m = re.fullmatch(OPND, rhs)
        if m:
            return [get(m.group(1))]
        m = re.fullmatch(rf"{OPND} ([+-]) {OPND}( \+ c)?", rhs)
        if m:
            v = add(get(m.group(1)), get(m.group(3)), 1 if m.group(2) == "+" else -1)
            return [Val(v.mark) if m.group(4) else v]
        m = re.fullmatch(rf"{OPND} ([&|^]) (~?){OPND}", rhs)
        if m:
            if m.group(3):
                return [bitwise([get(m.group(1)), get(m.group(4))])]
            return [mask(m.group(1), m.group(4), m.group(2))]
        m = re.fullmatch(rf"([su](?:max|min))\({OPND}, {OPND}\)", rhs)
        if m:
            return [minmax(m.group(1), get(m.group(2)), get(m.group(3)))]
        return None

    # ---- fixpoint

    def run(self):
        self.pass_(self.starts, self.init)
        if self.indirect and self.standalone:
            # an indirect jump (goto rN, tbb, tbh) carries no register that may be ROM (checked there): every
            # instruction may be its target, so each one is an entry with nothing marked
            self.tolerant = True
            self.pass_(range(len(self.body)), {})
        return self

    def pass_(self, entries, init):
        n = len(self.body)
        blocks = self.block_ends()
        states = [None] * (n + 1)
        changes = [0] * (n + 1)
        work = []

        def flow(i, st):
            if i > n or st is None:
                return
            old = states[i]
            new = dict(st) if old is None else {r: join(old.get(r, UNKNOWN), st.get(r, UNKNOWN))
                                                for r in set(old) | set(st)}
            if old is not None and all(old.get(r, UNKNOWN).key() == new[r].key() for r in new):
                return
            changes[i] += 1
            if changes[i] > 6:                               # widen a growing loop interval
                new = {r: Val(v.mark) if old.get(r, UNKNOWN).key() != v.key() else v for r, v in new.items()}
            states[i] = new
            work.append(i)

        for e in entries:
            flow(e, init)
        while work:
            i = work.pop()
            if i >= n:
                continue
            self.reached.add(i)
            insn = self.body[i]
            after, kind, target = self.step(insn, states[i])
            if kind == "stop":
                continue
            if kind == "block":
                then, other, end = blocks[i]
                flow(then, after)
                flow(other, after)
                continue
            if kind == "indirect":
                self.check(insn, states[i], GPR, "register live at an indirect jump")
                self.indirect = True
                continue
            if kind in ("goto", "cond"):
                if target in self.index:
                    flow(self.index[target], after)
                elif not self.tolerant:
                    self.findings.append(f"{self.name}: branch into the middle of an instruction at {insn.where()}")
            if kind in ("goto", "ret", "tail"):
                continue
            nxt = i + 1
            for opener, (then, other, end) in blocks.items():
                if other != end and nxt == other and opener < i < other:
                    nxt = end                                # the then-part skips the else-part
            flow(nxt, after)


class Guard:
    def __init__(self, listing):
        self.funcs = functions(listing)
        self.owner = {}
        for k, (name, body) in enumerate(self.funcs):
            for i, insn in enumerate(body):
                self.owner[insn.addr] = (k, i)
        self.memo, self.busy = {}, set()

    def follow(self, target, marked):
        """findings when code at `target` starts with the registers `marked` (all else unknown)"""
        if target not in self.owner:
            return [f"{target:#x}: not code in the listing"]
        k, i = self.owner[target]
        key = (target, tuple(sorted((r, v.key()) for r, v in marked.items())))
        if key in self.memo:
            return self.memo[key]
        if key in self.busy:
            return [f"{target:#x}: recursion with a value that may be ROM"]
        self.busy.add(key)
        name, body = self.funcs[k]
        fn = Function(self, name, body, [i], dict(marked), standalone=False).run()
        self.busy.discard(key)
        self.memo[key] = fn.findings
        return fn.findings

    def audit(self):
        entries = {}
        for k, (name, body) in enumerate(self.funcs):
            for insn in body:
                refs = [insn.target] if insn.target is not None else []
                refs += [int(a, 16) for a in re.findall(r":\s*([0-9a-f]+)\s*>", insn.text)]
                for a in refs:
                    if a in self.owner and self.owner[a][0] != k or (a in self.owner and insn.target is None):
                        entries.setdefault(self.owner[a][0], set()).add(self.owner[a][1])
        errors, notes, analysed = [], [], []
        for k, (name, body) in enumerate(self.funcs):
            roms = [i for i, insn in enumerate(body) if any(in_rom(v) for v in numbers(insn.plain, memory=True))
                    or (insn.target is not None and in_rom(insn.target))]
            if not roms:
                continue                                  # nothing here can make a value that may be ROM
            fn = Function(self, name, body, sorted(entries.get(k, set()) | {0})).run()
            analysed.append(name)
            errors += fn.findings
            for i in roms:
                if i not in fn.reached:
                    notes.append(f"{name}: ROM-window number in bytes no entry reaches (data in .text) at "
                                 f"{body[i].where()}")
                else:
                    notes.append(f"{name}: ROM-window number followed, not used as an address at {body[i].where()}")
        return list(dict.fromkeys(errors)), notes, analysed


def audit(listing):
    """(errors, notes, analysed function names) of the ROM guard over a JieLi-style listing"""
    return Guard(listing).audit()


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    errors, notes, names = audit(open(sys.argv[1], encoding="utf-8", errors="replace").read())
    for line in notes:
        print("note ", line)
    for line in errors:
        print("FAIL ", line)
    print(f"{len(names)} functions analysed, {len(errors)} findings")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())

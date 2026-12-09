#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Why did an FM-1 restart: its reset and crash record, symbolized, in one step.

Reads the reset record ('R') of every connected unit running a diagnostics build (WZ_LINK_DIAG=1) through
tools/linkdiag.py's query, finds the ELF the unit runs, and prints the reset cause, the main loop's breadcrumbs and every
code address of the record (pc, rets, the branch trace, the watchdog's pc, the BT library fault's pc) as
function+offset with the file:line where that function is defined.

    python fm1_crash.py                          every unit (handshake on every Hortator / WZ FM-1 port)
    python fm1_crash.py --flash-id B36014        one unit
    python fm1_crash.py --record diag.jsonl      a saved linkdiag / hwtest answer instead of a unit (no MIDI)
    python fm1_crash.py --elf WZ-...-diag.elf    this ELF, not the one looked up

Which ELF: the packages folder (--packages, else $WZ_PKG_DIR, else ~/fm1-backups/packages) holds, per package, the
.fwsc and next to it <package>.elf, <package>.map, <package>.json (build report + firmware version + diag flag) and
<package>.lines.json (function -> file:line), as tools/wz_store.py writes them. fm1_install.py appends each install to
installed.jsonl there (flash id, package, sha256). The unit's last install record picks the package by its hash; without
one, the packages whose firmware version matches the unit's (and that are diagnostics builds, as the unit answered the
diagnostics query) are the candidates: one is used, several are reported and the newest is used. Only reads the units."""
import argparse
import json
import os
import re
import struct
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

XIP_LO = 0x02000120                     # app.ld: the XIP window's code starts here
RAM_CODE = (0x01C00000, 0x01C06000)     # .ram_text
DBG_BITS = {12: "PC limit (instruction fetch outside the code)", 13: "write into a guarded range",
            4: "bus: invalid access", 5: "bus: invalid access", 16: "bus: invalid read", 17: "bus: invalid write",
            18: "bus: invalid fetch", 19: "bus: invalid access", 20: "bus: invalid access", 21: "bus: invalid access"}
EMU_BITS = {3: "stack limit"}


# ---------------------------------------------------------------- ELF symbols ---
class Symbols:
    """the function symbols of an ELF32 (little-endian) from its .symtab, and _etext"""

    def __init__(self, data, lines=None):
        self.syms, self.etext, self.lines = [], None, lines or {}
        if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
            raise ValueError("not a little-endian ELF32 file")
        shoff, = struct.unpack_from("<I", data, 0x20)
        shentsize, shnum, _ = struct.unpack_from("<HHH", data, 0x2E)
        secs = [struct.unpack_from("<10I", data, shoff + i * shentsize) for i in range(shnum)]
        for s in secs:
            if s[1] != 2:                                   # SHT_SYMTAB
                continue
            strtab = secs[s[6]]
            for k in range(s[5] // 16):
                name_off, value, size, info, _, shndx = struct.unpack_from("<IIIBBH", data, s[4] + 16 * k)
                end = data.index(b"\0", strtab[4] + name_off)
                name = data[strtab[4] + name_off:end].decode("latin-1")
                if name == "_etext":
                    self.etext = value
                if not name or name.startswith((".L", "$")) or shndx == 0 or info & 0xF not in (0, 2):
                    continue
                if is_code(value, self.etext or 0x03000000):
                    self.syms.append((value, size, name))
        self.syms.sort()
        self.addrs = [a for a, _, _ in self.syms]

    @classmethod
    def load(cls, elf):
        elf = Path(elf)
        lines = {}
        side = elf.with_suffix(".lines.json")
        if side.exists():
            lines = json.loads(side.read_text(encoding="utf-8"))
        return cls(elf.read_bytes(), lines)

    def at(self, addr):
        """(name, offset) of the function holding addr, None outside every function"""
        import bisect
        i = bisect.bisect_right(self.addrs, addr) - 1
        if i < 0 or not self.in_code(addr):
            return None
        a, _, name = self.syms[i]
        return name, addr - a

    def in_code(self, addr):
        return is_code(addr, self.etext or 0x03000000)

    def where(self, name):
        return self.lines.get(name) or self.lines.get(name.split(".")[0])

    def describe(self, addr):
        """function+offset (file:line), or why the address is no code; for a non-code address whose low 16 bits are a
        function's start, that function is named (a vector or pointer with its upper bits wrong)"""
        if not addr:
            return "0"
        hit = self.at(addr)
        if hit:
            name, off = hit
            loc = self.where(name)
            return f"{name}+{off:#x}" + (f" ({loc})" if loc else "")
        why = ("past the XIP window (0x02000000..0x023FFFFF)" if 0x02400000 <= addr < 0x03000000 else
               "XIP, past the code" if addr >> 24 == 2 else "RAM" if addr >> 24 == 1 else "unmapped")
        out = f"no code: {why}"
        like = [(a, n) for a, _, n in self.syms if (a & 0xFFFF) == (addr & 0xFFFE)]
        if like:
            a, n = like[0]
            out += f"; its low 16 bits are {n} ({a:#x}): that address with the upper bits wrong?"
        return out


def is_code(addr, etext):
    return XIP_LO <= addr < etext or RAM_CODE[0] <= addr < RAM_CODE[1]


# ------------------------------------------------------------- source lines ---
DEF_C = re.compile(r"^(?!\s)(?!return\b|if\b|else\b|while\b|for\b|switch\b|case\b|typedef\b|#)"
                   r"[A-Za-z_][\w\s\*,()]*?\b([A-Za-z_]\w*)\s*\([^;{}]*\)?\s*(\{.*)?$")
DEF_S = re.compile(r"^([A-Za-z_]\w*):|^\s*FM1_ISR\s+([A-Za-z_]\w*)\s*,")


def source_lines(root, names=None):
    """{function: 'path:line'} for function definitions under root/firmware (C at line starts, assembler labels); the
    first definition of a name wins. names limits it to those."""
    root = Path(root)
    out = {}
    for p in sorted((root / "firmware").rglob("*")):
        if p.suffix not in (".c", ".h", ".S", ".s") or not p.is_file():
            continue
        rel = p.relative_to(root).as_posix()
        try:
            text = p.read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError:
            continue
        for k, ln in enumerate(text, 1):
            if p.suffix in (".S", ".s"):
                m = DEF_S.match(ln)
                name = m and (m[1] or m[2])
            else:
                m = DEF_C.match(ln)
                name = m and m[1]
                if m and ln.rstrip().endswith(";"):
                    name = None
            if name and name not in out and (names is None or name in names):
                out[name] = f"{rel}:{k}"
    return out


# --------------------------------------------------------------- the report ---
def bits(v, table):
    return ", ".join(t for b, t in sorted(table.items()) if v >> b & 1) or (f"{v:#x}" if v else "-")


SFC_KINDS = {1: "read", 2: "erase", 3: "program", 4: "id"}
WIFI_ROLES = {0: "OFF", 1: "JOIN", 2: "HOST", 3: "?"}
NONE32 = 0xFFFFFFFF


def _cmp_text(cmp, b1, e1, b2, e2):
    n, i1, i2, flags = cmp & 0xFF, cmp >> 8 & 0xFF, cmp >> 16 & 0xFF, cmp >> 24
    if not flags & 1:
        return "no shadow (taken at the first main-loop pass)"
    out = "every entry equals the shadow" if not n else (
        f"{n} entr{'y' if n == 1 else 'ies'} unlike the shadow: VEC[{i1}] {b1:#010x}, attached {e1:#010x}" +
        (f"; VEC[{i2}] {b2:#010x}, attached {e2:#010x}" if n > 1 else ""))
    return out + ("" if flags & 2 else " (the shadow itself is damaged)")


def vec_lines(rec):
    """the vector-fault record (vecfault-diag builds: linkdiag 'V', vd_*) as text lines; [] for builds without it"""
    if "vd_count" not in rec:
        return []
    out = []
    if not rec["vd_count"] or rec["vd_count"] != rec.get("cpu_count"):
        out.append("vector fault: no vector-fault record for this exception (none yet, or the pool top was not kept)")
    else:
        r = rec
        out.append(f"vector fault: VEC[63] = {r['vd_vec63']:#010x} at the fault; " +
                   _cmp_text(r["vd_cmp"], r["vd_bad1"], r["vd_exp1"], r["vd_bad2"], r["vd_exp2"]))
        sfc, us = r["vd_sfc"], r["vd_sfc_us"]
        out.append("  " + ("no SFC-off window since boot" if not sfc >> 8 else "no SFC-off window in the last 170 s" if us == NONE32
                           else f"SFC-off window ({SFC_KINDS.get(sfc & 0xFF, sfc & 0xFF)}, #{sfc >> 8}) ended {us} us before") +
                   "; " + ("no erase/program since boot" if r["vd_wr_ms"] == NONE32 else
                           f"last erase/program {r['vd_wr_ms']} ms before"))
        rad = r["vd_radio"]
        out.append(f"  radio: Wi-Fi {WIFI_ROLES[rad & 3]} link {'up' if rad >> 2 & 1 else 'down'}, headphone stream "
                   f"{'on' if rad >> 8 & 1 else 'off'}{', media channel open' if rad >> 9 & 1 else ''}")
        a = r["vd_attach"]
        out.append("  runtime attaches: " + ("none" if not a & 0xFF else
                   f"{a & 0xFF}, last VEC[{a >> 8 & 0xFF}] {r['vd_attach_ms']} ms before (icfg {a >> 16:#x})"))
        out.append(f"  bus: CACHE_CON {r['vd_cache_con']:#x} SFC_CON {r['vd_sfc_con']:#x} AXI inv rd/wr id "
                   f"{r['vd_axi_rd_inv']:#x}/{r['vd_axi_wr_inv']:#x} write-limit errors C0 {r['vd_c0_wr_err']} PRP "
                   f"{r['vd_prp_wr_err']} (id {r['vd_prp_wr_id']:#x}) ICFG7 {r['vd_icfg63']:#010x}")
    if "vd_live_cmp" in rec:
        out.append(f"  now: VEC[63] {rec['vd_live_vec63']:#010x}, " + _cmp_text(rec["vd_live_cmp"], 0, 0, 0, 0).split(":")[0] +
                   f", SFC-off windows since boot {rec['vd_live_sfc_n']}")
    return out


def report(rec, syms=None, elf_note=""):
    """the text lines for one reset record (linkdiag decode's 'reset' dict)"""
    d = lambda a: syms.describe(a) if syms else f"{a:#x}"        # noqa: E731
    p33 = rec.get("rst_p33", 0)
    why = ", ".join(n for i, n in ((0, "power-on"), (2, "WATCHDOG"), (6, "soft")) if p33 >> i & 1) or "-"
    out = [f"reset: {why} (P33 {p33:#04x}, RST_SRC {rec.get('rst_src', 0):#x}), boots {rec.get('boots')}",
           f"breadcrumbs: stage {rec.get('prev_stage')} page {rec.get('prev_page')} home {rec.get('prev_home')} "
           f"frames {rec.get('prev_frames')}"]
    if elf_note:
        out.append(f"elf: {elf_note}")
    if rec.get("wdt_boot"):
        out.append(f"watchdog: boot {rec['wdt_boot']} op {rec.get('wdt_op')} task {rec.get('wdt_task')} "
                   f"pc {rec['wdt_pc']:#x} = {d(rec['wdt_pc'])}")
    if rec.get("bt_fault", 0) & 0xFF:
        out.append(f"BT library fault {rec['bt_fault'] & 0xFF}: pc {rec['bt_fault_pc']:#x} = {d(rec['bt_fault_pc'])}")
    if rec.get("cpu_count"):
        out.append(f"CPU exception #{rec['cpu_count']} vec {rec.get('cpu_vec')} at {rec.get('cpu_uptime_ms')} ms "
                   f"(TIMER4 time: wraps every 178.96 s); dbg {rec.get('cpu_dbg', 0):#x} "
                   f"[{bits(rec.get('cpu_dbg', 0), DBG_BITS)}] emu {rec.get('cpu_emu', 0):#x} "
                   f"[{bits(rec.get('cpu_emu', 0), EMU_BITS)}] sp {rec.get('cpu_sp', 0):#x}")
        out.append(f"  pc   {rec['cpu_pc']:#010x} = {d(rec['cpu_pc'])}")
        out.append(f"  rets {rec['cpu_rets']:#010x} = {d(rec['cpu_rets'])}")
        for i in range(4):
            a = rec.get(f"cpu_etm{i}")
            if a is not None:
                out.append(f"  trace{i} {a:#010x} = {d(a & ~1)}" + (" (bit 0 set)" if a & 1 else "")
                           + ("  (newest)" if i == 0 else ""))
        if "vec_bad" in rec:
            out.append("  vector table at the fault: " + ("every entry 0x02xxxxxx or 0x01C0xxxx (lcd.c's scan: the top "
                                                          "bits only)" if not rec["vec_bad"] else
                       f"{rec['vec_bad']} bad, first VEC[{rec['vec_first'] - 1}] = {rec['vec_val']:#010x}"))
        out += ["  " + ln for ln in vec_lines(rec)]
    else:
        out.append("CPU exception: none recorded")
    return out


# ------------------------------------------------------------ finding the ELF ---
def packages_dir(arg=None):
    return Path(arg or os.environ.get("WZ_PKG_DIR") or Path.home() / "fm1-backups" / "packages")


def find_elf(pkgdir, version, diag=True, flash_id=None):
    """(elf path or None, how it was chosen)"""
    pkgdir = Path(pkgdir)
    side = {}
    for j in pkgdir.glob("*.json"):
        if j.name.endswith(".lines.json"):
            continue
        try:
            side[j] = json.loads(j.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
    log = pkgdir / "installed.jsonl"
    if flash_id and log.exists():
        last = None
        for ln in log.read_text(encoding="utf-8").splitlines():
            try:
                r = json.loads(ln)
            except ValueError:
                continue
            if str(r.get("flash_id", "")).upper() == flash_id.upper():
                last = r
        if last:
            for j, r in side.items():
                if r.get("sha256") == last.get("sha256") and j.with_suffix(".elf").exists():
                    return j.with_suffix(".elf"), f"installed package {last.get('package')} (sha256 {last['sha256'][:12]})"
    cand = [j for j, r in side.items() if r.get("fw_version") and version and version.startswith(r["fw_version"])
            and bool(r.get("link_diag")) == diag and j.with_suffix(".elf").exists()]
    if not cand:
        return None, f"no ELF for firmware {version!r} ({'diagnostics' if diag else 'release'}) in {pkgdir}"
    cand.sort(key=lambda j: j.stat().st_mtime, reverse=True)
    if len(cand) == 1:
        return cand[0].with_suffix(".elf"), f"{cand[0].stem} (by firmware version)"
    return cand[0].with_suffix(".elf"), (f"{cand[0].stem}: newest of {len(cand)} with firmware {version!r} "
                                         f"(by version only; --elf to choose: " + ", ".join(j.stem for j in cand[1:]) + ")")


# ------------------------------------------------------------------- units ---
ED_INFO = bytes([0xF0, 0x7D, 0x48, 0x54, 0x01, 0x01, 0xF7])     # editor INFO, sequence 1


def info_firmware(sysex):
    """the firmware string of an editor INFO reply (F0 7D 48 54 01 seq rc magic\\0 firmware\\0 ...), else None"""
    s = bytes(sysex)
    if len(s) < 9 or s[:5] != ED_INFO[:5] or s[-1] != 0xF7 or s[6] != 0:
        return None
    parts = s[7:-1].split(b"\0")
    return parts[1].decode("ascii", "replace") if len(parts) > 2 else None


class Unit:
    """what fm1_crash knows of a connected unit"""

    def __init__(self, text, flash_id, firmware=None, port=""):
        self.text, self.flash_id, self.firmware, self.port = text, flash_id, firmware, port


def ask_unit(midi, f, timeout=0.8):
    """(firmware string or None, reset record or None) of one Found (fm1_ident.discover)"""
    import threading
    import linkdiag as LD
    got, cv = {}, threading.Condition()

    def sink(sysex):
        fw = info_firmware(sysex)
        body = None if fw else LD.answer(sysex)
        with cv:
            if fw:
                got["fw"] = fw
            elif body is not None:
                got["diag"] = body
            cv.notify_all()
    h = midi.open(f.in_index, f.out_index, sink)
    try:
        for key, frame in (("fw", ED_INFO), ("diag", LD.query())):
            for _ in range(3):
                midi.send(h, frame)
                with cv:
                    if cv.wait_for(lambda: key in got, timeout):
                        break
    finally:
        midi.close(h)
    rec = LD.decode(got["diag"]).get("reset") if "diag" in got else None
    return got.get("fw"), rec


def read_units(flash_id=None, backend="auto", timeout=0.8, log=lambda m: None):
    """[(Unit, reset record or None)] of the connected units (only the one with flash_id when given)"""
    import fm1_ident as ID
    import linkdiag as LD
    midi = LD.backend(backend)
    found = ID.discover(midi, log=log)
    if flash_id:
        found = [f for f in found if (f.identity.flash_id or "").upper() == flash_id.upper()]
    out = []
    for f in found:
        fw, rec = ask_unit(midi, f, timeout)
        out.append((Unit(f.identity.text, f.identity.flash_id, fw, f.in_name), rec))
    return out


def records_from_file(path):
    """the reset records in a saved linkdiag / hwtest JSON-lines file: [(port, record)] (each distinct one once)"""
    out, seen = [], set()
    for ln in Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        try:
            r = json.loads(ln)
        except ValueError:
            continue
        d = r.get("decoded", r) if isinstance(r, dict) else {}
        rec = d.get("reset") if isinstance(d, dict) else None
        if isinstance(rec, dict):
            key = json.dumps(rec, sort_keys=True)
            if key not in seen:
                seen.add(key)
                out.append((r.get("port") or r.get("unit") or "?", rec))
    return out


def crash_text(unit, rec, elf=None, pkgdir=None, src=None):
    """the symbolized record of one unit as text lines (hwtest calls this). unit: Unit (firmware: the INFO string)"""
    name = f"{unit.text} flash {unit.flash_id} firmware {unit.firmware}" if unit is not None else "unit"
    if rec is None:
        return [f"{name}: no diagnostics answer (not a WZ_LINK_DIAG build, or busy)"]
    note = str(elf) if elf else ""
    if elf is None and unit is not None:
        elf, note = find_elf(packages_dir(pkgdir), unit.firmware, True, unit.flash_id)
    syms = None
    if elf:
        syms = Symbols.load(elf)
        if src and not syms.lines:
            syms.lines = source_lines(src)
    return [f"{name}:"] + ["  " + ln for ln in report(rec, syms, note)]


def crash_line(unit, rec, **kw):
    """the record in one line (a FAIL line): reset cause, breadcrumbs, pc and rets symbolized"""
    t = crash_text(unit, rec, **kw)
    keep = [x.strip() for x in t[1:] if x.strip().startswith(("reset:", "breadcrumbs:", "CPU exception", "pc ", "rets ",
                                                              "watchdog:", "BT library"))]
    return " | ".join(keep) if keep else t[0]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--flash-id", help="the unit's JEDEC flash id (6 hex digits); default every unit")
    ap.add_argument("--elf", help="symbolize with this ELF (default: looked up in the packages folder)")
    ap.add_argument("--packages", help="packages folder (default $WZ_PKG_DIR or ~/fm1-backups/packages)")
    ap.add_argument("--record", help="read the record(s) from a saved linkdiag / hwtest JSON-lines file, not a unit")
    ap.add_argument("--src", help="repo checkout for file:line when the ELF has no .lines.json next to it")
    ap.add_argument("--backend", choices=("auto", "rtmidi", "winmm"), default="auto")
    a = ap.parse_args(argv)
    if a.record:
        recs = records_from_file(a.record)
        if not recs:
            print(f"no reset record in {a.record}")
            return 1
        syms = None
        if a.elf:
            syms = Symbols.load(a.elf)
            if a.src and not syms.lines:
                syms.lines = source_lines(a.src)
        for port, rec in recs:
            print(f"{port}:")
            for ln in report(rec, syms, a.elf or "none given (--elf): addresses unsymbolized"):
                print("  " + ln)
        return 0
    units = read_units(a.flash_id, a.backend)
    if not units:
        print("no FM-1 answered" + (f" with flash id {a.flash_id}" if a.flash_id else ""))
        return 1
    for unit, rec in units:
        for ln in crash_text(unit, rec, elf=a.elf, pkgdir=a.packages, src=a.src):
            print(ln)
    return 0


if __name__ == "__main__":
    sys.exit(main())

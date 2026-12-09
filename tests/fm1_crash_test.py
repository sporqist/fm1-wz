#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""tools/fm1_crash.py without units: a fixture ELF written here, a fake reset record (the shape linkdiag decodes, the
values of unit B's exception of 2026-12-09), the ELF lookup in a packages folder, source lines, the INFO reply, and
tools/wz_store.py storing a build next to its ELF."""
import json
import os
import struct
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import fm1_crash as C  # noqa: E402

FAILS = []


def check(name, ok, got=None):
    print(("PASS " if ok else "FAIL ") + name + ("" if ok else f": {got!r}"))
    if not ok:
        FAILS.append(name)


def fixture_elf(syms):
    """a little-endian ELF32 with .text, .symtab, .strtab and .shstrtab; syms: [(name, value, size, type)]"""
    shstr = b"\0.text\0.symtab\0.strtab\0.shstrtab\0"
    strtab, symtab = b"\0", b"\0" * 16
    for name, value, size, typ in syms:
        symtab += struct.pack("<IIIBBH", len(strtab), value, size, typ, 0, 1)
        strtab += name.encode() + b"\0"
    text = b"\0" * 16
    body = text + symtab + strtab + shstr
    off_text, off_sym = 52, 52 + len(text)
    off_str, off_shs = off_sym + len(symtab), off_sym + len(symtab) + len(strtab)
    shoff = 52 + len(body)
    shoff += -shoff % 4
    hdr = b"\x7fELF\x01\x01\x01" + b"\0" * 9 + struct.pack("<HHIIIIIHHHHHH", 2, 0, 1, 0x2000120, 0, shoff, 0, 52, 0, 0,
                                                           40, 5, 4)
    sec = [(0,) * 10,
           (1, 1, 6, 0x2000120, off_text, len(text), 0, 0, 2, 0),
           (7, 2, 0, 0, off_sym, len(symtab), 3, 1, 4, 16),
           (15, 3, 0, 0, off_str, len(strtab), 0, 0, 1, 0),
           (23, 3, 0, 0, off_shs, len(shstr), 0, 0, 1, 0)]
    blob = hdr + body + b"\0" * (shoff - 52 - len(body))
    return blob + b"".join(struct.pack("<10I", *s) for s in sec)


SYMS = [("_etext", 0x208A96C, 0, 0), ("isr_timer5", 0x200046E, 16, 2), ("proj_hash", 0x20254F2, 0x28, 2),
        (".Ltmp24001", 0x2025500, 0, 0), ("edb_rec_ver", 0x2039256, 0x5A, 2), ("edb_fmt", 0x20392B0, 0x40, 2),
        ("rt_copy", 0x1C00010, 8, 2), ("proj_slot", 0x1C7C0FC, 0x3C00, 1)]
LINES = {"proj_hash": "firmware/src/project.c:205", "edb_rec_ver": "firmware/src/editor_backup.c:65",
         "isr_timer5": "firmware/hal/fm1_isr.S:19"}
# unit B, 2026-12-09 ~16:59 (diag build of 754a252): a soft reset after a PC-limit exception at stage 9
REC = {"rst_p33": 0x40, "rst_src": 1, "boots": 3, "prev_stage": 9, "prev_page": 37, "prev_home": 0,
       "prev_frames": 76189, "wdt_boot": 0, "wdt_op": 0x939B0F8D, "wdt_task": 0, "wdt_pc": 0xC7FC3BEF, "wdt_frame": 0,
       "wdt_con": 12, "bt_fault": 0x20F5400, "bt_fault_pc": 0x6C59BE60, "bt_heap_fault": 0, "bt_heap_now": 0x668,
       "cpu_count": 1, "cpu_vec": 1, "cpu_pc": 0x2400470, "cpu_rets": 0x20392A2, "cpu_emu": 0, "cpu_dbg": 0x1000,
       "cpu_sp": 0x1C7BFFC, "cpu_uptime_ms": 57309, "cpu_etm0": 0x240046F, "cpu_etm1": 0x2025504,
       "cpu_etm2": 0x20254F2, "cpu_etm3": 0x203927E, "cpu_psr_icfg": 0x20290, "vec_bad": 0, "vec_first": 0,
       "vec_val": 0, "vec_prev": 0, "vec_next": 0, "vec_count": 1}


def main():
    elf = fixture_elf(SYMS)
    s = C.Symbols(elf, LINES)
    check("symbols: _etext read, local labels and data left out", s.etext == 0x208A96C and
          [n for _, _, n in s.syms] == ["rt_copy", "isr_timer5", "proj_hash", "edb_rec_ver", "edb_fmt"],
          [n for _, _, n in s.syms])
    check("rets -> function+offset (file:line)",
          s.describe(0x20392A2) == "edb_rec_ver+0x4c (firmware/src/editor_backup.c:65)", s.describe(0x20392A2))
    check("inside a loop", s.describe(0x2025504) == "proj_hash+0x12 (firmware/src/project.c:205)", s.describe(0x2025504))
    check("RAM code", s.describe(0x1C00014).startswith("rt_copy+0x4"), s.describe(0x1C00014))
    d = s.describe(0x240046E)
    check("past the XIP window, the function its low 16 bits name", "past the XIP window" in d and "isr_timer5" in d, d)
    check("past the code", "XIP, past the code" in s.describe(0x2100000), s.describe(0x2100000))
    check("zero page", s.describe(0x46E).startswith("no code: unmapped") and "isr_timer5" in s.describe(0x46E),
          s.describe(0x46E))

    rep = C.report(REC, s, "fixture")
    txt = "\n".join(rep)
    check("report: cause, breadcrumbs, exception kind",
          "reset: soft (P33 0x40" in txt and "breadcrumbs: stage 9 page 37 home 0 frames 76189" in txt and
          "PC limit" in txt, txt)
    check("report: rets and the whole trace symbolized",
          "rets 0x020392a2 = edb_rec_ver+0x4c" in txt and "trace1 0x02025504 = proj_hash+0x12" in txt and
          "trace3 0x0203927e = edb_rec_ver+0x28" in txt and "trace0 0x0240046f" in txt and "(bit 0 set)" in txt, txt)
    check("report: no watchdog / BT lines when none was recorded", "watchdog:" not in txt and "BT library" not in txt, txt)
    rec2 = dict(REC, wdt_boot=2, wdt_pc=0x2025506, bt_fault=0x0101, bt_fault_pc=0x2039260, cpu_count=0)
    txt2 = "\n".join(C.report(rec2, s))
    check("report: watchdog pc and BT fault pc symbolized",
          "pc 0x2025506 = proj_hash+0x14" in txt2 and "pc 0x2039260 = edb_rec_ver+0xa" in txt2 and
          "CPU exception: none recorded" in txt2, txt2)
    check("report without an ELF: raw addresses", "rets 0x020392a2 = 0x20392a2" in "\n".join(C.report(REC)), "")

    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        for k, (name, diag, sha) in enumerate((("WZ-1.4.0-pre-a-1111111-diag", True, "aa" * 32),
                                               ("WZ-1.4.0-pre-b-2222222-diag", True, "bb" * 32),
                                               ("WZ-1.4.0-pre-b-2222222", False, "cc" * 32))):
            (t / f"{name}.elf").write_bytes(elf)
            (t / f"{name}.lines.json").write_text(json.dumps(LINES))
            (t / f"{name}.json").write_text(json.dumps({"fw_version": "1.4.0-pre", "link_diag": diag, "sha256": sha}))
            os.utime(t / f"{name}.json", (time.time() - 100 + k, time.time() - 100 + k))
        e, how = C.find_elf(t, "1.4.0-pre-WZ1.0-RC1", True, "B36014")
        check("by version: the newest diagnostics build, the others named",
              e.name == "WZ-1.4.0-pre-b-2222222-diag.elf" and "newest of 2" in how and "1111111" in how, (e, how))
        (t / "installed.jsonl").write_text(
            json.dumps({"flash_id": "b36014", "package": "WZ-1.4.0-pre-a-1111111-diag.fwsc", "sha256": "aa" * 32}) + "\n"
            + json.dumps({"flash_id": "856014", "package": "x", "sha256": "bb" * 32}) + "\n")
        e, how = C.find_elf(t, "1.4.0-pre-WZ1.0-RC1", True, "B36014")
        check("by the unit's install record: the package hash", e.name == "WZ-1.4.0-pre-a-1111111-diag.elf" and
              "installed package" in how, (e, how))
        e, how = C.find_elf(t, "1.3.0-WZ1.0-RC1", True, None)
        check("no ELF for another version", e is None and "no ELF" in how, (e, how))
        u = C.Unit("FM-1_914", "B36014", "1.4.0-pre-WZ1.0-RC1")
        out = C.crash_text(u, REC, pkgdir=t)
        check("crash_text: looked up and symbolized", any("edb_rec_ver+0x4c" in x for x in out) and
              any("installed package" in x for x in out), out)
        one = C.crash_line(u, REC, pkgdir=t)
        check("crash_line: one line with cause, pc and rets", "reset: soft" in one and "rets 0x020392a2 = edb_rec_ver"
              in one and "\n" not in one, one)
        check("crash_text: no answer", "no diagnostics answer" in C.crash_text(u, None)[0], "")

        (t / "rec.jsonl").write_text(json.dumps({"port": "4 - WZ FM-1 1", "decoded": {"reset": REC}}) + "\n" +
                                     json.dumps({"port": "4 - WZ FM-1 2", "decoded": {"reset": REC}}) + "\nnot json\n")
        recs = C.records_from_file(t / "rec.jsonl")
        check("saved records: each distinct one once", len(recs) == 1 and recs[0][0] == "4 - WZ FM-1 1", recs)

        src = t / "firmware" / "src"
        src.mkdir(parents=True)
        (src / "a.c").write_text("static uint32_t proj_hash(const void *p, uint32_t n);\n"
                                 "static uint32_t proj_hash(const void *p, uint32_t n)   /* FNV-1a */\n{\n"
                                 "    return helper(p);\n}\nvoid two(int a,\n         int b)\n{\n}\n")
        (src / "b.S").write_text("\tFM1_ISR isr_timer5, fm1_timer5_irq\nfm1_fatal_common:\n\trti\n")
        ln = C.source_lines(t)
        check("source lines: definitions, not prototypes or calls",
              ln.get("proj_hash") == "firmware/src/a.c:2" and ln.get("two") == "firmware/src/a.c:6" and
              "helper" not in ln and ln.get("isr_timer5") == "firmware/src/b.S:1" and
              ln.get("fm1_fatal_common") == "firmware/src/b.S:2", ln)

    import hashlib
    import wz_store
    with tempfile.TemporaryDirectory() as t:
        b, dest = Path(t) / "build", Path(t) / "packages"
        b.mkdir()
        pkg = b"FWSC" * 100
        (b / "Wanderzirkus-FM1-WZ1.0-RC1.fwsc").write_bytes(pkg)
        (b / "fit.elf").write_bytes(elf)
        (b / "fit.map").write_text("map\n")
        rep = {"package": "Wanderzirkus-FM1-WZ1.0-RC1.fwsc", "sha256": hashlib.sha256(pkg).hexdigest(),
               "source_commit": "754a252124b1fde922f15bacc82c21a0c11aa473", "source_dirty": False,
               "fw_version": "1.4.0-pre", "link_diag": True}
        (b / "build-report.json").write_text(json.dumps(rep))
        name, sha = wz_store.store(b, dest, "crashfix")
        files = sorted(p.name for p in dest.iterdir())
        check("store: named, with sha256, ELF, map, report and lines",
              name == "WZ-1.4.0-pre-crashfix-754a252-diag" and files == [name + s for s in (
                  ".elf", ".fwsc", ".fwsc.sha256", ".json", ".lines.json", ".map")], files)
        check("store: sha256 file in sha256sum form", (dest / f"{name}.fwsc.sha256").read_text() ==
              f"{rep['sha256']} *{name}.fwsc\n", "")
        lines = json.loads((dest / f"{name}.lines.json").read_text())
        check("store: the repo's definitions of the ELF's functions",
              lines.get("edb_rec_ver", "").startswith("firmware/src/editor_backup.c:"), lines)
        e, how = C.find_elf(dest, "1.4.0-pre-WZ1.0-RC1", True)
        check("store -> find_elf", e == dest / f"{name}.elf", (e, how))
        try:
            wz_store.store(b, dest, "crashfix")
            check("store: never overwrites", False, "stored twice")
        except SystemExit:
            check("store: never overwrites", True)
        (b / "build-report.json").write_text(json.dumps(dict(rep, source_dirty=True)))
        try:
            wz_store.store(b, Path(t) / "other", "crashfix")
            check("store: a build of a tree with changes is refused", False, "stored")
        except SystemExit:
            check("store: a build of a tree with changes is refused", True)

    reply = bytes([0xF0, 0x7D, 0x48, 0x54, 0x01, 0x01, 0x00]) + b"HORTATOR\0" + b"1.4.0-pre-WZ1.0-RC1\0" + b"\x01\x03\xF7"
    check("INFO reply: the firmware string", C.info_firmware(reply) == "1.4.0-pre-WZ1.0-RC1", C.info_firmware(reply))
    check("INFO: an error reply or another frame is none", C.info_firmware(reply[:6] + b"\x02\x00\xF7") is None and
          C.info_firmware(b"\xF0\x00\xF7") is None, "")
    print(f"fm1_crash: {'ALL PASSED' if not FAILS else str(len(FAILS)) + ' FAILED'}")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())

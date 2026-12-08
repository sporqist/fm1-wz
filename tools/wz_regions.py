#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Headroom of every memory region of a linked Wanderzirkus build, from its linker script and map.

  wz_regions.py BUILD_DIR [BUILD_DIR ...]      one table per build (build/headphone-session-<edition>[-llvm])

Regions (fit.ld MEMORY): XIP flash (the application image), RAM code (.ram_text plus the NOLOAD .ram_bss in the
same 0x6000 bytes), static RAM (.data + .bss in RAM), the pool, and the no-init area. The BLE RAM gate's own limit
(build.BLE_RAM_MAX) is listed beside the region's. Read-only: it writes nothing."""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from build import BLE_RAM_MAX  # noqa: E402


def regions(folder):
    folder = Path(folder)
    ld = (folder / "fit.ld").read_text(encoding="utf-8")
    text = (folder / "fit.map").read_text(encoding="utf-8")
    mem = {m[1]: (int(m[2], 16), int(m[3].rstrip("K"), 0) * (1024 if m[3].endswith("K") else 1))
           for m in re.finditer(r"^\s*(\w+)\s*\(\w+\)\s*:\s*ORIGIN = (0x[0-9A-Fa-f]+), LENGTH = (0x[0-9A-Fa-f]+|\d+K)", ld, re.M)}
    sym = {m[2]: int(m[1], 16) for m in re.finditer(r"^\s+0x([0-9a-f]{16})\s+(\w+) = \.", text, re.M)}   # JieLi ld
    sym |= {m[2]: int(m[1], 16) for m in re.finditer(r"^\s*([0-9a-f]+)\s+[0-9a-f]+\s+0\s+1\s+(\w+) = \.", text, re.M)}   # lld
    noinit = re.search(r"^\.noinit\s+0x[0-9a-f]+\s+0x([0-9a-f]+)", text, re.M) or         re.search(r"^\s*[0-9a-f]+\s+[0-9a-f]+\s+([0-9a-f]+)\s+\d+ \.noinit$", text, re.M)
    image = (folder / "felucca.bin").stat().st_size
    rows = []

    def row(name, used, limit, gate=None):
        rows.append((name, used, limit, limit - used, gate))

    row("app flash (XIP image)", image, mem["XIP"][1])
    rt_origin, rt_len = mem["RAMTEXT"]
    row("RAM code (.ram_text + .ram_bss)", sym["_rb_end"] - rt_origin, rt_len)
    row("  of it .ram_text", sym["_rt_end"] - rt_origin, rt_len)
    ram_origin, ram_len = mem["RAM"]
    row("static RAM (.data + .bss)", sym["_bss_end"] - ram_origin, ram_len, BLE_RAM_MAX)
    pool_origin, pool_len = mem["POOL"]
    row("pool", sym["_pool_end"] - pool_origin, pool_len)
    row("no-init", int(noinit[1], 16), mem["NOINIT"][1])
    return rows


def main():
    for folder in sys.argv[1:] or ["build/headphone-session-wz1.0-rc1"]:
        print(folder)
        for name, used, limit, spare, gate in regions(folder):
            extra = f"  (BLE RAM gate {gate}: {gate - used} B left)" if gate else ""
            print(f"  {name:36} {used:7} of {limit:7}  {spare:6} B spare{extra}")


if __name__ == "__main__":
    main()

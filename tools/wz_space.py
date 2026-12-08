# SPDX-License-Identifier: GPL-3.0-only
"""Generate the standalone linker and ELF explorer for a WZ build."""
import argparse
import bisect
from collections import Counter
import html
import json
from pathlib import Path
import re
import subprocess

from build import BLE_RAM_MAX, POOL_RESERVE

HEX = r"(0x[0-9a-fA-F]+)"


def core_sources(folder):
    """Match ELF names to unique top-level definitions inside the firmware unity build."""
    root = Path(__file__).resolve().parents[1]
    matches = {}
    definition = re.compile(
        r"^(?:static\s+)?(?:inline\s+)?(?:const\s+)?(?:volatile\s+)?"
        r"(?:unsigned\s+|signed\s+|struct\s+)?[A-Za-z_]\w*\s+[* ]*"
        r"([A-Za-z_]\w*)\s*(?:\([^;{}]*?\)\s*\{|\[[^;]*?;|=)", re.M)
    for path in [*(root / "firmware/src").glob("*.[ch]"), *folder.glob("felucca_*.h")]:
        body = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(errors="replace"), flags=re.S)
        for match in definition.finditer(body):
            matches.setdefault(match[1], set()).add(path.name)
    return {key: next(iter(names)) for key, names in matches.items() if len(names) == 1}


def report(folder):
    meta = json.loads((folder / "build-report.json").read_text())
    raw = (folder / "fit.map").read_text()
    config, body = raw.split("Linker script and memory map", 1)
    regions = {name: [int(start, 16), int(size, 16)] for name, start, size
               in re.findall(r"^(\w+)\s+" + HEX + r"\s+" + HEX + r"\s+[rxw]+$", config, re.M)}
    sections = {}
    chunks = []
    section = None
    # Long input-section names wrap onto a separate line in GNU map output.
    flat = re.sub(r"^( [.]\S+)\n +(?=0x)", r"\1 ", body, flags=re.M)
    for line in flat.splitlines():
        match = re.match(r"^(\.\S+)\s+" + HEX + r"\s+" + HEX + r"(?: load address " + HEX + ")?", line)
        if match:
            section, base, size, load = match.groups()
            sections[section] = [int(base, 16), int(size, 16), int(load or base, 16)]
            continue
        match = re.match(r"^ (\.\S+|COMMON|\*fill\*)\s+" + HEX + r"\s+" + HEX + r"\s*(.*?)\s*$", line)
        if section and match and int(match[3], 16):
            name, addr, size, source = match.groups()
            obj = source.split("/")[-1] or "Linker fill"
            if obj.startswith("lto-llvm-"):
                obj = "Link-time optimized object"
            chunks.append([section, int(addr, 16), int(size, 16), name, obj])
    for pool in ("acl_tx_pool", "acl_rx_pool"):
        boundary = re.search(HEX + r"\s+" + pool + r" = \.", body)
        end = re.search(HEX + r"\s+" + pool + r"_end = \.", body)
        if boundary and end:
            lo, hi = int(boundary[1], 16), int(end[1], 16)
            for chunk in chunks:
                if chunk[3] == "*fill*" and lo <= chunk[1] < chunk[1] + chunk[2] <= hi:
                    chunk[4] = "Bluetooth " + pool.replace("_", " ").upper()
    spans = []
    for name, (base, size, _) in sections.items():
        cursor = base
        for row in sorted(c for c in chunks if c[0] == name):
            if row[1] < cursor:
                raise ValueError(f"Overlapping contributions in {name}")
            if row[1] > cursor:
                spans.append([name, cursor, row[1]-cursor, "Unassigned interval", "Linker layout"])
            spans.append(row)
            cursor = row[1] + row[2]
        if cursor > base + size:
            raise ValueError(f"Contributions exceed {name}")
        if cursor < base + size:
            spans.append([name, cursor, base+size-cursor, "Unassigned interval", "Linker layout"])
    starts = [row[1] for row in sorted(spans, key=lambda x: x[1])]
    by_address = sorted(spans, key=lambda x: x[1])
    symbols = []
    listing = subprocess.check_output(["readelf", "-sW", folder / "fit.elf"], text=True)
    for match in re.finditer(r"^\s*\d+: ([\da-f]+)\s+(0x[\da-fA-F]+|\d+)\s+(\w+)\s+\w+\s+\w+\s+\d+\s+(\S+)", listing, re.M):
        address, size, kind, name = match.groups()
        addr, size = int(address, 16), int(size, 0)
        if size:
            i = bisect.bisect_right(starts, addr) - 1
            if i >= 0:
                sect, start, length, _, owner = by_address[i]
                if addr < start + length:
                    symbols.append([sect, addr, size, name, owner, kind])
    sources = core_sources(folder)
    details = {}
    for sect, addr, size, name, obj, kind in symbols:
        if obj == "felucca.o" and name in sources and kind in ("FUNC", "OBJECT"):
            details.setdefault(sect, []).append((addr, size, sources[name]))
    attributed = []
    for sect in sections:
        candidates = sorted(details.get(sect, []))
        indices = [r[0] for r in candidates]
        for sec, addr, size, inp, owner in (r for r in spans if r[0] == sect):
            cursor = addr
            if owner == "felucca.o":
                hi = bisect.bisect_left(indices, addr + size)
                for start, n, src in candidates[bisect.bisect_left(indices, addr):hi]:
                    if start < cursor or start + n > addr + size:
                        continue
                    if start > cursor:
                        attributed.append([sec, cursor, start-cursor, inp, owner])
                    attributed.append([sec, start, n, inp, src])
                    cursor = start+n
            if cursor < addr+size:
                attributed.append([sec, cursor, addr+size-cursor, inp, owner])
    for sym in symbols:
        if sym[4] == "felucca.o":
            sym[4] = sources.get(sym[3], sym[4])
    flash = [".text", ".ram_text", ".data"]
    if sum(sections[s][1] for s in flash) != meta["firmware_bytes"]:
        raise ValueError("Packed flash contains an unaccounted interval")
    budgets = {}
    for region, (base, capacity) in regions.items():
        selected = flash if region == "XIP" else [
            key for key, (address, size, _) in sections.items()
            if size and base <= address < base + capacity]
        used = meta["firmware_bytes"] if region == "XIP" else max(
            (sections[key][0] + sections[key][1] - base for key in selected), default=0)
        reserve = {"RAM": capacity - BLE_RAM_MAX, "POOL": POOL_RESERVE}.get(region, 0)
        budgets[region] = dict(used=used, reserve=reserve, sections=selected)
    return dict(meta=meta, regions=regions, sections=sections, spans=attributed, symbols=symbols,
                budgets=budgets, gate=BLE_RAM_MAX, flash=flash), raw, listing


def overview(data):
    names = {"XIP": "Application flash", "RAM": "Static RAM", "POOL": "Buffer pool",
             "RAMTEXT": "RAM code and retained buffers", "NOINIT": "Warm-reset storage"}
    rows, panels = [], []
    for region, title in names.items():
        _, capacity = data["regions"][region]
        budget = data["budgets"][region]
        used, reserve = budget["used"], budget["reserve"]
        free = capacity - used - reserve
        rows.append(f'<tr><th><a href="#map-{region}">{title}</a></th><td>{used:,}</td>'
                    f'<td>{reserve:,}</td><td><strong>{free:,}</strong></td></tr>')
        totals = Counter()
        for section, _, size, _, owner in data["spans"]:
            if section in budget["sections"]:
                totals[owner] += size
        gap = used - sum(totals.values())
        if gap < 0:
            raise ValueError(f"Overlapping contributions in {region}")
        if gap:
            totals["Alignment between sections"] = gap
        ranked = []
        for owner, size in totals.most_common():
            ranked.append(f'<li><span>{html.escape(owner)}</span><b>{size:,} B</b>'
                          f'<meter min="0" max="{used}" value="{size}"></meter></li>')
        panels.append(f'<article id="map-{region}"><h3>{title}</h3><ol>{"".join(ranked[:5])}</ol>'
                      f'<details><summary>All {len(ranked)} components</summary><ol>{"".join(ranked)}</ol>'
                      '</details></article>')
    return ('<section class="overview"><h2>Space available</h2><div class="scroll"><table><thead><tr><th>Region</th>'
            '<th>Used B</th><th>Reserved B</th><th>Available B</th></tr></thead><tbody>'
            + "".join(rows) + '</tbody></table></div><h2>Largest components by region</h2>'
            '<div class="panels">' + "".join(panels) + '</div></section>')


def render(folder):
    data, mapping, listing = report(folder)
    template = Path(__file__).with_name("wz_space.html").read_text()
    return (template.replace("<!--OVERVIEW-->", overview(data))
            .replace("<!--PACKAGE-->", html.escape(data["meta"]["package"]))
            .replace("<!--RAW-->", html.escape(mapping))
            .replace("<!--ELF-->", html.escape(listing))
            .replace("/*DATA*/", json.dumps(data, separators=(",", ":")).replace("<", "\\u003c")))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    folder = parser.parse_args().folder
    (folder / "space.html").write_text(render(folder), encoding="utf-8")

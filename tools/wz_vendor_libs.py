#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Attribute a linked WZ build's flash, static RAM and pool to the vendor archives and WZ objects.

    python3 tools/wz_vendor_libs.py build/headphone-session-wz26 [--json out.json] [--members N]

Needs the build's fit.map and fit.elf and JIELI_TOOLCHAIN (its clang turns the SDK bitcode back into IR). The SDK
archives are LLVM bitcode, so the linker merges them into one LTO object and the map cannot name their sizes. This
reads every included member's IR, then gives each sized ELF symbol to the input that defined it: map input sections
for native objects, symbol names for the LTO object. Bytes inside the LTO object that carry no sized symbol (string
literals, merged constants, alignment) stay unattributed and are reported as such. Inlining moves code into its
caller, so an archive's figure is what its own symbols kept after LTO.
"""
import argparse
import collections
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import ble_libs

FLASH = (".text", ".ram_text", ".data")       # the load image (fm1pkg application bytes)
STATIC = (".data", ".bss")                    # the BLE RAM gate
POOL = (".pool",)
OTHER = (".ram_bss", ".noinit")
SDK_MEMBER_SOURCES = {m: Path(a).name for a, names in ble_libs.MEMBERS.items() for m in names}
IDENT = r'(?:[-\w.$]+|"[^"]+")'


def toolchain():
    return Path(os.environ.get("JIELI_TOOLCHAIN", "~/.jieli/toolchain")).expanduser() / "pi32v2/bin"


def ir_symbols(blob, scratch, clang):
    """{name: (linkage, kind)} defined by a bitcode object, and {defined function: set(referenced globals)}"""
    src, out = scratch / "m.bc", scratch / "m.ll"
    src.write_bytes(blob)
    subprocess.run([clang, "-target", "pi32v2", "-S", "-emit-llvm", "-x", "ir", src, "-o", out], check=True,
                   stderr=subprocess.DEVNULL)
    defined, refs, current, declared = {}, collections.defaultdict(set), None, set()
    for line in out.read_text(errors="replace").splitlines():
        if line.startswith("define "):
            m = re.search(r"@(" + IDENT + r")\(", line)
            current = m.group(1).strip('"')
            linkage = "local" if re.match(r"define (internal|private) ", line) else "global"
            defined[current] = (linkage, "func")
            continue
        if line.startswith("declare "):
            m = re.search(r"@(" + IDENT + r")\(", line)
            declared.add(m.group(1).strip('"'))
            continue
        if line.startswith("}"):
            current = None
            continue
        m = re.match(r"@(" + IDENT + r") = (.*)", line)
        if m:
            name, rest = m.group(1).strip('"'), m.group(2)
            if re.match(r"(external |extern_weak )", rest):
                declared.add(name)
                continue
            linkage = "local" if re.match(r"(internal|private) ", rest) else "global"
            defined[name] = (linkage, "data")
            for ref in re.findall(r"@(" + IDENT + r")", rest):
                refs[name].add(ref.strip('"'))
            continue
        if current:
            for ref in re.findall(r"@(" + IDENT + r")", line):
                refs[current].add(ref.strip('"'))
            if re.search(r"\b(fadd|fsub|fmul|fdiv|frem) (fast )?double\b|\b(sitofp|uitofp)\b.* to double|"
                         r"\bfpto[su]i double\b|\bfpext\b", line):
                refs[current].add("<double arithmetic>")
    return defined, refs, declared


def parse_map(text):
    loads = [Path(l[5:]) for l in text.splitlines() if l.startswith("LOAD ")]
    pulled = []                                   # (archive path, member, referencing file, symbol)
    head = text.split("\nAllocating common symbols")[0].split("\nDiscarded input sections")[0]
    lines = head.splitlines()[1:]
    for i, line in enumerate(lines):
        m = re.match(r"^(\S+\.a)\((.+)\)$", line)
        if m and i + 1 < len(lines):
            r = re.match(r"^\s+(\S+)(?: \(symbol from plugin\))? \((.+)\)$", lines[i + 1])
            if r:
                pulled.append((m.group(1), m.group(2), r.group(1), r.group(2)))
    body = text.split("Linker script and memory map", 1)[1]
    intervals, pending, out_section = [], None, None
    for line in body.splitlines():
        top = re.match(r"^(\.\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)", line)
        if top:
            out_section = top.group(1)
            continue
        if re.match(r"^ (\.\S+|COMMON)\s*$", line):
            pending = line.strip()
            continue
        m = re.match(r"^ (\.\S+|COMMON)?\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$", line)
        if m and (m.group(1) or pending):
            size = int(m.group(3), 16)
            if size:
                intervals.append((int(m.group(2), 16), size, m.group(4).replace(" (symbol from plugin)", ""),
                                  out_section))
            pending = None
        elif not line.startswith("                0x"):
            pending = None
    return loads, pulled, intervals


def elf_sections(elf):
    out = {}
    for m in re.finditer(r"\[\s*(\d+)\]\s+(\.\S+)\s+(PROGBITS|NOBITS)\s+(\w+)\s+\w+\s+(\w+)",
                         subprocess.check_output(["readelf", "-SW", elf], text=True)):
        out[int(m.group(1))] = (m.group(2), int(m.group(4), 16), int(m.group(5), 16))
    return out


def elf_symbols(elf):
    syms = []
    for line in subprocess.check_output(["readelf", "-sW", elf], text=True,
                                        env={**os.environ, "LC_ALL": "C"}).splitlines():
        c = line.split()
        if len(c) == 8 and c[3] in ("FUNC", "OBJECT") and c[6].isdigit() and int(c[2], 0):
            syms.append((int(c[1], 16), int(c[2], 0), c[7], int(c[6])))
    return syms


def native_refs(obj):
    """{function: set(symbols)} from a native object's relocations (-ffunction-sections names the function)"""
    refs = collections.defaultdict(set)
    current = None
    for line in subprocess.check_output(["readelf", "-rW", obj], text=True,
                                        env={**os.environ, "LC_ALL": "C"}).splitlines():
        m = re.match(r"Relocation section '\.rela?(\.text\.|\.ram_text\.|\.text|\.data\.|\.rodata\.)?(\S*)'", line)
        if m:
            current = m.group(2) or Path(obj).name
            continue
        # offset info type(unrecognized for pi32v2 in GNU readelf) value name + addend
        m = re.match(r"^\s*[0-9a-f]{8}\s+[0-9a-f]{8}\s+.*?\s[0-9a-f]{8}\s+(\S+)\s+[+-]", line)
        if current and m and not m.group(1).startswith("."):
            refs[current].add(m.group(1))
    return refs


def native_defined(obj):
    out = {}
    for line in subprocess.check_output(["readelf", "-sW", obj], text=True,
                                        env={**os.environ, "LC_ALL": "C"}).splitlines():
        c = line.split()
        if len(c) == 8 and c[3] in ("FUNC", "OBJECT") and c[6] != "UND":
            out[c[7]] = ("global" if c[4] in ("GLOBAL", "WEAK") else "local", "func" if c[3] == "FUNC" else "data")
    return out


def owner_label(path, member=None):
    p = Path(path)
    if p.suffix == ".a":
        return p.name
    if p.name in SDK_MEMBER_SOURCES:
        return SDK_MEMBER_SOURCES[p.name]
    return "WZ " + p.name


def analyse(build_dir, top=12):
    build_dir = Path(build_dir)
    text = (build_dir / "fit.map").read_text()
    loads, pulled, intervals = parse_map(text)
    clang = toolchain() / "clang"
    defs = {}                                     # name -> list of owner labels (LTO bitcode definitions)
    member_of = {}                                # (owner, name) -> member
    refs_by_owner = collections.defaultdict(lambda: collections.defaultdict(set))
    globals_by_owner = collections.defaultdict(set)
    natives = {}
    with tempfile.TemporaryDirectory() as folder:
        scratch = Path(folder)
        members_needed = collections.defaultdict(set)
        for archive, member, _, _ in pulled:
            members_needed[archive].add(member)
        for archive, names in members_needed.items():
            found = ble_libs.ar_members(Path(archive))
            label = Path(archive).name
            for name in sorted(names):
                blob = found[name]
                if not blob.startswith(b"BC"):
                    continue                      # native (compiler-rt): the map names its sections
                d, r, _ = ir_symbols(blob, scratch, clang)
                for sym, (linkage, _kind) in d.items():
                    defs.setdefault(sym, []).append(label)
                    member_of[(label, sym)] = name
                    if linkage == "global":
                        globals_by_owner[label].add(sym)
                for f, s in r.items():
                    refs_by_owner[label][f] |= s
        for path in loads:
            if re.fullmatch(r"lto-llvm-[\w-]+\.o", path.name) or path.suffix == ".a" or not path.is_file():
                continue
            label = owner_label(path)
            blob = path.read_bytes()
            if blob.startswith(b"BC"):
                d, r, _ = ir_symbols(blob, scratch, clang)
                for sym, (linkage, _kind) in d.items():
                    defs.setdefault(sym, []).append(label)
                    member_of[(label, sym)] = path.name
                    if linkage == "global":
                        globals_by_owner[label].add(sym)
                for f, s in r.items():
                    refs_by_owner[label][f] |= s
            else:
                natives[label] = path
                for sym, (linkage, _kind) in native_defined(path).items():
                    member_of[(label, sym)] = path.name
                    if linkage == "global":
                        globals_by_owner[label].add(sym)
                for f, s in native_refs(path).items():
                    refs_by_owner[label][f] |= s
    sections = elf_sections(build_dir / "fit.elf")
    symbols = elf_symbols(build_dir / "fit.elf")
    import bisect

    usage = collections.defaultdict(lambda: collections.Counter())          # owner -> section -> bytes
    by_member = collections.defaultdict(lambda: collections.Counter())      # (owner, member) -> section -> bytes
    biggest = collections.defaultdict(list)
    by_addr = sorted({(a, s, n) for a, s, n, ndx in symbols if ndx in sections}, key=lambda t: (t[0], -t[1]))
    addrs = [t[0] for t in by_addr]

    def lto_owner(name):
        base = re.sub(r"(\.llvm)?\.\d+$", "", name)
        owners = sorted(set(defs.get(name) or defs.get(base) or []))
        if len(owners) == 1:
            owner = owners[0]
        else:
            owner = "ambiguous" if owners else "unattributed LTO"
        return owner, member_of.get((owner, name)) or member_of.get((owner, base)) or "?"

    # Every placed input section is counted exactly once. A native input belongs to its file. Inside the LTO object a
    # sized symbol owns its bytes plus up to 16 bytes of following padding; anything else stays unattributed.
    placed = collections.Counter()
    for start, size, src, out_section in intervals:
        end = start + size
        placed[out_section] += size
        if not re.search(r"lto-llvm-[\w-]+\.o$", src):
            m = re.match(r"^(\S+\.a)\((.+)\)$", src)
            owner, member = (Path(m.group(1)).name, m.group(2)) if m else (owner_label(src), Path(src).name)
            usage[owner][out_section] += size
            by_member[(owner, member)][out_section] += size
            k = bisect.bisect_left(addrs, start)
            while k < len(by_addr) and by_addr[k][0] < end:
                biggest[owner].append((by_addr[k][1], by_addr[k][2], out_section))
                k += 1
            continue
        k = bisect.bisect_left(addrs, start)
        cursor = start
        while k < len(by_addr) and by_addr[k][0] < end:
            addr, ssize, name = by_addr[k]
            k += 1
            if addr < cursor:
                continue                          # nested or alias symbol already counted
            if addr > cursor:
                usage["unattributed LTO"][out_section] += addr - cursor
            nxt = by_addr[k][0] if k < len(by_addr) else end
            span_end = min(end, max(addr + ssize, min(nxt, addr + ssize + 16)))
            owner, member = lto_owner(name)
            usage[owner][out_section] += span_end - addr
            by_member[(owner, member)][out_section] += span_end - addr
            biggest[owner].append((ssize, name, out_section))
            cursor = span_end
        if cursor < end:
            usage["unattributed LTO"][out_section] += end - cursor
    section_sizes = {name: size for name, _, size in sections.values()}
    for name, size in section_sizes.items():
        if size > placed[name]:
            usage["linker reserve and alignment"][name] += size - placed[name]
    # who in WZ calls into each vendor archive
    linked = {name for _, _, name, _ in symbols}
    wz_entry = collections.defaultdict(lambda: collections.defaultdict(set))  # archive -> symbol -> WZ functions
    archive_of = {}
    for owner, names in globals_by_owner.items():
        for n in names:
            archive_of.setdefault(n, set()).add(owner)
    edges = collections.defaultdict(collections.Counter)          # static references between included inputs
    for owner, fns in refs_by_owner.items():
        for fn, refs in fns.items():
            for ref in refs:
                for target in archive_of.get(ref, ()):
                    if target == owner:
                        continue
                    edges[owner][target] += 1
                    if target.endswith(".a") and not owner.endswith(".a") and ref in linked:
                        wz_entry[target][ref].add(f"{owner[3:] if owner.startswith('WZ ') else owner}:{fn}")
    double_users = sorted(f"{o}:{fn}" for o, fns in refs_by_owner.items() for fn, refs in fns.items()
                          if "<double arithmetic>" in refs and fn in linked)
    result = {"build": str(build_dir), "sections": section_sizes, "owners": {}, "members": {},
              "wz_entry_points": {}, "references": {}, "double_arithmetic_linked": double_users,
              "first_pull": {}}
    for owner, counter in usage.items():
        result["owners"][owner] = {
            "flash": sum(counter[s] for s in FLASH), "static": sum(counter[s] for s in STATIC),
            "pool": sum(counter[s] for s in POOL), "ram_bss": counter[".ram_bss"], "noinit": counter[".noinit"],
            "sections": dict(counter),
            "largest": [f"{n} {s} {sec}" for s, n, sec in sorted(biggest[owner], reverse=True)[:top]]}
    for (owner, member), counter in by_member.items():
        result["members"].setdefault(owner, {})[member] = {
            "flash": sum(counter[s] for s in FLASH), "static": sum(counter[s] for s in STATIC),
            "pool": sum(counter[s] for s in POOL)}
    for archive, entries in wz_entry.items():
        result["wz_entry_points"][archive] = {sym: sorted(fns) for sym, fns in sorted(entries.items())}
    for owner, deps in edges.items():
        result["references"][owner] = dict(deps)
    # the map's first reference into each archive from outside it: what pulls the archive into the link
    members_of = collections.defaultdict(set)
    for archive, member, _, _ in pulled:
        members_of[member].add(Path(archive).name)
    for archive, member, ref, sym in pulled:
        name = Path(archive).name
        src = members_of.get(Path(ref).name)
        if src is None or name not in src:
            origin = ",".join(sorted(src)) if src else ("LTO object" if "lto-llvm" in ref else "WZ " + Path(ref).name)
            result["first_pull"].setdefault(name, []).append(f"{member} <- {origin} {Path(ref).name} ({sym})")
    result["members_included"] = dict(collections.Counter(Path(a).name for a, *_ in pulled))
    return result


def report(result):
    s = result["sections"]
    image = sum(s.get(x, 0) for x in FLASH)
    print(f"{result['build']}: image {image:,} B, static {sum(s.get(x, 0) for x in STATIC):,} B, "
          f"pool {s.get('.pool', 0):,} B")
    print(f"{'owner':28} {'flash':>9} {'static':>8} {'pool':>8} {'ram_bss':>8} {'members':>8}")
    rows = sorted(result["owners"].items(), key=lambda kv: -kv[1]["flash"])
    total = collections.Counter()
    for owner, u in rows:
        for k in ("flash", "static", "pool", "ram_bss"):
            total[k] += u[k]
        print(f"{owner:28} {u['flash']:>9,} {u['static']:>8,} {u['pool']:>8,} {u['ram_bss']:>8,} "
              f"{result['members_included'].get(owner, ''):>8}")
    print(f"{'sum':28} {total['flash']:>9,} {total['static']:>8,} {total['pool']:>8,} {total['ram_bss']:>8,}")
    for archive, pulls in sorted(result["first_pull"].items()):
        print(f"{archive} pulled by: " + "; ".join(pulls))
    for archive, entries in sorted(result["wz_entry_points"].items()):
        callers = sorted({f for fns in entries.values() for f in fns})
        print(f"{archive}: {len(entries)} linked WZ entry symbols from {', '.join(callers)}")
    if result["double_arithmetic_linked"]:
        print("linked double arithmetic: " + ", ".join(result["double_arithmetic_linked"]))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("build", type=Path)
    parser.add_argument("--json", type=Path)
    args = parser.parse_args()
    result = analyse(args.build)
    report(result)
    if args.json:
        args.json.write_text(json.dumps(result, indent=1, sort_keys=True) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())

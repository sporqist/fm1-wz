#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Inspect a clean vendor build or verify its externally signed release report."""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

from elf_syms import _sections
import fm1pkg_make as package
from wz_layout import memory
import wz_reference as ref

SCHEMA = "fm1-wz.vendor-report.v1"
SDK_SHA = "469e94eb0cb678a1ff15df415b266b6b22d422053a8289cc91e1f72c37c45fe5"
CONFIG_FILES = ("fit.ld", "app_config.h", "lib_profile_cfg.h", "lib_btctrler_config.c")
LOAD = (".text", ".ram_text", ".data")
STACK = {"_guard0": 0x1C74000, "_ustack_lo": 0x1C74100, "_ustack_top": 0x1C7A000,
         "_guard1": 0x1C7A000, "_sstack_lo": 0x1C7A100, "_sstack_top": 0x1C7C000}
DMA = ("_classic_dma_start", "acl_tx_pool", "acl_tx_pool_end", "acl_rx_pool", "acl_rx_pool_end")


def digest(data):
    return hashlib.sha256(data).hexdigest()


def artifact(data):
    return {"bytes": len(data), "sha256": digest(data)}


def canonical(report):
    return (json.dumps(report, sort_keys=True, indent=2, allow_nan=False) + "\n").encode()


def export_sha(sdk):
    """SHA-256 of the exported radio SDK tree: a sha256sum listing of every file, sorted by path"""
    def line(path):
        name = path.relative_to(sdk).as_posix()
        return f"{digest(path.read_bytes())}  ./{name}\n".encode()
    paths = sorted((p for p in sdk.rglob("*") if p.is_file()), key=lambda p: p.as_posix().encode())
    with ThreadPoolExecutor(max_workers=8) as pool:
        return digest(b"".join(pool.map(line, paths)))


def inputs(sdk):
    """Identify the exact exported SDK, including headers, without hashing local .git files."""
    ref.verify(Path(os.environ["JIELI_TOOLCHAIN"]), ref.TC)
    ref.verify(Path(os.environ["AC79_SDK"]) / "cpu/wl82/tools", ref.PACK)
    if export_sha(sdk) != SDK_SHA:
        raise ValueError("unexpected radio SDK export, use the reference sdk directory")
    return {"compiler": "JieLi pi32v2 20260730.1", "toolchain": ref.TC,
            "packaging": ref.PACK, "radio_commit": ref.RADIO, "radio_export_sha256": SDK_SHA}


def inspect(elf, link_map, app):
    if elf[:7] != b"\x7fELF\x01\x01\x01" or struct.unpack_from("<HH", elf, 16) != (2, 0xF1):
        raise ValueError("expected pi32v2 ELF32 executable")
    sections = _sections(elf)
    strings = sections[struct.unpack_from("<H", elf, 50)[0]]
    def label(table, offset):
        start = table[4] + offset
        return elf[start:elf.index(b"\0", start, table[4] + table[5])].decode()
    names = [label(strings, s[0]) for s in sections]
    layout = {n: (int(a, 16), int(b, 16)) for n, a, b in
              re.findall(r"^(\.\w+)\s+(0x\w+)\s+(0x\w+)", link_map, re.M)}
    for name in (*LOAD, ".bss", ".pool", ".ram_bss", ".noinit"):
        s = sections[names.index(name)]
        if layout[name] != (s[3], s[5]):
            raise ValueError(f"map and ELF differ for {name}")
    blobs = [sections[names.index(n)] for n in LOAD]
    if b"".join(elf[s[4]:s[4]+s[5]] for s in blobs) != app or len(app) > package.APP_SLOT:
        raise ValueError("ELF load image differs from application or overflows")
    symbols, addresses = Counter(), {}
    for s in sections:
        if s[1] != 2:
            continue
        for off in range(s[4], s[4] + s[5], 16):
            key, addr, size, info, _, idx = struct.unpack_from("<IIIBBH", elf, off)
            if not key or not idx:
                continue
            name = label(sections[s[6]], key)
            if name in STACK or name in DMA:
                addresses[name] = addr
            if size and idx < len(names) and names[idx] in layout and info & 15 in (0, 1, 2):
                symbols[names[idx], name] += size
    if not symbols:
        raise ValueError("stripped ELF")
    for name in (*STACK, *DMA):
        match = re.search(r"^\s*(0x\w+)\s+" + name + " = ", link_map, re.M)
        if not match or int(match[1], 16) != addresses.get(name) or (
                name in STACK and addresses[name] != STACK[name]):
            raise ValueError(f"inconsistent map, ELF or stack guard at {name}")
    base, tx, tx_end, rx, rx_end = [addresses[k] for k in DMA]
    if not (layout[".pool"][0] == base < tx < tx_end == rx < rx_end <= base + layout[".pool"][1]):
        raise ValueError("invalid Classic DMA placement")
    ram = memory(link_map)
    stacks = {}
    for role, prefix, guard in (("main", "_ustack", "_guard0"), ("interrupt", "_sstack", "_guard1")):
        lo = addresses[prefix + "_lo"]
        stacks[role] = {"capacity": addresses[prefix + "_top"] - lo, "guard": lo - addresses[guard],
                        "runtime_high_water": None, "runtime_headroom": None}
    # Count any alignment holes against the same reserve as the occupied region.
    used = {"flash": len(app), "static": sum(layout[".bss"]) - 0x1C08000,
            "pool": layout[".pool"][1], "ram_code": sum(layout[".ram_bss"]) - 0x1C00000,
            "classic_dma": rx_end - base}
    free = {**ram["remaining_after_reserves"], "flash": package.APP_SLOT - len(app),
            "classic_dma": ram["classic_dma_margin"]}
    free.update(static=94160 - used["static"], ram_code=0x6000 - used["ram_code"])
    if min(free.values()) < 0:
        raise ValueError("alignment consumes RAM reserve")
    return {"used": used, "free_after_reserves": free, "stacks": stacks,
            "dma_addresses": {n: addresses[n] for n in DMA}}, symbols


def collect(tree, identity, wifi=False):
    if Path(ref.git(tree, "rev-parse", "--show-toplevel").decode().strip()).resolve() != tree.resolve():
        raise ValueError("expected the build checkout root")
    if ref.git(tree, "status", "--porcelain", "--untracked-files=normal").strip():
        raise ValueError("build source must be a clean Git checkout")
    commit = ref.git(tree, "rev-parse", "HEAD").decode().strip()
    def define(file, name):
        src = (tree / "tools" / file).read_text()
        return re.search(r"^" + name + r' = "([\w.-]+)"', src, re.M)[1]
    edition = define("build_headphone.py", "WIFI_EDITION" if wifi else "EDITION")
    product = define("build.py", "PRODUCT")
    folder = tree / "build" / ("headphone-session-" + edition.lower())
    files = {"installer": folder / f"Wanderzirkus-FM1-{edition}.fwsc",
             "application": folder / "felucca.bin", "loader": tree / "build/loader/ota.bin",
             "map": folder / "fit.map", "elf": folder / "fit.elf"}
    data = {key: path.read_bytes() for key, path in files.items()}
    if digest(data["loader"]) != ref.OUTPUTS["loader/ota.bin"]:
        raise ValueError("unrecognized update loader")
    if wifi:
        meta = json.loads((folder / "build-report.json").read_text())
        if (meta.get("source_dirty") is not False or meta["source_commit"] != commit or
                meta["package"] != files["installer"].name or meta["sha256"] != digest(data["installer"])):
            raise ValueError("Wi-Fi package provenance differs from the clean checkout")
    if commit == ref.WZ26:
        ref.verify(tree / "build", ref.OUTPUTS)
    flash = package.flash_image(data["application"], package.KEY)
    if package.ufw(flash, data["loader"], product) != data["installer"]:
        raise ValueError("installer does not match app, loader and packaging inputs")
    usage, symbols = inspect(data["elf"], data["map"].decode(), data["application"])
    # A revision bump alone does not change the compiler or linker recipe.
    builder = (tree / "tools/build_headphone.py").read_bytes()
    recipe = re.sub(rb'^((?:WIFI_)?EDITION) = "[\w.-]+"', rb'\1 = "<revision>"', builder, flags=re.M)
    config = {**identity, "product": product, "target": "wifi-session" if wifi else "headphone-session",
              "audio_profile": any(n == "audio_profile" for section, n in symbols),
              "configuration": {n: digest((folder / n).read_bytes()) for n in CONFIG_FILES},
              "recipe_sha256": digest(recipe)}
    report = {"schema": SCHEMA, "source": commit, "edition": edition, "config": config,
              "artifacts": {k: artifact(v) for k, v in data.items()}, "memory": usage}
    return report, symbols


def compare(current, baseline):
    now, symbols = current
    old, before = baseline
    if now["config"] != old["config"]:
        raise ValueError("cannot compare different build configurations")
    changes = [{"section": section, "symbol": name, "delta": symbols[section, name] - before[section, name]}
               for section, name in symbols.keys() | before.keys() if symbols[section, name] != before[section, name]]
    delta = {key: value - old["memory"]["used"][key] for key, value in now["memory"]["used"].items()}
    return {"baseline_source": old["source"], "baseline_artifacts": old["artifacts"],
            "delta": delta, "regressions": sorted(k for k, v in delta.items() if v > 0),
            "largest_symbol_changes": sorted(changes, key=lambda c: (-abs(c["delta"]), c["section"], c["symbol"]))[:20]}


def verify(report, public_key, signature, installer):
    """Verify the exact bytes parsed using a separately trusted Ed25519 public key."""
    raw = report.read_bytes()
    der = subprocess.check_output(["openssl", "pkey", "-pubin", "-in", public_key, "-outform", "DER"])
    if len(der) != 44 or not der.startswith(bytes.fromhex("302a300506032b6570032100")):
        raise ValueError("expected an Ed25519 public key")
    with tempfile.TemporaryDirectory() as tmp:
        message, key = Path(tmp) / "report", Path(tmp) / "key"
        message.write_bytes(raw)
        key.write_bytes(der)
        subprocess.run(["openssl", "pkeyutl", "-verify", "-rawin", "-pubin", "-keyform", "DER",
                        "-inkey", key, "-sigfile", signature, "-in", message], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    value = json.loads(raw)
    if raw != canonical(value) or value["schema"] != SCHEMA:
        raise ValueError("noncanonical or unsupported report")
    if not re.fullmatch("[0-9a-f]{40}", value["source"]) or not value["edition"]:
        raise ValueError("invalid source or edition")
    if value["artifacts"]["installer"] != artifact(installer.read_bytes()):
        raise ValueError("installer digest or size differs from signed report")
    if value["artifacts"]["loader"]["sha256"] != ref.OUTPUTS["loader/ota.bin"]:
        raise ValueError("unexpected loader")
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    create = commands.add_parser("create")
    create.add_argument("tree", type=Path)
    create.add_argument("--baseline", type=Path)
    create.add_argument("--wifi", action="store_true", help="require matching Wi-Fi package and clean build record")
    create.add_argument("--sdk", type=Path, required=True)
    create.add_argument("--out", type=Path, required=True)
    check = commands.add_parser("verify")
    for arg in ("report", "public_key", "signature", "installer"):
        check.add_argument(arg, type=Path)
    for arg in ("application", "loader", "map", "elf"):
        check.add_argument("--" + arg, type=Path)
    args = parser.parse_args()
    if args.action == "verify":
        result = verify(args.report, args.public_key, args.signature, args.installer)
        for name in ("application", "loader", "map", "elf"):
            path = getattr(args, name)
            if path and artifact(path.read_bytes()) != result["artifacts"][name]:
                raise ValueError(f"{name} differs from signed report")
        print("Verified report and installer", result["edition"], result["source"])
    else:
        identity = inputs(args.sdk)
        current = collect(args.tree, identity, args.wifi)
        result = current[0]
        if args.baseline:
            result["comparison"] = compare(current, collect(args.baseline, identity, args.wifi))
        with args.out.open("xb") as output:
            output.write(canonical(result))
        print("Unsigned report", args.out, result["memory"]["free_after_reserves"])


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError, KeyError, struct.error) as exc:
        raise SystemExit(f"Report rejected: {exc}")

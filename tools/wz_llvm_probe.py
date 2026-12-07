#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compile and link WZ26 with open LLVM. Never package or install the result."""
import argparse
import concurrent.futures
import hashlib
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

WORK = Path(__file__).resolve().parents[1] / "build/wz-llvm"
if "WZ26_TREE" in os.environ:
    sys.path.insert(0, str(Path(os.environ["WZ26_TREE"]).resolve() / "tools"))

import ble_libs
import build
import build_headphone as wz
import check_ble_boot

RELEASE = "23.1.6-2"
WINDOWS = os.name == "nt"
FLAVOUR = "windows-x64" if WINDOWS else "linux-x64"
STEM = f"pi32v2-llvm-{RELEASE}-{FLAVOUR}"
ARCHIVE = STEM + (".zip" if WINDOWS else ".tar.xz")
URL = f"https://github.com/jvitkauskas/pi32v2-llvm/releases/download/pi32v2-{RELEASE}/{ARCHIVE}"
SHA256 = ("0b101ba4919c418f5708e4784bd6fc0b5c444300148e2c1fa213ddbe0d3a1d98" if WINDOWS else
          "b9aa6878a3e9863d54f7dea96ec5dd2e4f438b02a1503f7b042fa601bb5e4c22")
TC = WORK / STEM
BIN = TC / "bin"
REF = build.OUT / "headphone-session-wz26"
SDK14 = os.getenv("WZ26_SDK14") == "1"
OUT = WORK / (("sdk14-" if SDK14 else "probe-") + FLAVOUR)


def fetch():
    archive = WORK / ARCHIVE
    if not archive.exists():
        urllib.request.urlretrieve(URL, archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != SHA256:
        raise SystemExit("Invalid LLVM archive checksum")
    if TC.exists():
        raise SystemExit(f"Install destination already exists at {TC}")
    if WINDOWS:
        with zipfile.ZipFile(archive) as package:
            package.extractall(WORK)
    else:
        with tarfile.open(archive) as package:
            package.extractall(WORK, filter="data")


def run(label, cmd):
    print(label, flush=True)
    args = [str(a) for a in cmd]
    p = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    (OUT / (label + ".log")).write_text(p.stdout)
    (OUT / (label + ".json")).write_text(json.dumps(args, indent=2) + "\n")
    if p.returncode:
        print(p.stdout[:1700])
        raise SystemExit(f"{label} failed, see {OUT}/{label}.log")
    return p.stdout


def relocations(report):
    # Relocation symbol indices may change between assemblers. Preserve the
    # section, offset, type, symbol value, target name and addend.
    entries = []
    section = None
    for line in report.splitlines():
        if line.startswith("Relocation section "):
            section = line.split("'")[1]
        if "R_PI32V2_" in line:
            offset, _, info = line.split(maxsplit=2)
            entries.append((section, offset, tuple(info.split())))
    return entries


def instructions(report):
    # Ignore absolute placement and encoded call displacement only.
    code = []
    for line in report.splitlines():
        if re.match(r"^\s*[a-f0-9]+:", line):
            op = line.split("\t")[-1].strip()
            code.append(re.sub(r"^call -?\d+ <", "call <", op))
    return code


def check_assembly():
    count = 0
    for name, expected in (("crt0", 3), ("fm1_vec", 129), ("fm1_ctx", 0), ("fm1_isr", 2)):
        records = []
        for which, path in (("vendor", build.OUT), ("open", OUT)):
            label = f"{name}-{which}"
            src = path / f"{name}.o"
            binary = OUT / f"{label}.bin"
            run(label, [BIN / "llvm-objcopy", "-O", "binary", src, binary])
            rel = relocations(run(label + "-rel", [BIN / "llvm-readelf", "-rW", src]))
            records.append((binary.read_bytes(), rel))
        if not records[0][0] or len(records[0][1]) != expected or records[0] != records[1]:
            raise SystemExit(f"Assembly payload or relocation mismatch for {name}")
        count += expected
    code = [instructions(run(which + "-dis", [BIN / "llvm-objdump", "-d",
                         "--disassemble-symbols=isr_timer5,isr_alnk0,_start", path / "fit.elf"]))
            for which, path in (("vendor", REF), ("open", OUT))]
    if not code[0] or code[0].count("rti") != 2 or code[0] != code[1]:
        raise SystemExit("Startup or ISR instructions differ")
    print(f"Four assembly payloads, {count} relocations and {len(code[0])} instructions matched")


def inspect(audit):
    check_assembly()
    for name, folder in (("baseline", REF), ("payload", OUT)):
        run(name, [BIN / "llvm-objcopy", "-O", "binary", "-j", ".text", "-j", ".ram_text", "-j", ".data",
                   folder / "fit.elf", OUT / (name + ".bin")])
    if (OUT / "baseline.bin").read_bytes() != (REF / "felucca.bin").read_bytes():
        raise SystemExit("Open objcopy disagrees with the WZ26 reference")
    image = (OUT / "payload.bin").read_bytes()
    print(f"App {len(image)} bytes, sha256 {hashlib.sha256(image).hexdigest()}")
    print("Probe only. This ELF is not qualified for installation.")
    if audit:
        # Original inspector and gates, operating on the candidate alone.
        dump = build.toolchain() / "common/bin/objdump"
        elf = OUT / "fit.elf"
        syms = run("symbols", [dump, "-t", elf])
        dis = run("disassembly", [dump, "-d", elf])
        rt = run("ram", [dump, "-d", "-j", ".ram_text", elf])
        errors, notes = build.check(image, syms, dis, rt, ble=True)
        errors += check_ble_boot.reachable_starts(dis)
        (OUT / "audit.json").write_text(json.dumps({"errors": errors, "notes": notes}, indent=2) + "\n")
        print(*notes, sep="\n")
        if errors:
            raise SystemExit("\n".join(errors))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--audit", action="store_true", help="also run vendor image guards, failing on any finding")
    parser.add_argument("--fetch", action="store_true", help="install pinned LLVM in build/wz-llvm first")
    parser.add_argument("--energy", type=Path, default=ble_libs.SDK / "cpu/wl82/liba/lib_sbc_eng.a")
    args = parser.parse_args()
    if "WZ26_TREE" not in os.environ:
        parser.error("set WZ26_TREE to the one checkout from tools/wz_reference.py")
    if WINDOWS and args.audit:
        parser.error("vendor inspection tools require a Linux host")
    args.energy = args.energy.resolve()
    os.chdir(build.SRC)
    # The WSL checkout uses Git alternates with Linux paths. Compare its bytes
    # against the parent clone, which works from native Windows too.
    baseline = subprocess.check_output(["git", "-C", WORK.parents[1], "-c", "core.autocrlf=false", "archive", "--format=tar",
                                        "14d2468daf7162eb58153c6865b20b6b4d280aeb", "firmware", "tools", "VERSION.txt"])
    with tarfile.open(fileobj=io.BytesIO(baseline)) as tar:
        for member in tar:
            if SDK14 and member.name == "tools/ble_libs.py":
                # Exactly the seven pinned archive substitutions made by wz_sdk14.py.
                if ble_libs.sha(build.SRC / member.name) != "af785e8cddc85795734c7305c090630339753b55dde26facffb8ae9c7515f54f":
                    raise SystemExit("Unexpected SDK 1.2.14 probe pin table")
            elif member.isfile() and (build.SRC / member.name).read_bytes() != tar.extractfile(member).read():
                raise SystemExit(f"WZ26 source changed: {member.name}")
    WORK.mkdir(parents=True, exist_ok=True)
    if args.fetch:
        fetch()
    OUT.mkdir(exist_ok=True)
    version = run("version", [BIN / "clang", "--version"])
    if "ecf4f2342f853ba6e18b22ea1ea50720a9b491eb" not in version:
        raise SystemExit("Expected pi32v2 LLVM 23.1.6-2")
    if not (REF / "fit.elf").exists() or wz.EDITION != "WZ26":
        raise SystemExit("Build the WZ26 reference first")
    expected = ("a9554c003ad93dcfcf7c978b25536e6bde8c2f6960c3f3e2e27b6d4be7e720b5" if SDK14 else
                "e323cf3292d489b849e03b202f711852694cd51eb8877431899a26ec55dd9106")
    if ble_libs.sha(REF / "felucca.bin") != expected:
        raise SystemExit("Unexpected WZ26 vendor baseline for the chosen SDK.")
    if ble_libs.sha(args.energy) != "b17bb8872b47b1e1c68025b9a5308ddd9f4e9fd90a98ad5a2f5fdbdb49d29df3":
        raise SystemExit("Unexpected SBC archive")
    sdk = ble_libs.libs()
    members = ble_libs.members(OUT)
    radio = [f.replace("-I/sdk/", f"-I{ble_libs.SDK.as_posix()}/") for f in ble_libs.SDK_CFLAGS]
    radio = ["-I" + str(REF), *radio, "-ffunction-sections", "-fdata-sections", "-fprefer-gnu-section"]
    app = ["-Oz", "-fno-builtin", "-ffunction-sections", "-fdata-sections", "-mllvm", "-pi32v2-large-program",
           "-DFELUCCA_COMPACT_DIAGNOSTICS=1", "-DFELUCCA_BLE=1", "-DFELUCCA_HEADPHONE_AUDIO=1",
           "-DBLE_CONSOLE=0", f'-DFELUCCA_ID="{build.PRODUCT}"',
           f'-DFELUCCA_VERSION="{build.drum_version.firmware_string(build.drum_version.read())}-WZ26"',
           "-Ifirmware/src", "-Ifirmware/hal", "-I" + str(REF), "-Ibuild/gen"]
    codec = build.FW / "third_party/libsbc"
    sbc = ["-Oz", "-ffunction-sections", "-fdata-sections", "-mllvm", "-pi32v2-large-program", "-I" + str(codec / "include"),
           "-I" + str(ble_libs.SDK / "include_lib/newlib/include")]
    units = [(build.FW / name, []) for name in ("crt0.S", "hal/fm1_vec.S", "hal/fm1_isr.S", "hal/fm1_ctx.S")]
    units += [(REF / "lib_btctrler_config.c", radio), (ble_libs.SDK / ble_libs.SDK_CONFIG_SOURCES[1], radio),
              (build.FW / "src/ble/headphone_radio.c", radio), (build.FW / "src/felucca.c",
               [*app, "-fno-function-sections", "-mllvm", "-inline-threshold=0",
                "-DFELUCCA_PACK_MODEL_EDITS=1", "-Werror=bitfield-constant-conversion"]),
              (build.FW / "src/ble/ble.c", [*app, "-flto"]),
              (build.FW / "src/ble/headphone_audio.c", sbc), (codec / "src/sbc.c", sbc),
              (codec / "src/bits.c", sbc), (Path(ble_libs.LTO_STUBS), ["-Os", "-flto"])]

    def compile_unit(unit):
        source, flags = unit
        obj = OUT / (source.stem + ".o")
        run(source.stem, [BIN / "clang", "-mcpu=r3", "-Wno-builtin-macro-redefined",
                          '-D__DATE__="Dec  6 2026"', *flags, "-c", source, "-o", obj])
        return obj

    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        objects = list(pool.map(compile_unit, units))
    builtins = next((TC / "lib/clang").glob("*/lib/pi32v2/libclang_rt.builtins.a"))
    run("link", [BIN / "ld.lld", "-e", "_start", "--gc-sections", "--wrap=memcpy", "-mllvm=-pi32v2-large-program",
                 # Do not let LTO synthesize XIP switch tables for RAM-only RF trim.
                 "-mllvm=-switch-to-lookup=false", "-mllvm=-data-sections",
                 "-Map", OUT / "fit.map", "-T", REF / "fit.ld", *objects, *members,
                 "--start-group", args.energy, *sdk, builtins, "--end-group", "-o", OUT / "fit.elf"])
    print(run("size", [BIN / "llvm-size", "-A", REF / "fit.elf", OUT / "fit.elf"]))
    inspect(args.audit)


if __name__ == "__main__":
    main()

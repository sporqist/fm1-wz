#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""WZ26 optimization probes. Reuse verified inputs, never package or flash."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from wz_reference import ENERGY, ROOT, TC, OUTPUTS, verify

TOOLS = Path(__file__).resolve().parent
LLVM = ROOT / "build/wz-llvm/pi32v2-llvm-23.1.6-2-linux-x64"
OPEN = ROOT / "build/wz-llvm/probe-linux-x64"
UNITS = ["lib_btctrler_config", "bt_profile_config", "headphone_radio", "felucca",
         "ble", "headphone_audio", "sbc", "bits"]


def invoke(command, cwd, log, *, required=True):
    proc = subprocess.run(command, cwd=cwd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log.write_text(proc.stdout)
    if required and proc.returncode:
        raise SystemExit(f"{log}: {proc.stdout[:500]}")
    return proc


def inspect(elf, out):
    rows = invoke([LLVM / "bin/llvm-size", "-A", elf], out, out / "sizes.log").stdout
    size = {name: int(n) for name, n in re.findall(r"^(\.\w+)\s+(\d+)\s+", rows, re.M)}
    return {"image": sum(size[s] for s in (".text", ".ram_text", ".data")),
            "static": size[".data"] + size[".bss"], "pool": size[".pool"]}


def payload(elf, binary):
    invoke([LLVM / "bin/llvm-objcopy", "-O", "binary", "-j", ".text", "-j", ".ram_text",
            "-j", ".data", elf, binary], tree, binary.with_suffix(".log"))
    return hashlib.sha256(binary.read_bytes()).hexdigest()


def audit_codec(out):
    """Run the frozen image and update guards on the smallest vendor trial."""
    import build
    import check_ble_boot
    import check_update_path

    elf = str(out / "fit.elf")
    syms = build.tc("common/bin/objdump", "-t", elf)
    dis = build.tc("common/bin/objdump", "-d", elf)
    rt = build.tc("common/bin/objdump", "-d", "-j", ".ram_text", elf)
    img = (out / "image.bin").read_bytes()
    errors, notes = build.check(img, syms, dis, rt, ble=True)
    ref_dis = build.tc("common/bin/objdump", "-d", reference / "reference.elf")
    selected = check_update_path.selected(check_update_path.functions(ref_dis))
    errors += check_update_path.compare(dis, check_update_path.render(selected))
    errors += check_ble_boot.reachable_starts(dis)
    linked = (out / "fit.map").read_text()
    sections = set(re.findall(r"^\s*(\.\S*ram_code\S*)", linked, re.M))
    errors += sorted(sections - {".volatile_ram_code", ".bt_updata_ram_code"})
    if not selected:
        raise SystemExit("No update functions in vendor reference")
    return {"update_functions": len(selected), "errors": errors, "notes": notes}


def relink(tool, trial):
    out = dest / (tool + "-" + trial)
    out.mkdir()
    opened = tool == "open"
    objs = OPEN if opened else reference
    compiler = [LLVM / "bin/clang", "-mcpu=r3"] if opened else [vendor / "clang", "-target", "pi32v2"]
    override = {}
    if trial == "native-radio":
        flags = [f.replace("-I/sdk/", f"-I{sdk}/") for f in ble.SDK_CFLAGS if f != "-flto"]
        flags.extend(["-mllvm", "-pi32v2-large-program=true"])
        if opened:
            flags.append("-fprefer-gnu-section")
        override["headphone_radio"] = out / "headphone_radio.o"
        invoke([*compiler, "-I" + str(reference), *flags, "-ffunction-sections", "-fdata-sections",
                "-c", tree / "firmware/src/ble/headphone_radio.c", "-o", override["headphone_radio"]],
               tree, out / "radio.log")
    for key in ("headphone_audio", "sbc", "bits"):
        if trial == "all" or (trial == "audio" and key == "headphone_audio") or (
                trial == "codec" and key != "headphone_audio"):
            src = tree / "firmware" / ("src/ble" if key == "headphone_audio" else "third_party/libsbc/src")
            override[key] = out / (key + ".o")
            invoke([*compiler, "-Oz", "-ffunction-sections", "-fdata-sections", "-flto",
                    "-I" + str(tree / "firmware/third_party/libsbc/include"),
                    "-I" + str(sdk / "include_lib/newlib/include"), "-c", src / (key + ".c"),
                    "-o", override[key]], tree, out / (key + ".log"))
    extra = []
    if opened:
        ld = [LLVM / "bin/ld.lld", "-mllvm=-pi32v2-large-program", "-mllvm=-switch-to-lookup=false",
              "-mllvm=-data-sections"]
        extra = [LLVM / "lib/clang/23/lib/pi32v2/libclang_rt.builtins.a"]
    else:
        ld = [vendor / "ld", "--plugin", vendor / "LLVMgold.so", "--plugin-opt=mcpu=r3",
              "--plugin-opt=-inline-threshold=-40", "--plugin-opt=-pi32v2-large-program=true",
              "--plugin-opt=-pi32v2-always-use-itblock=false", "--plugin-opt=-pi32v2-enable-rep-memop=true",
              "--plugin-opt=-tail-merge-size=1", "--plugin-opt=-dont-used-symbol-list=" + ",".join(ble.LOG_FUNCS),
              "--orphan-handling=error"]
    startup = [((objs if opened else tree / "build") / (name + ".o"))
               for name in ("crt0", "fm1_vec", "fm1_isr", "fm1_ctx")]
    units = [override.get(key, objs / (key + ".o")) for key in UNITS]
    stubs = (objs if opened else tree / "build/blecfg") / "ble_lto_stubs.o"
    elf = out / "fit.elf"
    members = [objs / name for group in ble.MEMBERS.values() for name in group]
    archives = [sdk / ENERGY, *ble.libs()]
    if trial == "no-energy":
        archives = archives[1:]
    if trial == "omit":
        archives = [path for path in archives if path.name not in ("lib_sbc_eng.a", "lib_ccm_aes.a")]
        members = [path for path in members if path.name != "circular_buf.c.o"]
    command = [*ld, "-e", "_start", "--gc-sections", "--wrap=memcpy", "-Map", out / "fit.map",
               "-T", reference / "fit.ld", *startup, *units, stubs, *members, "--start-group",
               *archives, *extra, "--end-group", "-o", elf]
    result = invoke(command, tree, out / "link.log", required=trial == "control")
    if result.returncode:
        return {"failure": result.stdout[:350]}
    data = inspect(elf, out)
    binary = out / "image.bin"
    data["sha256"] = payload(elf, binary)
    data["bytes"] = binary.stat().st_size
    if data["image"] != data["bytes"]:
        raise SystemExit(f"Unexpected load padding in {out}")
    if trial == "control" and data["sha256"] != payload(objs / "fit.elf", out / "baseline.bin"):
        raise SystemExit(f"{tool} control differs from its input reference")
    if trial == "control" and not opened and data["sha256"] != OUTPUTS["headphone-session-wz26/felucca.bin"]:
        raise SystemExit("Vendor control differs from the frozen WZ26 payload")
    return data


def main():
    global tree, dest, reference, sdk, vendor, ble
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path, help="verified build/reference-... directory")
    args = parser.parse_args()
    base = args.reference.resolve()
    tree, sdk = base / "one", base / "sdk"
    verify(tree / "build", OUTPUTS)
    verify(Path(os.environ["JIELI_TOOLCHAIN"]), TC)
    vendor = Path(os.environ["JIELI_TOOLCHAIN"]).resolve() / "pi32v2/bin"
    os.environ["AC79_BT_SDK"] = str(sdk)
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(tree / "tools"))
    import ble_libs as ble
    reference = tree / "build/headphone-session-wz26"
    dest = Path(tempfile.mkdtemp(prefix="wz-opt-", dir=ROOT / "build"))
    print(dest, flush=True)
    trials = [(tool, trial) for tool in ("vendor", "open")
              for trial in ("control", "no-energy", "omit", "codec", "audio", "all", "native-radio")]
    results = {}
    with ThreadPoolExecutor(max_workers=3) as pool:
        jobs = {name: pool.submit(relink, *name) for name in trials}
        for name, job in jobs.items():
            key = "-".join(name)
            results[key] = job.result()
            print(key, results[key], flush=True)
    if "failure" not in results["vendor-codec"]:
        results["codec_checks"] = audit_codec(dest / "vendor-codec")
        print(results["codec_checks"])
    (dest / "results.json").write_text(json.dumps(results, indent=2) + "\n")


if __name__ == "__main__":
    main()

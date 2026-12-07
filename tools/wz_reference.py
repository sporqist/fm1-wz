#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Rebuild the immutable WZ26 vendor reference in fresh, ignored checkouts.

See docs/experiments/reference.md. This command never installs firmware.
"""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

ROOT = Path(__file__).resolve().parents[1]
WZ26 = "14d2468daf7162eb58153c6865b20b6b4d280aeb"
WIFI = "21c44618ee515d9ca09a10f28a6442789e444b10"
RADIO = "64afb30b805af5f5d3c2e6471e970c3fd0ba40ad"
UPDATE_REF = "c8cca2ce9a6a1ba5a055ef3bd4aadc9ef5237bb4"
ENERGY = "cpu/wl82/liba/lib_sbc_eng.a"
TC = {
    "pi32v2/bin/clang": "c45189ee624de0430deb0db02e6dce171fb5538e7fe323e3964dc8ac6236240f",
    "pi32v2/bin/ld": "fd61aff15616bb6f6b58fd2e9ede7af741c7bf05facb3e0cb3d3c9817c268fd9",
    "pi32v2/bin/LLVMgold.so": "2ca8dafde18070d6a42fc47fc2ec4723946cf3d2404ca25981de5070beb1aa12",
    "common/bin/objdump": "f7e449e2c8001d5ed4493a45d1f5f304c8910418e4074acdc8715079ef64e08a",
    "common/bin/objcopy": "295151226e28891115c97262e6460a06fe67fc0753858e0df3234eb000ea6e66",
}
PACK = {
    "uboot.boot": "4e3b4c220dc96641cb5a723f41e68ce41d5261ae9434bb33fbd7f2c59976ded4",
    "cfg_tool.bin": "276579954f076886a6a7694f65dc71c034a63a2c204b76749065c0ac7b010d1b",
    "cfg/eq_cfg_hw.bin": "41167491bffed4651750719c973d2758adeb9021a5670d02d6a53c85ed80ea7d",
}
OUTPUTS = {
    "loader/ota.bin": "cc98eed224299fa42ca22a546073e0f8b98d8362e26b5f325a9aaeab287bdf5d",
    "headphone-session-wz26/felucca.bin": "e323cf3292d489b849e03b202f711852694cd51eb8877431899a26ec55dd9106",
    "headphone-session-wz26/Wanderzirkus-FM1-WZ26.fwsc": "43d42a74af23894eb5c02e4e162009830354df59ee0c9118ffc9937e434d8285",
}

WIFI_OUTPUTS = {
    "loader/ota.bin": OUTPUTS["loader/ota.bin"],
    "headphone-session-wz26-wifi/felucca.bin": "de3b214ee9f791a4ddafcee427d8cedfc9770aa28acb4e07c40d566d92c27dfc",
    "headphone-session-wz26-wifi/Wanderzirkus-FM1-WZ26-WIFI.fwsc": "c3a50282d2d0ba6c189ca9ff0f8dd489d63671e6eaf46365522fa7f5561e247a",
}

# The About page embeds __DATE__. JieLi's Clang 4 ignores SOURCE_DATE_EPOCH.
# Pass the original release date as a compiler flag. Leave the clean checkout,
# loader, packaging and every WZ26 validation step untouched.
HEADPHONE_BUILD = r"""
import sys
sys.path.insert(0, "tools")
import build
import build_headphone
original_tc = build.tc
def dated_tc(tool, *args):
    if tool == "cc" and build.FW / "src/felucca.c" in args:
        args = ("-Wno-builtin-macro-redefined", '-D__DATE__="Dec  6 2026"', *args)
    return original_tc(tool, *args)
build.tc = dated_tc
raise SystemExit(build_headphone.main())
"""


def verify(root, pins):
    for relative, expected in pins.items():
        path = root / relative
        actual = hashlib.sha256(path.read_bytes()).hexdigest()
        if actual != expected:
            raise SystemExit(f"{path}: expected {expected}, got {actual}")


def git(root, *args):
    return subprocess.check_output(["git", "-C", root, *args])


def radio_tree(repo, dest, revision=RADIO):
    # Extract committed bytes even on a sparse or CRLF checkout. WZ26's
    # ble_libs.py independently verifies every linked SDK archive and config.
    paths = ["include_lib", "apps/common/config", "apps/common/include",
             "apps/common/ble/include", "apps/common/third_party_profile", ENERGY]
    paths.extend("cpu/wl82/liba/" + name + ".a" for name in (
        "btctrler", "btstack", "wl_rf_common", "crypto_toolbox_Osize",
        "lib_ccm_aes", "system", "cpu"))
    archive = git(repo, "-c", "core.autocrlf=false", "archive", "--format=tar", revision, "--", *paths)
    # This fresh tree contains only regular source and library files. Avoid
    # restoring ownership, permissions or timestamps across the WSL mount.
    dest.mkdir()
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        for item in tar:
            path = Path(item.name)
            if path.is_absolute() or ".." in path.parts:
                raise SystemExit(f"Unexpected SDK path: {path}")
            if item.isdir():
                (dest / path).mkdir(exist_ok=True)
            elif item.isfile():
                (dest / path).write_bytes(tar.extractfile(item).read())
            else:
                raise SystemExit(f"Unexpected SDK member: {path}")
    verify(dest, {ENERGY: "b17bb8872b47b1e1c68025b9a5308ddd9f4e9fd90a98ad5a2f5fdbdb49d29df3"})


def build(run, name, env, wifi=False):
    work = run / name
    started = time.monotonic()
    git(ROOT, "clone", "--quiet", "--no-checkout", "--shared", str(ROOT), str(work))
    git(work, "-c", "core.autocrlf=false", "checkout", "--quiet", "--detach", WIFI if wifi else WZ26)
    if git(work, "rev-parse", "drum-v1.0.1^{commit}").decode().strip() != UPDATE_REF:
        raise SystemExit("Unexpected drum-v1.0.1 reference")
    if git(work, "describe", "--tags", "--abbrev=0", "--match", "drum-v*").strip() != b"drum-v1.0.1":
        raise SystemExit("Unexpected nearest update tag")
    log = run / (name + ".log")
    print(f"Building {name}, see {log}", flush=True)
    commands = [["tools/build.py"], ["-c", HEADPHONE_BUILD, "--package"]]
    if wifi:
        recipe = HEADPHONE_BUILD.replace("Dec  6 2026", "Dec  7 2026")
        commands = [["-c", recipe, "--standalone", "--wifi", "--package"]]
    with log.open("w") as out:
        for args in commands:
            subprocess.run([sys.executable, *args], cwd=work, env=env,
                           stdout=out, stderr=subprocess.STDOUT, check=True)
    verify(work / "build", WIFI_OUTPUTS if wifi else OUTPUTS)
    elapsed = round(time.monotonic() - started, 2)
    print(f"{name}: reference app, loader and package hashes passed in {elapsed}s")
    return elapsed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--twice", action="store_true", help="repeat in a different fresh source path")
    parser.add_argument("--wifi", action="store_true", help="reproduce the recovered WZ26-WIFI package")
    args = parser.parse_args()
    required = ("JIELI_TOOLCHAIN", "AC79_SDK", "AC79_BT_SDK")
    for key in required:
        if not os.getenv(key):
            parser.error(f"set {key} as described in docs/experiments/reference.md")
    tc, pack, radio = (Path(os.environ[k]).expanduser().resolve(strict=True) for k in required)
    verify(tc, TC)
    verify(pack / "cpu/wl82/tools", PACK)
    base = ROOT / "build"
    base.mkdir(exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix="reference-", dir=base))
    print(f"Reference run: {run}", flush=True)
    radio_tree(radio, run / "sdk")
    env = {"PATH": os.environ["PATH"], "HOME": str(Path.home()), "LC_ALL": "C.UTF-8",
           "PYTHONUNBUFFERED": "1", "JIELI_TOOLCHAIN": str(tc), "AC79_SDK": str(pack),
           "AC79_BT_SDK": str(run / "sdk"), "FELUCCA_BLE": "1"}
    names = ["one", "different-path"] if args.twice else ["one"]
    with ThreadPoolExecutor(len(names)) as pool:
        timings = dict(zip(names, pool.map(lambda n: build(run, n, env, args.wifi), names)))
    result = {"source": WIFI if args.wifi else WZ26, "radio": RADIO, "update_reference": UPDATE_REF,
              "seconds": timings, "sha256": WIFI_OUTPUTS if args.wifi else OUTPUTS,
              "toolchain": TC, "packaging": PACK}
    (run / "reference.json").write_text(json.dumps(result, indent=2) + "\n")
    print("Verified", "WZ26-WIFI" if args.wifi else "WZ26",
          "package. This does not run the separate frozen-base-11 suite.")


if __name__ == "__main__":
    main()

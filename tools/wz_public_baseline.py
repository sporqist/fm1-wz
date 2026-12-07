#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compare the committed non-Bluetooth build with the public drum release.

Use the ordinary WZ26 source guard separately. Never repoint frozen-base-11
or place this comparison in build/upstream, which belongs to that suite.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from wz_reference import ROOT, WZ26, UPDATE_REF, PACK, TC, OUTPUTS, git, verify
from check_update_path import RADIO_RANDOM, RANDOM_PIN


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--suite", action="store_true", help="also run the legacy non-BLE host suite")
    args = parser.parse_args()
    app = git(ROOT, "rev-parse", "HEAD").decode().strip()
    if git(ROOT, "rev-parse", "drum-v1.0.1^{commit}").decode().strip() != UPDATE_REF:
        raise SystemExit("Unexpected public drum reference")
    tc, sdk = [Path(os.environ[k]).resolve(strict=True) for k in ("JIELI_TOOLCHAIN", "AC79_SDK")]
    verify(tc, TC)
    verify(sdk / "cpu/wl82/tools", PACK)
    env = dict(PATH=os.environ["PATH"], HOME=str(Path.home()), LC_ALL="C.UTF-8",
               JIELI_TOOLCHAIN=str(tc), AC79_SDK=str(sdk), PYTHONUNBUFFERED="1")
    (ROOT / "build").mkdir(exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix="public-", dir=ROOT / "build"))
    print(f"Public comparison at {run} for commit {app}", flush=True)
    print("Separate from frozen-base-11. Main and interrupt stack analysis applies to non-BLE only.")
    src, ref = run / "candidate", run / "drum"
    for work, rev in ((src, app), (ref, UPDATE_REF)):
        git(ROOT, "clone", "-qn", "--shared", str(ROOT), str(work))
        git(work, "-c", "core.autocrlf=false", "checkout", "-q", "--detach", rev)
        with (run / (work.name + ".log")).open("w") as output:
            subprocess.run([sys.executable, "tools/build.py"], cwd=work, check=True,
                           env={**env, "DRUM_PACKAGE": "1"}, stdout=output, stderr=subprocess.STDOUT)
    def check(*command):
        subprocess.run(command, cwd=src, env=env, check=True)
    # loader, startup, update, storage and USB must still match the public release.
    # Two WZ26 HAL headers gained helpers. Pin their full contents to WZ26.
    check("git", "diff", "--exit-code", UPDATE_REF, app, "--", "firmware/hal",
          "firmware/loader", "firmware/crt0.S", "firmware/app.ld", "firmware/src/main.c",
          "firmware/src/usb.c", "firmware/src/usb_app.c", "firmware/src/ota.c", "firmware/src/storage.c",
          ":(exclude)firmware/hal/fm1_ble_hal.h", ":(exclude)firmware/hal/fm1_dsp.h",
          ":(exclude)" + RADIO_RANDOM)
    verify(src, {RADIO_RANDOM: RANDOM_PIN})
    check("git", "diff", "--exit-code", WZ26, app, "--", "firmware/hal", ":(exclude)" + RADIO_RANDOM)
    pin = run / "wz26.txt"
    pin.write_text(f"FROZEN_BASE {WZ26} {WZ26}\nLOADER_SHA256 {OUTPUTS['loader/ota.bin']}\n")
    env["FROZEN_BASE_FILE"] = str(pin)
    for tool, *flags in [("check_untouched",), ("check_loader", "build"),
                         ("compare_upstream", "build", "../drum/build"),
                         ("compare_upstream", "--selftest", "build", "../drum/build"),
                         ("stack_depth", "build", "--compare", "../drum/build"),
                         ("stack_depth", "--selftest")]:
        check(sys.executable, "tools/" + tool + ".py", *flags)
    if args.suite:
        check("sh", "tests/run_tests.sh")
    print("Public release binary and WZ26 guard comparisons passed. frozen-base-11 not exercised.")


if __name__ == "__main__":
    main()

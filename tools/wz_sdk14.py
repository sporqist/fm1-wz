#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""C2. Compare pinned AC79 SDKs in a detached checkout without packaging."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import wz_reference as ref
import wz_layout

SDK14 = "5fa84a9b2f723a5e9337ad79dc2ad741fc98fe2d"
CHANGES = {
    "btctrler": "d98f2ad9d483cd2c103cab56c2760162edf92cc451a04e5668af02a590c95cb3",
    "btstack": "24e99a6d63960e1b1b24b88980bc0ce37521c272bba9bcee71a47a9860b237e0",
    "wl_rf_common": "09a0812bcbd36f3b8cc6c897db133bea9bdf8cea652ddbcfadacd94ec4240599",
    "crypto_toolbox_Osize": "9757a8acbfda785ee39b51721fbfe55f5eed29a8b3c12a9c6fa769856b5e7ac6",
    "lib_ccm_aes": "5dbd07a1e10e58db2fbaa712e9617837a170d809a7063415b55dc1639d1e0c1e",
    "system": "e04d5bfcfec86699e1517f5c45a817a605489b1726e828748dca0ee123f537ee",
    "cpu": "3d3e0876e21afe2c9cb7de713378d3802b1d0f544a1787f07e982269a0e7e67d",
}

# Keep the integrated checkout clean. Override only these archives in the
# standalone build process so the remaining production pins still apply.
STANDALONE = """
import json, sys
sys.path.insert(0, "tools")
import build_headphone as bh
pins = json.loads(sys.argv.pop(1))
if pins.keys() - bh.ble_libs.PINS.keys():
    sys.exit("Unexpected radio pin table")
bh.ble_libs.PINS.update(pins)
raise SystemExit(bh.main())
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    profile = parser.add_mutually_exclusive_group()
    profile.add_argument("--wifi", action="store_true", help="committed HEAD, Wi-Fi and Classic headphones")
    profile.add_argument("--classic", action="store_true", help="committed HEAD, BLE and Classic headphones")
    parser.add_argument("--control", action="store_true", help="use the unmodified 1.2.13 radio pins and Git checkout")
    args = parser.parse_args()
    current = args.wifi or args.classic
    revision = ref.git(ref.ROOT, "rev-parse", "HEAD").decode().strip() if current else ref.WZ26
    sdk_revision = ref.RADIO if args.control else SDK14
    tc, pack, candidate = (Path(os.environ[k]).resolve(strict=True)
                            for k in ("JIELI_TOOLCHAIN", "AC79_SDK", "AC79_BT_SDK"))
    ref.verify(tc, ref.TC)
    ref.verify(pack / "cpu/wl82/tools", ref.PACK)
    run = Path(tempfile.mkdtemp(prefix="wz-sdk14-"))
    print(f"Probe directory {run}", flush=True)
    print(f"Firmware {revision}, radio {sdk_revision}", flush=True)
    work = run / "src"
    ref.git(ref.ROOT, "clone", "--quiet", "--no-checkout", "--shared", str(ref.ROOT), str(work))
    ref.git(work, "-c", "core.autocrlf=false", "checkout", "--quiet", "--detach", revision)
    if ref.git(work, "rev-parse", "drum-v1.0.1^{commit}").decode().strip() != ref.UPDATE_REF:
        sys.exit("Unexpected drum-v1.0.1 reference")
    ref.radio_tree(candidate, run / "sdk", sdk_revision)
    pins = {"cpu/wl82/liba/" + name + ".a": sha for name, sha in CHANGES.items()}
    if not args.control:
        ref.verify(run / "sdk", pins)
    # Exclude inherited package, compiler override and development switches.
    env = dict(PATH=os.environ["PATH"], HOME=str(Path.home()), LC_ALL="C.UTF-8",
               PYTHONUNBUFFERED="1", JIELI_TOOLCHAIN=str(tc), AC79_SDK=str(pack),
               AC79_BT_SDK=str(run / "sdk"), FELUCCA_BLE="1")
    # WZ26 predates the portable check. For current profiles test exactly
    # the committed probe, headers and constants used in the detached tree.
    probe = (work if current else ref.ROOT) / "tools/ble_libs.py"
    subprocess.run([sys.executable, probe, "check-abi"], cwd=probe.parent.parent, env=env, check=True)
    if current:
        overrides = json.dumps({} if args.control else pins)
        commands = [["-c", STANDALONE, overrides, "--standalone"] + (["--wifi"] if args.wifi else [])]
    else:
        # Frozen WZ26 has two build processes. Retain its detached-only
        # substitution for the downstream open LLVM comparison.
        if not args.control:
            libs = work / "tools/ble_libs.py"
            source = libs.read_text()
            marker = "def sha(p):"
            if source.count(marker) != 1:
                sys.exit("Unexpected WZ26 pin table")
            libs.write_text(source.replace(marker, "PINS.update(" + repr(pins) + ")\n\n" + marker))
        commands = [["tools/build.py"], ["-c", ref.HEADPHONE_BUILD]]
    for command in commands:
        subprocess.run([sys.executable, *command], cwd=work, env=env, check=True)
    ref.verify(work / "build", {"loader/ota.bin": ref.OUTPUTS["loader/ota.bin"]})
    if any((work / "build").rglob("*.fwsc")):
        sys.exit("Unexpected installer in probe output")
    if current:
        if ref.git(work, "status", "--porcelain", "--untracked-files=no"):
            sys.exit("Probe changed tracked files")
        link_map, = (work / "build").glob("headphone-session-*/fit.map")
        ram = wz_layout.memory(link_map.read_text())
        print("RAM headroom:", ram["remaining_after_reserves"], "Classic DMA margin:", ram["classic_dma_margin"])
    print("Loader identity verified. No installer produced.")


if __name__ == "__main__":
    main()

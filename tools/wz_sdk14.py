#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""C2. Test the 1.2.14 SDK in a detached WZ26 checkout. Never make an installer."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import wz_reference as ref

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


def main():
    tc, pack, candidate = (Path(os.environ[k]).resolve(strict=True)
                            for k in ("JIELI_TOOLCHAIN", "AC79_SDK", "AC79_BT_SDK"))
    ref.verify(tc, ref.TC)
    ref.verify(pack / "cpu/wl82/tools", ref.PACK)
    run = Path(tempfile.mkdtemp(prefix="wz-sdk14-"))
    print(f"Probe directory {run}", flush=True)
    work = run / "src"
    ref.git(ref.ROOT, "clone", "--quiet", "--no-checkout", "--shared", str(ref.ROOT), str(work))
    ref.git(work, "-c", "core.autocrlf=false", "checkout", "--quiet", "--detach", ref.WZ26)
    ref.radio_tree(candidate, run / "sdk", SDK14)
    pins = {"cpu/wl82/liba/" + name + ".a": sha for name, sha in CHANGES.items()}
    ref.verify(run / "sdk", pins)
    env = {**os.environ, "JIELI_TOOLCHAIN": str(tc), "AC79_SDK": str(pack),
           "AC79_BT_SDK": str(run / "sdk"), "FELUCCA_BLE": "1"}
    # Run the portable header check independently from the WZ26 source.
    subprocess.run([sys.executable, ref.ROOT / "tools/ble_libs.py", "check-abi"], env=env, check=True)
    libs = work / "tools/ble_libs.py"
    source = libs.read_text()
    marker = "def sha(p):"
    if source.count(marker) != 1:
        sys.exit("Unexpected WZ26 pin table")
    libs.write_text(source.replace(marker, "PINS.update(" + repr(pins) + ")\n\n" + marker))
    for args in (["tools/build.py"], ["-c", ref.HEADPHONE_BUILD]):
        subprocess.run([sys.executable, *args], cwd=work, env=env, check=True)
    ref.verify(work / "build", {"loader/ota.bin": ref.OUTPUTS["loader/ota.bin"]})


if __name__ == "__main__":
    main()

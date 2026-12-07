#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compare vendor LTO flags on a completed Wi-Fi build. Never issue a package."""
from pathlib import Path
from hashlib import sha256
import subprocess
import sys
import tempfile

import ble_libs
import build
import check_ble_boot
import check_update_path


def main():
    from build_headphone import WIFI_EDITION
    out = build.OUT / ("headphone-session-" + WIFI_EDITION.lower())
    tc = build.toolchain() / "pi32v2/bin"
    libs = ble_libs.libs()
    energy = ble_libs.SDK / "cpu/wl82/liba/lib_sbc_eng.a"
    if sha256(energy.read_bytes()).hexdigest() != "b17bb8872b47b1e1c68025b9a5308ddd9f4e9fd90a98ad5a2f5fdbdb49d29df3":
        raise SystemExit("lib_sbc_eng.a differs from the pinned SDK")
    reference = build.tc("common/bin/objdump", "-d", out / "reference.elf")
    selected = check_update_path.render(check_update_path.selected(check_update_path.functions(reference)))
    cases = {
        "original": {}, "inline-200": {"inline-threshold": "-200"},
        "inline-5": {"inline-threshold": "-5"}, "inline0": {"inline-threshold": "0"},
        "itblock": {"pi32v2-always-use-itblock": "true"},
        "tail2": {"tail-merge-size": "2"},
        "tail3": {"tail-merge-size": "3"},
        "merge": {"enable-global-merge": "true"},
        "loop": {"pi32v2-enable-djnz-peephole-opt": "true"},
        "tailcall": {"pi32v2-tailcall-opt": "true"},
        "indexed": {"pi32v2-indexed-ldst": "true"},
        "lo-reg": {"pi32v2-use-free-low-reg": "true"},
        "no-pack": {"pi32v2-parallel-pack": "false"},
        "late": {"pi32v2-late-peephole": "true"},
        "sched0": {"pi32v2-sched-type": "0"},
        "sched1": {"pi32v2-sched-type": "1"},
        "sched2": {"pi32v2-sched-type": "2"},
        "sched3": {"pi32v2-sched-type": "3"},
        "O1": {}, "O3": {},
        "sections": {"function-sections": "true", "data-sections": "true"},
        "const": {"global-merge-on-const": "true"},
        "spill": {"split-spill-mode": "size"},
        "many": {"pi32v2-use-many-globals": "true"},
        "diamond": {"pi32v2-use-diamondrev": "true"},
        "type": {"pi32v2-type-opt": "true"},
        "small": {"pi32v2-sched-type": "3", "inline-threshold": "-5", "split-spill-mode": "size"},
    }
    original = (out / "felucca.bin").read_bytes()
    wanted = set(sys.argv[1:])
    if wanted - cases.keys():
        raise SystemExit("unknown cases: " + ", ".join(sorted(wanted - cases.keys())))
    defaults = {"inline-threshold": "-40", "pi32v2-large-program": "true",
                "pi32v2-always-use-itblock": "false", "pi32v2-enable-rep-memop": "true",
                "tail-merge-size": "1", "dont-used-symbol-list": ",".join(ble_libs.LOG_FUNCS)}
    with tempfile.TemporaryDirectory(prefix="radio-link-", dir=build.OUT) as tmp:
        dest = Path(tmp)
        members = ble_libs.members(dest)
        for name, changes in cases.items():
            if wanted and name != "original" and name not in wanted:
                continue
            options = [f"--plugin-opt=-{k}={v}" for k, v in (defaults | changes).items()]
            if name.startswith("O"):
                options.append("--plugin-opt=" + name)
            cmd = [tc / "ld", "--plugin", tc / "LLVMgold.so", "--plugin-opt=mcpu=r3", *options,
                   "--orphan-handling=error", "-e", "_start", "--gc-sections", "--wrap=memcpy",
                   "-Map", dest / "fit.map", "-T", out / "fit.ld",
                   *(build.OUT / (n + ".o") for n in ("crt0", "fm1_vec", "fm1_isr", "fm1_ctx")),
                   *(out / (n + ".o") for n in ("lib_btctrler_config", "bt_profile_config", "headphone_radio",
                                                "wz_wifi", "felucca", "ble", "headphone_audio", "sbc", "bits")),
                   build.OUT / "blecfg/ble_lto_stubs.o", *members, "--start-group", energy, *libs,
                   "--end-group", "-o", dest / "fit.elf"]
            result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            if result.returncode:
                if name == "original":
                    raise SystemExit(result.stdout)
                print(name, "unsupported or link failed", result.stdout[-240:], flush=True)
                continue
            image, symbols, dis, rt = build.app_image(dest / "fit.elf", dest)
            if name == "original" and image != original:
                raise SystemExit("The baseline did not reproduce. Rebuild with the same pinned inputs.")
            errors, _ = build.check(image, symbols, dis, rt, ble=True)
            errors += check_update_path.compare(dis, selected) + check_ble_boot.reachable_starts(dis)
            print(name, len(image), len(image) - len(original), errors or "static checks passed", flush=True)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""V2 size experiment: relink the Wi-Fi edition with fm1-base's independent Bluetooth stack in place of JieLi's.

    make wifi-vendor                                # the reference build this compares against
    python3 tools/wz_radio.py --fetch --only suites    # pinned fm1-base and felucca-bsp, and their host suites
    python3 tools/wz_vendor_replace.py [--open-crypto]

Reuses the release link's inputs from build/headphone-session-wz1.0-rc1/fit.map. felucca.o, wz_wifi.o and startup
objects stay byte-identical. The radio module (ble.o, headphone_radio.o, headphone_audio.o, Google SBC and the SDK
configuration objects) is replaced by experiments/own-radio/wz_own_radio.c compiled with fm1-base's radio unit, and
JieLi's Bluetooth archives leave the link. The Classic ACL pool reservation that JieLi's controller needs leaves the
linker script. Prints net flash, static RAM and pool against the control relink and writes an ELF and map under
build/vendor-replace/. The result is a size measurement only: it is never packaged, flashed or qualified.
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

import ble_libs
import build
import check_ble_boot
import check_update_path
import wz_radio
from build_headphone import WIFI_EDITION

OUT = build.OUT / ("headphone-session-" + WIFI_EDITION.lower())
WORK = build.OUT / "vendor-replace"
FLASH = (".text", ".ram_text", ".data")
ADAPTER = build.SRC / "experiments/own-radio/wz_own_radio.c"
# The radio module and what only it needs. felucca.o, wz_wifi.o and the startup objects stay.
REPLACED = {"ble.o", "headphone_radio.o", "headphone_audio.o", "sbc.o", "bits.o", "lib_btctrler_config.o",
            "bt_profile_config.o", "ble_lto_stubs.o", "lbuf.c.o", "circular_buf.c.o", "wlc.c.o", "encryption.c.o",
            "btctrler.a", "btstack.a", "wl_rf_common.a", "lib_ccm_aes.a", "lib_sbc_eng.a"}
CLASSIC_POOLS = """
        _classic_dma_start = .;
        *(.bd_base) *(.bredr_rxtx_bulk)
        acl_tx_pool = .; *(.bredr_tx_bulk) . = acl_tx_pool + 10752; acl_tx_pool_end = .;
        acl_rx_pool = .; *(.bredr_rx_bulk) . = acl_rx_pool + 17808; acl_rx_pool_end = .;
        ASSERT(acl_tx_pool > _classic_dma_start, "missing Classic controller base");
        ASSERT(acl_rx_pool_end - _classic_dma_start <= 0x7fff, "Classic ACL buffers exceed 15-bit DMA window");"""


def sections(elf):
    listing = subprocess.check_output(["readelf", "-SW", elf], text=True)
    return {name: int(size, 16) for name, size in
            re.findall(r"\[\s*\d+\]\s+(\.\S+)\s+(?:PROGBITS|NOBITS)\s+\w+\s+\w+\s+(\w+)", listing)}


def measure(elf):
    s = sections(elf)
    return {"flash": sum(s.get(n, 0) for n in FLASH), "static": s.get(".data", 0) + s.get(".bss", 0),
            "pool": s.get(".pool", 0) + s.get(".pool_own", 0), "ram_text": s.get(".ram_text", 0), "ram_bss": s.get(".ram_bss", 0)}


def link_inputs():
    files = []
    for line in (OUT / "fit.map").read_text().splitlines():
        if line in ("START GROUP", "END GROUP"):
            files.append("--" + line.lower().replace(" ", "-"))
        elif line.startswith("LOAD ") and not re.search(r"lto-llvm-[\w-]+\.o$", line):
            files.append(line[5:])
    if not files:
        raise SystemExit("run make wifi-vendor first")
    return files


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--open-crypto", action="store_true",
                    help="V4: guided pairing's SHA-256 and HMAC from fm1-base too, so crypto_toolbox_Osize.a leaves")
    args = ap.parse_args()
    for path in (wz_radio.BASE, wz_radio.BASE / "bsp"):
        wz_radio.source(path, False)
    WORK.mkdir(parents=True, exist_ok=True)
    tools = build.toolchain() / "pi32v2/bin"
    base = wz_radio.BASE
    gen = WORK / "gen"
    gen.mkdir(exist_ok=True)
    (gen / "ble_rf_tables.h").write_bytes((base / "bsp/chip/ble_rf_tables_v15.h").read_bytes())
    obj = WORK / "wz_own_radio.o"
    # fm1-base's own flags for the unity build (tools/build.py CFLAGS, FPU), at -Oz like WZ's radio module
    subprocess.run([tools / "clang", "-target", "pi32v2", "-mcpu=r3", "-mfprev1", "-ffp-contract=off", "-Oz",
                    "-ffunction-sections", "-fdata-sections", "-fno-builtin", "-Wall", "-Wno-unused-function",
                    "-mllvm", "-pi32v2-large-program=true",
                    "-DFM1_IRQ_DEFS=0", "-DBLE_DIAG=0", "-DFM1B_BLE=1", "-DFM1B_BLE_OWN=1", "-DFM1B_BT_AUDIO=1", "-DFM1_RF_WIFI_IQ=1",
                    "-DWZ_WIFI_SESSION=1", "-DFELUCCA_HEADPHONE_AUDIO=1", "-DFELUCCA_BLE=1",
                    f"-DWZ_OWN_CRYPTO={int(args.open_crypto)}",
                    *(f"-I{base / d}" for d in ("bsp/chip", "bsp/boards/fm1", "device", "include", "lib", "bt/ble",
                                                 "bt/br")),
                    f"-I{gen}", f"-I{build.FW / 'src'}", "-c", ADAPTER, "-o", obj], check=True)
    script = (OUT / "fit.ld").read_text()
    if script.count(CLASSIC_POOLS) != 1:
        raise SystemExit("the Classic pool layout in fit.ld changed")
    script = script.replace(CLASSIC_POOLS, "")
    # radio.c's crash-surviving log (1,280 B of .noinit) has no room in WZ's NOINIT: the pool, cleared at boot
    if script.count("*(.*_bulk) *(.pool*)") != 1:
        raise SystemExit("the pool rule in fit.ld changed")
    script = script.replace("*(.*_bulk) *(.pool*)", "*(.*_bulk) *(.pool*) *wz_own_radio.o(.noinit*)")
    # the SBC encoder's state (bt_acl.c ba_sbc, CPU only, set up per stream) joins the link state in the pool, ahead
    # of .pool so .bss does not take it: WZ's static RAM gate
    if script.count("    .bss (NOLOAD) : {") != 1:
        raise SystemExit("the .bss rule in fit.ld changed")
    (WORK / "own.ld").write_text(script.replace("    .bss (NOLOAD) : {", "    .pool_own (NOLOAD) : "
                                                "{ *wz_own_radio.o(.bss.ba_sbc) } > POOL\n    .bss (NOLOAD) : {"))
    linker = [tools / "ld", "--plugin", tools / "LLVMgold.so", "--plugin-opt=mcpu=r3",
              "--plugin-opt=-inline-threshold=-40", "--plugin-opt=-pi32v2-large-program=true",
              "--plugin-opt=-pi32v2-always-use-itblock=false", "--plugin-opt=-pi32v2-enable-rep-memop=true",
              "--plugin-opt=-tail-merge-size=1", "--plugin-opt=-dont-used-symbol-list=" + ",".join(ble_libs.LOG_FUNCS),
              "--orphan-handling=error", "-e", "_start", "--gc-sections", "--wrap=memcpy"]
    inputs = link_inputs()
    control = WORK / "control.elf"
    subprocess.run([*linker, "-T", OUT / "fit.ld", *inputs, "-o", control], check=True)
    reference = measure(OUT / "fit.elf")
    if measure(control) != reference:
        raise SystemExit("the control relink differs from make wifi-vendor")
    replaced = REPLACED | ({"crypto_toolbox_Osize.a"} if args.open_crypto else set())
    kept = [f for f in inputs if Path(f).name not in replaced]
    own = WORK / "own.elf"
    proc = subprocess.run([*linker, "-Map", WORK / "own.map", "-T", WORK / "own.ld", *kept[:4], obj, *kept[4:],
                           "-o", own], capture_output=True, text=True)
    (WORK / "own.log").write_text(proc.stdout + proc.stderr)
    if proc.returncode:
        print(proc.stderr)
        undefined = sorted(set(re.findall(r"undefined reference to `([^']+)'", proc.stderr)))
        if undefined:
            print("blocked: unresolved " + ", ".join(undefined))
        return 1
    result = measure(own)
    print(f"{'':24} {'flash':>9} {'static':>8} {'pool':>8} {'ram_text':>9}")
    for label, m in (("vendor Bluetooth", reference), ("fm1-base Bluetooth", result)):
        print(f"{label:24} {m['flash']:>9,} {m['static']:>8,} {m['pool']:>8,} {m['ram_text']:>9,}")
    print(f"{'net change':24} {result['flash'] - reference['flash']:>+9,} {result['static'] - reference['static']:>+8,} "
          f"{result['pool'] - reference['pool']:>+8,} {result['ram_text'] - reference['ram_text']:>+9,}")
    head = (WORK / "own.map").read_text().split("\nAllocating common symbols")[0].split("\nDiscarded input")[0]
    pulled = sorted(set(re.findall(r"^\S*/([^/(]+\.a)\(([^)]+)\)$", head, re.M)))
    print("vendor archive members still linked: " + (", ".join(f"{a}({m})" for a, m in pulled) or "none"))
    print(f"application room: {581564 - result['flash']:,} B of 581,564 (vendor: {581564 - reference['flash']:,} B)")
    # the release image checks build_headphone.py runs (entry, ROM references, RAM code reach, RAM gate)
    img, syms, dis, rt = build.app_image(own, WORK)
    errors, notes = build.check(img, syms, dis, rt, ble=True)
    # gate 3 (no Bluetooth start reachable at boot) and the update path against the release's core-only reference
    errors += check_ble_boot.reachable_starts(dis)
    ref_dis = build.tc("common/bin/objdump", "-d", OUT / "reference.elf")
    selected = check_update_path.selected(check_update_path.functions(ref_dis))
    errors += check_update_path.compare(dis, check_update_path.render(selected))
    notes.append(f"update reference compared ({len(selected)} functions); Bluetooth boot gate checked")
    for line in notes + errors:
        print(line)
    if len(img) != result["flash"]:
        errors.append("extracted image length differs from the ELF sections")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())

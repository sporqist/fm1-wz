#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build the common eight-track FM-1 firmware with FM-Link and local A2DP.

Run on Linux after a normal FELUCCA_BLE build. The included Google SBC
sources are based on 6e505650145c9973d08a0bdd5e5f5e1914305e40
with the local signed subband scaling fix included in the pins.
The host test also writes the local encoder's output to the build folder.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

import ble_libs
import build
import check_ble_boot
import check_update_path
import fm1pkg_make
import gen_font
import gen_tables
import pack_factory_samples
import pack_model_edits
import vendor_trim


EDITION = "WZ26"
WIFI_EDITION = "WZ1.0-RC1"
OUT = build.OUT / ("headphone-session-" + EDITION.lower())
PINS = {
    "include/sbc.h": "12ead46db002be85ba056d350741957e44d14a2013860cb81d3d40468e366aa6",
    "src/bits.h": "8786c84e45c8eb61ec2ee8982fb3b3c4b73f6337ff95e5e3690c6bdadb7815ce",
    "src/bits.c": "ae160429162aa0db88700380da030b943da48259b3ee31057abf9840fbc12b24",
    "src/sbc.c": "09492a320a6ad230e2584834710dcaf86a2b7cd4b30b3390f66be00f3dc3d460",
}


def host_test(codec, sources, sanitize=False):
    cc = [os.environ.get("CC", "cc"), "-O2"]
    if sanitize:
        cc += ["-fsanitize=address", "-fno-omit-frame-pointer"]
    lcd = OUT / "lcd-audio-yield-test"
    subprocess.run([*cc, "tests/lcd_audio_yield_test.c", "-o", lcd], check=True)
    subprocess.run([lcd], check=True)
    sine = OUT / "sine-test"
    subprocess.run([*cc, "-D__PI32V2__", "-DFELUCCA_HEADPHONE_AUDIO=1",
                    "-I" + str(OUT), "tests/sine_table_test.c", "-lm", "-o", sine], check=True)
    subprocess.run([sine], check=True)
    factory = OUT / "factory-test"
    subprocess.run([*cc, "-Wno-int-to-pointer-cast", "-I" + str(OUT),
                    "-Ibuild/gen", "-Ifirmware/src", "tests/packed_factory_test.c", "-lm", "-o", factory], check=True)
    subprocess.run([factory], check=True)
    edit_outputs = []
    for packed in (0, 1):
        edits = OUT / f"model-edits-{packed}"
        subprocess.run([*cc, "-Wno-int-to-pointer-cast", "-DFELUCCA_HEADPHONE_AUDIO=1",
                        f"-DFELUCCA_PACK_MODEL_EDITS={packed}", "-I" + str(OUT), "-Ibuild/gen", "-Ifirmware/src",
                        "tests/model_edits_test.c", "-lm", "-o", edits], check=True)
        edit_outputs.append(subprocess.check_output([edits]))
    if edit_outputs[0] != edit_outputs[1]:
        raise SystemExit("packed model parameters differ from the original descriptors")
    print("Packed model parameters match the original descriptors")
    executable = OUT / "audio-isr-test"
    subprocess.run([*cc, "-Wno-int-to-pointer-cast", "-DFELUCCA_HEADPHONE_AUDIO=1",
                    "-DFELUCCA_COMPACT_DIAGNOSTICS=1", "-I" + str(OUT), "-Ibuild/gen", "-Ifirmware/src", "-I" + str(codec / "include"), "tests/audio_isr_test.c",
                    *sources, "-lm", "-o", executable], check=True)
    subprocess.run([executable], env={**os.environ, "HEADPHONE_SBC_CAPTURE": str(OUT / "mix.sbc")}, check=True)
    queue = OUT / "headphone-queue-test"
    subprocess.run([*cc, "-I" + str(codec / "include"), "tests/wz_audio_queue.c",
                    *sources[1:], "-o", queue], check=True)
    subprocess.run([queue], check=True)


def sdk_config(wifi=False):
    header = (build.FW / "src/ble/sdkcfg/app_config.h").read_text()
    settings = {"TCFG_USER_BT_CLASSIC_ENABLE": 1, "TCFG_USER_EMITTER_ENABLE": 1,
                       "TRANS_MULTI_BLE_MASTER_NUMS": 1, "TRANS_MULTI_BLE_SLAVE_NUMS": 1}
    if wifi:
        settings.update(TCFG_USER_BLE_ENABLE=0, TRANS_MULTI_BLE_EN=0)
    for key, value in settings.items():
        header, n = re.subn(r"(#define " + key + r"\s+)\d+", r"\g<1>" + str(value), header)
        if n != 1:
            raise SystemExit(f"missing radio config {key}")
    (OUT / "app_config.h").write_text("#define APP_PRIVATE_PROFILE_CFG 1\n" + header)
    (OUT / "lib_profile_cfg.h").write_text(
        '#include "btcontroller_modules.h"\n#define USER_SUPPORT_PROFILE_A2DP 1\n'
        '#define USER_SUPPORT_PROFILE_AVCTP 1\n'
        '#define TCFG_BLE_DEMO_SELECT 1\n#define DEF_BLE_DEMO_ADV 4\n')
    objects = []
    flags = [f.replace("-I/sdk/", f"-I{ble_libs.SDK}/") for f in ble_libs.SDK_CFLAGS]
    includes = [ble_libs.SDK / "include_lib" / d for d in
                ("", "system/generic", "system", "driver/cpu/wl82", "driver", "btstack", "utils")]
    test = OUT / "radio-test"
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-D__GCC_PI32V2__", "-DCONFIG_CPU_WL82",
                    *("-I" + str(d) for d in includes), "tests/headphone_radio_test.c", "-o", test], check=True)
    subprocess.run([test], check=True)
    if wifi:
        subprocess.run([os.environ.get("CC", "cc"), "-O2", "-D__GCC_PI32V2__", "-DCONFIG_CPU_WL82",
                        *("-I" + str(d) for d in includes), "tests/wz_phones_radio.c", "-o", test], check=True)
        subprocess.run([test], check=True)
    for source in ble_libs.SDK_CONFIG_SOURCES:
        path = ble_libs.SDK / source
        dest = OUT / (path.stem + ".o")
        if path.name == "lib_btctrler_config.c":
            # Media only. No hands-free voice links or factory radio tests.
            config = path.read_text()
            for key in ("CONFIG_TEST_DUT_CODE", "CONFIG_TEST_FCC_CODE", "CONFIG_LMP_MASTER_ESCO_ENABLE"):
                config, count = re.subn(r"(const int " + key + r"\s*=\s*)1;", r"\g<1>0;", config)
                if count != 1:
                    raise SystemExit(f"unexpected controller config for {key}")
            path = OUT / path.name
            path.write_text(config)
        elif path.name == "bt_profile_config.c":
            # No HFP, so no three-way-call commands (multi_bd.c).
            config, count = re.subn(r"(const u8 more_hfp_cmd_support\s*=\s*)1;", r"\g<1>0;", path.read_text())
            if count != 1:
                raise SystemExit("unexpected profile config for more_hfp_cmd_support")
            path = OUT / path.name
            path.write_text(config)
        build.tc("cc", "-I" + str(OUT), *flags, "-c", str(path), "-o", dest)
        objects.append(dest)
    radio = OUT / "headphone_radio.o"
    build.tc("cc", "-I" + str(OUT), *flags, *(["-DWZ_WIFI_SESSION=1"] if wifi else []),
             "-ffunction-sections", "-fdata-sections", "-c",
             build.FW / "src/ble/headphone_radio.c", "-o", radio)
    objects.append(radio)
    trim = OUT / "vendor_trim.o"
    build.tc("cc", "-I" + str(OUT), *flags, "-c", build.SRC / vendor_trim.SOURCE, "-o", trim)
    objects.append(trim)
    return objects


def codec_defines(src, wifi):
    return ["-DWZ_WIFI_SESSION=1"] if wifi and src.name == "headphone_audio.c" else []


def measure(codec, sources, energy, package, audio_profile=False, codec_opt="Oz", wifi=False):
    if build.use_docker():
        raise SystemExit("the headphone fit experiment needs the native Linux JieLi toolchain")
    sdk_archives = ble_libs.libs()
    if hashlib.sha256(energy.read_bytes()).hexdigest() != "b17bb8872b47b1e1c68025b9a5308ddd9f4e9fd90a98ad5a2f5fdbdb49d29df3":
        raise SystemExit("lib_sbc_eng.a differs from the pinned SDK")
    objects = sdk_config(wifi)
    flags = ["-Oz", "-flto", "-ffunction-sections", "-fdata-sections", "-fno-builtin",
             "-DFELUCCA_COMPACT_DIAGNOSTICS=1", "-DFELUCCA_BLE=1", "-DFELUCCA_HEADPHONE_AUDIO=1",
             "-DBLE_CONSOLE=0", f'-DFELUCCA_ID="{build.PRODUCT}"',
             f'-DFELUCCA_VERSION="{build.drum_version.firmware_string(build.drum_version.read())}-{EDITION}"',
             "-Ifirmware/src", "-Ifirmware/hal", "-I" + str(OUT), "-Ibuild/gen"]
    if audio_profile:
        flags.append("-DFELUCCA_AUDIO_PROFILE=1")
    commands = []
    if wifi:
        flags.append("-DWZ_WIFI_SESSION=1")
        dest = OUT / "wz_wifi.o"
        commands.append(("cc", *[f for f in flags if f != "-flto"], "-mllvm", "-pi32v2-large-program=true", "-DFM1B_WIFI_AP=1", *os.environ.get("WZ_WIFI_DEFS", "").split(), "-Ifirmware/third_party/fm1_wifi",
                         "-I" + str(ble_libs.SDK / "include_lib/newlib/include"), "-c",
                         build.FW / "src/wifi/wz_wifi.c", "-o", dest))
        objects.append(dest)
    for src in ("felucca", "ble/ble"):
        dest = OUT / (Path(src).stem + ".o")
        extra = ["-mllvm", "-pi32v2-large-program=true"] if src == "ble/ble" else []
        # A native core is required for the release's update-path comparison:
        # link this exact object again against an empty radio.
        unit_flags = [f for f in flags if f != "-flto"] if src == "felucca" else flags
        if src == "felucca":
            unit_flags += ["-DFELUCCA_PACK_MODEL_EDITS=1", "-Werror=bitfield-constant-conversion", "-mllvm", "-enable-global-merge=true",
                           "-mllvm", "-inline-threshold=0", "-mllvm", "-pi32v2-enable-rep-memop=true",
                           "-mllvm", "-tail-merge-size=1"]
        else:
            unit_flags += ["-mllvm", "-enable-global-merge=false"]
        commands.append(("cc", *unit_flags, *extra, "-c", build.FW / "src" / (src + ".c"), "-o", dest))
        objects.append(dest)
    for src in sources:
        dest = OUT / (src.stem + ".o")
        commands.append(("cc", "-" + codec_opt, *codec_defines(src, wifi),
                 "-ffunction-sections", "-fdata-sections", "-mllvm", "-pi32v2-large-program=true", "-I" + str(codec / "include"),
                 "-I" + str(ble_libs.SDK / "include_lib/newlib/include"), "-c", str(src), "-o", dest))
        objects.append(dest)
    build.tc_all(*commands)
    # AC79 btctler_lib_bss.ld keeps both ACL pools in the 15-bit DMA window
    # based at bd_base. Emitter mode uses the nominal RX pool for transmit.
    script = (build.FW / "app_ble.ld").read_text()
    old = "acl_tx_pool = .; acl_tx_pool_end = .; acl_rx_pool = .; acl_rx_pool_end = .;"
    controller = "*(.bd_base) *(.*_bulk)"
    pool = "_pool_start = .;"
    if any(script.count(marker) != 1 for marker in (old, controller, pool)):
        raise SystemExit("the linker layout changed")
    script = script.replace(old, "").replace(controller, "").replace(pool, pool + """
        _classic_dma_start = .;
        *(.bd_base) *(.bredr_rxtx_bulk)
        acl_tx_pool = .; *(.bredr_tx_bulk) . = acl_tx_pool + 10752; acl_tx_pool_end = .;
        acl_rx_pool = .; *(.bredr_rx_bulk) . = acl_rx_pool + 17808; acl_rx_pool_end = .;
        ASSERT(acl_tx_pool > _classic_dma_start, "missing Classic controller base");
        ASSERT(acl_rx_pool_end - _classic_dma_start <= 0x7fff, "Classic ACL buffers exceed 15-bit DMA window");
        *(.*_bulk)""")
    linker = OUT / "fit.ld"
    if wifi:
        for name, size in (("wz_wifi_tx_dma", 600), ("wz_wifi_rx_dma", 1036)):
            script += (f'\nASSERT({name} >= 0x01c08000 && {name} + {size} <= 0x01c20000, '
                       f'"{name} outside Wi-Fi DMA memory");\n')
    linker.write_text(script)
    tc = build.toolchain() / "pi32v2/bin"
    cmd = [tc / "ld", "--plugin", tc / "LLVMgold.so", "--plugin-opt=mcpu=r3", "--plugin-opt=-inline-threshold=-40",
           "--plugin-opt=-pi32v2-large-program=true", "--plugin-opt=-pi32v2-always-use-itblock=false",
           "--plugin-opt=-pi32v2-enable-rep-memop=true", "--plugin-opt=-tail-merge-size=1",
           "--plugin-opt=-dont-used-symbol-list=" + ",".join(ble_libs.LOG_FUNCS), "--orphan-handling=error",
           "-e", "_start", "--gc-sections", "--wrap=memcpy", "-Map", OUT / "fit.map", "-T", linker,
           *(build.OUT / (n + ".o") for n in ("crt0", "fm1_vec", "fm1_isr", "fm1_ctx")), *objects,
           build.OUT / "blecfg/ble_lto_stubs.o", *ble_libs.members(OUT),
           "--start-group", energy,
           *sdk_archives, "--end-group", "-o", OUT / "fit.elf"]
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    (OUT / "fit.log").write_text(result.stdout)
    print(result.stdout, end="")
    if result.returncode:
        return result.returncode
    stub = OUT / "ble_stub.o"
    build.tc("cc", "-Oz", "-fno-builtin", "-Ifirmware/src", "-DFELUCCA_HEADPHONE_AUDIO=1", "-DBLE_CONSOLE=0",
             *(["-DWZ_WIFI_SESSION=1"] if wifi else []), "-c", build.FW / "src/ble/ble_stub.c", "-o", stub)
    ref = OUT / "reference.elf"
    # Even the core-only reference contains the BLE core's .ram_bss. Use
    # its actual memory map so that bank stays in RAMTEXT in both links.
    build.tc("pi32v2/bin/ld", "--gc-sections", "-e", "_start", "-T", build.FW / "app_ble.ld",
             *(build.OUT / (n + ".o") for n in ("crt0", "fm1_vec", "fm1_isr")), OUT / "felucca.o", stub, "-o", ref)
    ref_dis = build.tc("common/bin/objdump", "-d", ref)
    img, syms, dis, rt = build.app_image(OUT / "fit.elf", OUT)
    errors, notes = build.check(img, syms, dis, rt, ble=True)
    errors += build.mmio_check() + check_update_path.source_errors(check_update_path.last_release())
    selected = check_update_path.selected(check_update_path.functions(ref_dis))
    errors += check_update_path.compare(dis, check_update_path.render(selected))
    errors += check_ble_boot.reachable_starts(dis)
    linked = (OUT / "fit.map").read_text()
    errors += vendor_trim.errors(linked, syms)
    errors += ["unplaced radio RAM code: " + s for s in set(re.findall(r"^\s*(\.\S*ram_code\S*)", linked, re.M))
               - {".volatile_ram_code", ".bt_updata_ram_code"}]
    errors += ["10-channel USB audio linked"] if re.search(r"\s(?:uac8_service|ua8_ring|usb_mode_service|usbaud|usb8_tap)$", syms, re.M) else []
    loader = (build.LDR / "ota.bin").read_bytes()
    if hashlib.sha256(loader).hexdigest() != build.loader_pin():
        errors.append("loader hash differs from the pinned update loader")
    for note in notes + errors:
        print(note)
    if errors:
        return 1
    print(f"Update reference matched ({len(selected)} functions); Bluetooth boot and loader checks passed")
    if package:
        path = OUT / f"Wanderzirkus-FM1-{EDITION}.fwsc"
        payload = fm1pkg_make.ufw(fm1pkg_make.flash_image(img, fm1pkg_make.KEY), loader, build.PRODUCT)
        temporary = path.with_suffix(".fwsc.tmp")
        temporary.write_bytes(payload)
        temporary.replace(path)
        digest = hashlib.sha256(payload).hexdigest()
        report = {
            "package": path.name,
            "sha256": digest,
            "firmware_bytes": len(img),
            "loader_sha256": hashlib.sha256(loader).hexdigest(),
            "target_compiler_sha256": hashlib.sha256((tc / "clang").read_bytes()).hexdigest(),
            "codec_optimization": codec_opt,
            "audio_profile": audio_profile,
            "source_commit": subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip(),
            "source_dirty": bool(subprocess.check_output(["git", "status", "--porcelain"])),
        }
        (OUT / "build-report.json").write_text(json.dumps(report, indent=2) + "\n")
        print(path, digest)
    return 0


def main():
    global OUT, EDITION
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--wifi", action="store_true", help="panel-paired WPA2 FM-Link with Classic headphones")
    parser.add_argument("--sanitize", action="store_true", help="run host checks with AddressSanitizer")
    parser.add_argument("--standalone", action="store_true", help="build loader and startup objects from source")
    parser.add_argument("--host-only", action="store_true")
    parser.add_argument("--package", action="store_true")
    parser.add_argument("--audio-profile", action="store_true", help="enable bounded DSP timing capture over USB")
    parser.add_argument("--codec-opt", choices=("Oz", "Os", "O2"), default="Oz",
                        help="optimization level for the SBC encoder translation units")
    parser.add_argument("--energy", type=Path, default=ble_libs.SDK / "cpu/wl82/liba/lib_sbc_eng.a")
    args = parser.parse_args()
    if args.wifi:
        EDITION = WIFI_EDITION
        OUT = OUT.with_name("headphone-session-" + EDITION.lower())
    if args.sanitize:
        if not args.host_only:
            parser.error("--sanitize requires --host-only")
        OUT = OUT.with_name(OUT.name + "-asan")
    if args.codec_opt != "Oz":
        OUT = OUT.with_name(OUT.name + "-codec-" + args.codec_opt)
    codec, energy = build.FW / "third_party/libsbc", args.energy.resolve()
    os.chdir(build.SRC)
    for name, pin in PINS.items():
        if hashlib.sha256((codec / name).read_bytes().replace(b"\r\n", b"\n")).hexdigest() != pin:
            raise SystemExit(f"unexpected SBC source: {name}")
    OUT.mkdir(exist_ok=True, parents=True)
    sources = [build.FW / "src/ble/headphone_audio.c", codec / "src/sbc.c", codec / "src/bits.c"]
    if args.standalone:
        for name, digest in build.SDK_SHA256.items():
            if hashlib.sha256(fm1pkg_make.sdk_file(name)).hexdigest() != digest:
                raise SystemExit(f"unexpected packaging SDK file: {name}")
        build.generate()
        build.build_loader()
        stubs = build.OUT / "blecfg"
        stubs.mkdir(exist_ok=True)
        build.tc_all(*build.startup_commands(),
                     ("cc", "-c", build.FW / "hal/fm1_ctx.S", "-o", build.OUT / "fm1_ctx.o"),
                     ("cc", "-mcpu=r3", "-Os", "-flto", "-Wall", "-c", build.SRC / ble_libs.LTO_STUBS,
                      "-o", stubs / "ble_lto_stubs.o"))
    gen_tables.main(OUT / "felucca_tables.h")
    gen_font.main(OUT / "felucca_font.h")
    pack_factory_samples.pack(build.OUT / "gen/felucca_samples.h", OUT / "felucca_samples.h")
    pack_model_edits.pack(build.FW / "src", OUT / "felucca_model_edits.h")
    host_test(codec, sources, args.sanitize)
    return 0 if args.host_only else measure(codec, sources, energy, args.package, args.audio_profile, args.codec_opt, args.wifi)


if __name__ == "__main__":
    raise SystemExit(main())

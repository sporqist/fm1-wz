# SPDX-License-Identifier: GPL-3.0-only
"""Repeat the Wi-Fi size experiments against an existing make wifi-vendor build."""
from pathlib import Path
import re
import subprocess
import tempfile

import ble_libs
import build

from build_headphone import WIFI_EDITION, codec_defines

OUT = build.OUT / ("headphone-session-" + WIFI_EDITION.lower())
FLASH = (".text", ".ram_text", ".data")


def image(elf):
    listing = subprocess.check_output(["readelf", "-SW", elf], text=True)
    sections = {name: (int(addr, 16), int(offset, 16), int(size, 16))
                for name, addr, offset, size in re.findall(
                    r"\[\s*\d+\]\s+(\.\S+)\s+(?:PROGBITS|NOBITS)\s+(\w+)\s+(\w+)\s+(\w+)", listing)}
    raw = elf.read_bytes()
    chunks = []
    for name in FLASH:
        _, offset, size = sections[name]
        chunks.append(raw[offset:offset + size])
    address, _, size = sections[".bss"]
    return b"".join(chunks), address + size, sections[".pool"][2]


def inputs():
    files = []
    for line in (OUT / "fit.map").read_text().splitlines():
        if line == "START GROUP":
            files.append("--start-group")
        elif line == "END GROUP":
            files.append("--end-group")
        elif line.startswith("LOAD "):
            path = Path(line[5:])
            if not re.fullmatch(r"lto-llvm-[\w-]+\.o", path.name):
                if not path.is_file() or path.suffix not in (".o", ".a"):
                    raise ValueError(f"Missing or unexpected link input {path.name}. Run make wifi-vendor first.")
                files.append(str(path.resolve()))
    return files


def fixed_peer_source(scratch):
    """Recreate the historical size-only variant in a private temporary directory."""
    vendor_ip = Path("firmware/third_party/fm1_wifi/wifi_ip.c")
    prefix, entry, body = vendor_ip.read_text().partition("int wifi_ip_rx_frame(")
    if not entry:
        raise ValueError("Unexpected Wi-Fi receive entry point")
    for first, following in (("        /* MODE AP: a ping", "        /* UDP Dispatch"),
                             ("            /* MODE AP: a client", "            /* a bound port")):
        if body.count(first) != 1 or body.count(following) != 1:
            raise ValueError("Wi-Fi receive source has changed since the fixed-peer study")
        begin = body.index(first)
        body = body[:begin] + body[body.index(following, begin):]
    (scratch / vendor_ip.name).write_text(prefix + entry + body)
    unit = scratch / "wz_wifi.c"
    unit.write_bytes(Path("firmware/src/wifi/wz_wifi.c").read_bytes())
    return unit


def main():
    tools = build.toolchain() / "pi32v2/bin"
    original = inputs()
    reference, static_end, pool_size = image(OUT / "fit.elf")
    if reference != (OUT / "felucca.bin").read_bytes():
        raise ValueError("ELF load sections differ from the packaged application")
    linker = [tools / "ld", "--plugin", tools / "LLVMgold.so", "--plugin-opt=mcpu=r3",
              "--plugin-opt=-inline-threshold=-40", "--plugin-opt=-pi32v2-large-program=true",
              "--plugin-opt=-pi32v2-always-use-itblock=false", "--plugin-opt=-pi32v2-enable-rep-memop=true",
              "--plugin-opt=-tail-merge-size=1", "--plugin-opt=-dont-used-symbol-list=" + ",".join(ble_libs.LOG_FUNCS),
              "--orphan-handling=error", "-e", "_start", "--gc-sections", "--wrap=memcpy", "-T", OUT / "fit.ld"]
    with tempfile.TemporaryDirectory() as folder:
        scratch = Path(folder)
        elf = scratch / "trial.elf"

        def trial(label, *, omit=(), replace=None, retain_dma=False, optional=False):
            replacements = replace or {}
            changed = set(omit) | replacements.keys()
            names = [Path(f).name for f in original]
            if any(names.count(name) != 1 for name in changed):
                raise ValueError(f"{label}: expected exactly one link input per change")
            args = [replacements.get(Path(f).name, f) for f in original if Path(f).name not in omit]
            roots = ["--undefined=wz_wifi_tx_dma", "--undefined=wz_wifi_rx_dma"] if retain_dma else []
            proc = subprocess.run([*linker, *roots, *args, "-o", elf], capture_output=True, text=True)
            if proc.returncode:
                if optional and "undefined reference" in proc.stderr:
                    print(f"{label:34} required (unresolved references)")
                    return
                raise RuntimeError(f"{label}: linker failed\n{proc.stderr}")
            payload, end, pool = image(elf)
            identical = payload == reference
            if label == "Control" and (not identical or end != static_end or pool != pool_size):
                raise ValueError("Control relink differs from the original build")
            print(f"{label:34} {len(payload)-len(reference):+8,d} {end-static_end:+8,d} "
                  f"{pool-pool_size:+8,d}   {'same' if identical else 'changed'}")

        print("Trial                              flash B static B   pool B   application bytes")
        trial("Control")
        unused = ("lib_sbc_eng.a", "lib_ccm_aes.a", "circular_buf.c.o")
        for name in (*unused, "crypto_toolbox_Osize.a", "wl_rf_common.a", "lbuf.c.o", "wlc.c.o", "encryption.c.o"):
            trial("Omit " + name, omit=(name,), optional=True)
        trial("Omit three together", omit=unused, optional=True)

        includes = ["-Ifirmware/src", "-Ifirmware/hal", "-Ifirmware/src/wifi", "-Ifirmware/third_party/fm1_wifi",
                    "-I" + str(ble_libs.SDK / "include_lib/newlib/include")]
        cc = [tools / "clang", "-target", "pi32v2", "-ffunction-sections", "-fdata-sections",
              "-mllvm", "-pi32v2-large-program=true"]
        obj = scratch / "wz_wifi.o"
        fixed = fixed_peer_source(scratch)
        variants = [("Wi-Fi translation unit LTO", Path("firmware/src/wifi/wz_wifi.c"), True),
                    ("Fixed-peer receive", fixed, False), ("Fixed-peer receive and LTO", fixed, True)]
        for label, src, lto in variants:
            options = ["-mcpu=r3", "-flto"] if lto else []
            subprocess.run([*cc, "-Oz", *options, "-fno-builtin", "-DWZ_WIFI_SESSION=1",
                            "-DFM1B_WIFI_AP=1", "-DFELUCCA_HEADPHONE_AUDIO=1", "-DFELUCCA_BLE=1",
                            "-DBLE_CONSOLE=0", *includes, "-c", src, "-o", obj], check=True)
            trial(label, replace={obj.name: obj}, retain_dma=lto)

        codec = Path("firmware/third_party/libsbc")
        sources = [Path("firmware/src/ble/headphone_audio.c"), codec / "src/sbc.c", codec / "src/bits.c"]
        for level in ("Oz", "Os", "O2"):
            replacements = {}
            for src in sources:
                obj = scratch / src.with_suffix(".o").name
                subprocess.run([*cc, "-" + level, *codec_defines(src, True), "-I" + str(codec / "include"), includes[-1],
                                "-c", src, "-o", obj], check=True)
                replacements[obj.name] = obj
            trial("SBC path -" + level, replace=replacements)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""WZ26 O2/O3. Compare kernel objects and model target arithmetic on a host."""
import argparse
import json
import os
from pathlib import Path
import re
import statistics
import tempfile

from wz_opt import LLVM, ROOT, TOOLS, TC, OUTPUTS, verify, invoke


def target(name, cc, tree, out):
    result = {}
    for native in (0, 1):
        label = f"{name}-{native}"
        flags = [*cc, "-mcpu=r3", "-Oz", "-I" + str(tree / "firmware/hal"),
                 "-I" + str(out), "-DNATIVE=" + str(native), "-c", TOOLS / "wz_opt_kernels.c"]
        obj = out / (label + ".o")
        invoke([*flags, "-o", obj], out, out / (label + ".log"))
        symbols = invoke([LLVM / "bin/llvm-nm", "-S", obj], out, out / (label + ".sym")).stdout
        sizes = {k: int(n, 16) for n, k in re.findall(
            r"^\w+\s+([a-f0-9]+)\s+[tT]\s+(filter|pan|px_modal_modes)$", symbols, re.M)}
        if len(sizes) != 3:
            raise SystemExit(f"Unexpected kernel symbols for {label}: {symbols}")
        result[label] = sizes
        invoke([LLVM / "bin/llvm-objdump", "-d", obj], out, out / (label + ".dis"))
    obj = out / (name + "-pgo.o")
    instrument = invoke([*flags, "-fprofile-instr-generate", "-o", obj], out,
                        out / (name + "-pgo.log"), required=False)
    result["instrument"] = instrument.returncode == 0
    if not instrument.returncode:
        symbols = invoke([LLVM / "bin/llvm-readelf", "-SW", obj], out, out / (name + "-pgo.sym")).stdout
        result["profile_sections"] = sorted(set(re.findall(r"__llvm_prf_\w+", symbols)))
        result["object_bytes"] = [int((out / (name + "-1.o")).stat().st_size), obj.stat().st_size]
    if (out / "host.profdata").exists():
        use_flags = [*flags, "-fprofile-instr-use=host.profdata"]
        use = invoke([*use_flags, "-o", out / (name + "-use.o")],
                     out, out / (name + "-use.log"), required=False)
        result["use_probe"] = use.stdout[:250] or "compiled"
        if name == "open" and use.returncode and "unknown relocation name" in use.stdout:
            # Diagnose unsupported .cg_profile relocation emission on the open target.
            # Only the isolated probe loses linker ordering metadata here.
            asm = out / "profile.s"
            invoke([*use_flags, "-S", "-o", asm], out, out / "asm.log")
            source, n = re.subn(r"^\s*\.cg_profile[^\n]*$", "", asm.read_text(), flags=re.M)
            if not n:
                raise SystemExit("Unknown relocation without .cg_profile")
            stripped = out / "no-cg.s"
            stripped.write_text(source)
            obj = out / "no-cg.o"
            invoke([*cc, "-mcpu=r3", "-c", stripped, "-o", obj], out, out / "no-cg.log")
            result["removed_cg_metadata"] = n
            result["reassembled_symbols"] = invoke([LLVM / "bin/llvm-nm", "-S", obj], out,
                                                   out / "no-cg.sym").stdout
    return result


def host(native, out):
    exe = out / ("host" + str(native))
    flags = ["gcc", "-O2", "-DHOST_TEST=1", "-DNATIVE=" + str(native),
             "-I" + str(out), TOOLS / "wz_opt_kernels.c", "-o", exe]
    def run(seed):
        data = invoke([exe, str(seed)], out, out / (exe.name + ".run")).stdout.split()
        return data[0], float(data[1])

    invoke([*flags, "-fsanitize=undefined", "-fno-sanitize-recover=all"], out, out / "ubsan.log")
    expected = run(17099)[0]
    timings = {}
    for case, options in (("base", []), ("train", ["-fprofile-generate"]),
                          ("pgo", ["-fprofile-use", "-Werror=missing-profile"])):
        invoke([*flags, *options], out, out / (exe.name + "-" + case + ".log"))
        if case == "train":
            run(109)
            continue
        runs = [run(17099) for _ in range(7)]
        if any(h != expected for h, t in runs):
            raise SystemExit("PGO or repeated run changed the DSP output")
        timings[case] = statistics.median(t for h, t in runs)
    return expected, timings


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--host-clang", type=Path)
    parser.add_argument("--profdata", type=Path)
    args = parser.parse_args()
    tree = args.reference.resolve() / "one"
    verify(tree / "build", OUTPUTS)
    vendor = Path(os.environ["JIELI_TOOLCHAIN"]).resolve()
    verify(vendor, TC)
    out = Path(tempfile.mkdtemp(prefix="wz-opt-kernels-", dir=ROOT / "build"))
    print(out, flush=True)
    source = tree / "firmware/src"
    filt = (source / "filter.c").read_text()
    start = filt.index("static inline __attribute__((always_inline)) int32_t flt_sum(")
    modal = (source / "phys_dsp.c").read_text().replace(
        '#include "fm1_dsp.h"', '#ifndef HOST_TEST\n#include "fm1_dsp.h"\n#endif')
    (out / "probe.h").write_text(modal + "\n" + filt[start:filt.index("\n}", start) + 2] + "\n")
    if args.host_clang or args.profdata:
        if not (args.host_clang and args.profdata):
            parser.error("--host-clang and --profdata must be supplied together")
        invoke([args.host_clang.resolve(), "-DNATIVE=1", "-DHOST_TEST=1", "-I.", "-O2",
                "-fprofile-instr-generate=host.profraw", TOOLS / "wz_opt_kernels.c", "-o", "train"],
               out, out / "train-build.log")
        invoke([out / "train", "109"], out, out / "train.log")
        invoke([args.profdata.resolve(), "merge", "host.profraw", "-o", "host.profdata"],
               out, out / "merge.log")
    result = {"vendor": target("vendor", [vendor / "pi32v2/bin/clang", "-target", "pi32v2"], tree, out),
              "open": target("open", [LLVM / "bin/clang"], tree, out)}
    result["portable"] = host(0, out)
    result["mode_major"] = host(1, out)
    if result["portable"][0] != result["mode_major"][0]:
        raise SystemExit("Mode-major model differs from sample-major output")
    print(json.dumps(result, indent=2))
    (out / "results.json").write_text(json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    main()

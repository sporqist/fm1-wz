#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Profile WZ26 musical workloads on the host and check held-out stereo mixes."""
import argparse
import json
from pathlib import Path
import re
import statistics
import tempfile

from wz_opt import ROOT, OUTPUTS, TOOLS, verify, invoke


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("reference", type=Path)
    args.add_argument("--host-clang", required=True, type=Path)
    args.add_argument("--profdata", required=True, type=Path)
    options = args.parse_args()
    tree = options.reference.resolve() / "one"
    verify(tree / "build", OUTPUTS)
    out = Path(tempfile.mkdtemp(prefix="wz-opt-music-", dir=ROOT / "build"))
    print(out, flush=True)
    tool = options.profdata.resolve()
    cc = [options.host_clang.resolve(), "-O2", "-I" + str(tree / "tests"),
          "-I" + str(tree / "build/gen"), "-I" + str(tree / "firmware/src"),
          TOOLS / "wz_opt_music.c", "-lm"]
    invoke([*cc, "-fprofile-instr-generate=music.profraw", "-o", "train"], out, out / "build.log")
    training = invoke([out / "train", "train"], out, out / "train.log")
    seen = {line.split()[1] for line in training.stdout.splitlines()}
    invoke([tool, "merge", "music.profraw", "-o", "music.profdata"], out, out / "merge.log")
    calls = invoke([tool, "show", "--all-functions", "--counts", "music.profdata"],
                   out, out / "calls.log").stdout
    counts = re.findall(r"^  (\S+):\n(?:    [^\n]*\n)*?    Function count: (\d+)", calls, re.M)
    if not counts:
        raise SystemExit("No profile counts")
    result = {"training_cases": len(training.stdout.splitlines()),
              "most_called": sorted([(int(n), sym) for sym, n in counts], reverse=True)[:10]}
    times = {}
    for name, flags in (("base", []), ("pgo", ["-fprofile-instr-use=music.profdata",
                                              "-Werror=profile-instr-out-of-date"])):
        invoke([*cc, *flags, "-o", name], out, out / (name + ".log"))
        times[name] = {}
    expected = None
    for i in range(7):
        for name in (("base", "pgo") if i % 2 == 0 else ("pgo", "base")):
            run = invoke([out / name], out, out / f"{name}-{i}.log")
            values = {}
            for line in run.stdout.splitlines():
                case, digest, peak, ms = line.split()
                if digest in seen:
                    raise SystemExit(f"Held-out mix {case} occurred in training")
                values[case] = [digest, int(peak)]
                times[name].setdefault(case, []).append(float(ms))
            if len(values) != 8 or (expected is not None and values != expected):
                raise SystemExit("Held-out mix hash, peak or count changed")
            expected = values
    result["mixes"] = expected
    result["median_ms"] = {key: {case: statistics.median(v) for case, v in rows.items()}
                           for key, rows in times.items()}
    print(json.dumps(result, indent=2))
    (out / "results.json").write_text(json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    main()

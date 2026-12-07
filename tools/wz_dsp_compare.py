# SPDX-License-Identifier: GPL-3.0-only
"""Compare host DSP optimization levels against identical PCM and workloads."""
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess
import tempfile

from build_headphone import OUT as HEADPHONE_BUILD

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build" / "wz-compare"


def main():
    cc = os.environ.get("CC", "cc")
    OUT.mkdir(parents=True, exist_ok=True)
    reference = None
    report = {"compiler": subprocess.check_output([cc, "--version"], text=True).splitlines()[0],
              "profiles": {}}
    with tempfile.TemporaryDirectory(dir=OUT) as directory:
        for level in ("O2", "Os", "O3"):
            exe = Path(directory) / level
            subprocess.run([cc, "-" + level, "-DFELUCCA_HEADPHONE_AUDIO=1",
                            "-DFELUCCA_PACK_MODEL_EDITS=1", "-I" + str(HEADPHONE_BUILD),
                            "-Ibuild/gen", "-Ifirmware/src",
                            "-Wno-int-to-pointer-cast", "tests/wz_perf_test.c", "-lm",
                            "-o", exe], cwd=ROOT, check=True)
            with tempfile.TemporaryFile() as pcm:
                subprocess.run([exe, "pcm"], stdout=pcm, check=True)
                pcm.seek(0)
                digest = hashlib.sha256()
                for block in iter(lambda: pcm.read(1 << 20), b""):
                    digest.update(block)
            if reference is None:
                reference = digest.hexdigest()
            elif digest.hexdigest() != reference:
                raise SystemExit(f"{level} changed rendered PCM relative to O2")
            samples = {}
            for line in subprocess.check_output([exe, "measure"], text=True).splitlines():
                case, value = line.rsplit(" ", 1)
                samples.setdefault(case, []).append(float(value))
            report["profiles"][level] = {case: statistics.median(values) for case, values in samples.items()}
        report["pcm_sha256"] = reference
        report["units"] = "median host process CPU nanoseconds per stereo frame"
        output = Path(directory) / "report.json"
        output.write_text(json.dumps(report, indent=2) + "\n")
        output.replace(OUT / "report.json")
    print(OUT / "report.json")


if __name__ == "__main__":
    main()

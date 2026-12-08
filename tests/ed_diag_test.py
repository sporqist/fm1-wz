#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The diagnostics reply (firmware/src/ed_diag.c) at its largest, under AddressSanitizer and UBSan: tests/ed_diag_test.c.
Hardware, 2026-12-08: with linkdiag.py polling once a second, a unit streaming headphones restarted about once a minute,
and the reply carried no reset record."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory() as temp:
        exe = Path(temp) / "ed_diag_test"
        subprocess.run([os.environ.get("CC", "cc"), "-g", "-O1", "-fsanitize=address,undefined",
                        "-fno-sanitize-recover=all", "-Ibuild/gen", "-Ifirmware/src", "-Ifirmware/hal",
                        "tests/ed_diag_test.c", "-o", exe], cwd=ROOT, check=True)
        subprocess.run([exe], cwd=ROOT, check=True)


if __name__ == "__main__":
    main()

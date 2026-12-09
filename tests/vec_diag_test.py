#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The vector-fault record (firmware/src/vec_diag.c) under AddressSanitizer and UBSan: tests/vec_diag_test.c. Then its
'V' section as tools/linkdiag.py decodes it and tools/fm1_crash.py prints it."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))


def decode_check():
    import fm1_crash
    import linkdiag as LD
    words = [0] * 26
    words[0:7] = [7, 0x0240046E, 1 | 63 << 8 | 3 << 24, 0x0240046E, 0x0200046E, 0, 0]
    words[7:11] = [42, 1 | 900 << 8, 0xFFFFFFFF, 2 | 1 << 2 | 1 << 8]
    words[21] = 30000
    words[22], words[23], words[24], words[25] = 3 << 24, 0x0200046E, 901, 1 | 29 << 8 | 26 << 16
    sec = b"V" + bytes([4 * 26]) + struct.pack("<26I", *words)
    rec = {"cpu_count": 7, "cpu_pc": 0x0240046E}
    LD.decode_v(sec[2:], rec)
    assert rec["vd_count"] == 7 and rec["vd_vec63"] == 0x0240046E and rec["vd_live_vec63"] == 0x0200046E
    lines = fm1_crash.vec_lines(rec)
    text = "\n".join(lines)
    assert "VEC[63] = 0x0240046e at the fault" in text, text
    assert "1 entry unlike the shadow: VEC[63] 0x0240046e, attached 0x0200046e" in text, text
    assert "SFC-off window (read, #900) ended 42 us before" in text, text
    assert "Wi-Fi HOST link up, headphone stream on" in text, text
    rec["vd_count"] = 0
    assert "no vector-fault record for this exception" in "\n".join(fm1_crash.vec_lines(rec))
    print("ok  linkdiag decodes the V section; fm1_crash prints VEC[63], the shadow comparison, the SFC window and the radio")


def main():
    with tempfile.TemporaryDirectory() as temp:
        exe = Path(temp) / "vec_diag_test"
        subprocess.run([os.environ.get("CC", "cc"), "-g", "-O1", "-Wall", "-Wextra", "-fsanitize=address,undefined",
                        "-fno-sanitize-recover=all", "-Ifirmware/src", "-Ifirmware/hal", "tests/vec_diag_test.c", "-o", exe],
                       cwd=ROOT, check=True)
        subprocess.run([exe], cwd=ROOT, check=True)
    decode_check()


if __name__ == "__main__":
    main()

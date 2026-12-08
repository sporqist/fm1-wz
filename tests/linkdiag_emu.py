#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The link diagnostics query (command 0x12, tools/linkdiag.py) against a WZ_LINK_DIAG=1 package in the pinned fm1-emu:
the whole reply editor.c ed_link_diag() sends holds the link's body, its 'X' section, the headphone section 'H' and
the reset record 'R' (hardware, 2026-12-08: once 'H' had grown, the reply no longer fitted its buffer and 'R' was
left out without a word).

  python tests/linkdiag_emu.py PACKAGE [--exe fm1-live]"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import linkdiag  # noqa: E402

EXE = ROOT / "build/emu0/fm1-emu/target/release/fm1-live"


def run(package, exe):
    send = ";".join(f"{ms}:{linkdiag.query().hex()}" for ms in (3000, 4000))
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("FM1_")}
    env["FM1_USB_SEND"] = send
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp) / "work").mkdir()
        res = subprocess.run([str(exe), "--fwsc", str(package), "--mhz", "240", "--shot", "5000", "--lcd-only",
                              "--usb"], env=env, cwd=tmp, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             timeout=900)
    out = res.stdout.decode(errors="replace")
    bodies = []
    for line in out.splitlines():
        if "usb in:" in line:
            body = linkdiag.answer(bytes.fromhex(line.partition("usb in:")[2].strip().replace(" ", "")))
            if body is not None:
                bodies.append(body)
    if not bodies:
        print(out[-1500:])
    return bodies


def sections(body):
    """the tags after the link's fixed body, in order"""
    at, tags = 316 + linkdiag.RING * (8 + linkdiag.SNAP), []
    while at + 2 <= len(body):
        tags.append(chr(body[at]))
        at += 2 + body[at + 1]
    assert at == len(body), (at, len(body))
    return tags


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("package", type=Path)
    ap.add_argument("--exe", type=Path, default=EXE)
    a = ap.parse_args()
    bodies = run(a.package.resolve(), a.exe)
    assert len(bodies) == 2, f"{len(bodies)} answers to 2 queries"
    for body in bodies:
        assert body[0] == 1, body[:4]                               # the link's body ('L'), version 1
        assert sections(body) == ["X", "H", "R"], sections(body)
        d = linkdiag.decode(body)
        assert "tx_stale_done" in d and d["phones"]["hp_now"] > 0 and "tx_level" in d["phones"], d.get("phones")
        r = d["reset"]
        assert len(r) == len(linkdiag.RESET) and r["boots"] >= 1, r
        rows = dict(linkdiag.rows(d, None))
        assert rows["last reset"] != "reset record missing", rows["last reset"]
    print(f"ok  the diagnostics reply ({len(bodies[0])} bytes) holds the link's body and its X, H and R sections; "
          f"last reset: {rows['last reset']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

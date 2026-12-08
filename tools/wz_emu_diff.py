#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""C4: replay the same input on two packages in the pinned fm1-emu and require identical output.

The whole PCM recording from boot must be byte-identical (no alignment, no tolerance), and so must the screens:
every screen that stays at least three 16 ms frames, in order, and the last frame. Two compilers' code draws at
different speeds, so a redraw may finish one 16 ms frame earlier or later and a frame caught half way through it
differs; those in-between frames and the time shift are reported, not compared. A misread knob, a lost click, a
wrong page or row shows as a different screen. The cases: wz_emu's panel workflow (Classic or Wi-Fi), SAFE START, and fast knob input
(detents 20-140 ms apart, bursts of 8 and 9, both directions, the SELECT knob and a track knob) on the menu, where
every click moves a row.

  wz_emu_diff.py [--wifi] REFERENCE.fwsc CANDIDATE.fwsc     exit 1 on any difference"""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import wz_emu

# HOME held opens the menu (wz_emu NORMAL); then SELECT clicks 140, 70, 40 and 20 ms apart, bursts, back again,
# a burst on track knob 2 (e2) and single clicks at odd offsets so the clicks land at every phase of the scan
FAST = ("500:pot:512,1400:HOME,2150:HOME^,2500:e0:+1,2640:e0:+1,2780:e0:+1,2850:e0:+1,2920:e0:+1,2960:e0:+1,"
        "3000:e0:+1,3020:e0:+1,3040:e0:+1,3300:e0:-8,3700:e0:+9,4100:e0:-1,4121:e0:-1,4143:e0:-1,4166:e0:-1,"
        "4190:e0:-1,4600:e2:+8,5000:e0:+3,5013:e0:-3,5400:e0:+1,5401:e0:+1,5800:HOME,5950:HOME^")
FAST_MS = 6400


def run(exe, package, ms, script, usb=False):
    """the LCD frames' hashes and the PCM of one run"""
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("FM1_")}
    env["FM1_BENCH_KEYS"] = script
    with tempfile.TemporaryDirectory(dir=wz_emu.OUT) as folder:
        (Path(folder) / "work").mkdir()
        out = subprocess.run([exe, "--fwsc", package, "--mhz", "240", "--shot", str(ms), "--record", "-", "--lcd-only"],
                             env=env, cwd=folder, capture_output=True, check=True, timeout=300).stdout
        if len(out) % wz_emu.SIZE or len(out) // wz_emu.SIZE != (ms + 15) // 16:
            raise SystemExit(f"{package}: unexpected LCD recording length")
        frames = [sha256(out[i:i + wz_emu.SIZE]).hexdigest() for i in range(0, len(out), wz_emu.SIZE)]
        pcm = (Path(folder) / "work/audio.raw").read_bytes()
    return frames, pcm


HELD = 3                    # frames (48 ms): an animation (the play cursor, a meter) moves faster than that


def settled(frames):
    """(first frame, hash) of every screen held at least HELD frames, consecutive repeats merged"""
    out = []
    for i in range(HELD - 1, len(frames)):
        if len(set(frames[i - HELD + 1:i + 1])) == 1 and (not out or out[-1][1] != frames[i]):
            out.append((i - HELD + 1, frames[i]))
    return out


def compare(name, a, b):
    (fa, pa), (fb, pb) = a, b
    problems = []
    sa, sb = settled(fa), settled(fb)
    same_screens = [h for _, h in sa] == [h for _, h in sb] and fa[-1] == fb[-1] and len(fa) == len(fb)
    if not same_screens:
        first = next((i for i, (x, y) in enumerate(zip(sa, sb)) if x[1] != y[1]), min(len(sa), len(sb)))
        at = sa[first][0] * 16 if first < len(sa) else "end"
        problems.append(f"{name}: the screens differ from the {first + 1}th held screen (reference at {at} ms); "
                        f"{len(sa)} and {len(sb)} held screens")
    shift = max((abs(x[0] - y[0]) * 16 for x, y in zip(sa, sb)), default=0) if same_screens else None
    frames = sum(x != y for x, y in zip(fa, fb))
    if pa != pb:
        at = next((i for i in range(0, min(len(pa), len(pb)), 4) if pa[i:i + 4] != pb[i:i + 4]), min(len(pa), len(pb)))
        problems.append(f"{name}: PCM differs from stereo frame {at // 4} ({len(pa) // 4} and {len(pb) // 4} frames)")
    print(f"{name}: {len(sa)} held screens {'same' if same_screens else 'DIFFERENT'} (largest time shift {shift} ms, "
          f"{frames} of {len(fa)} frames caught at another moment), PCM {len(pa) // 4} stereo frames sha256 "
          f"{sha256(pa).hexdigest()[:16]} {'same' if pa == pb else 'DIFFERENT'}", flush=True)
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--wifi", action="store_true")
    ap.add_argument("--fetch", action="store_true", help="download the pinned emulator if missing")
    ap.add_argument("reference", type=Path)
    ap.add_argument("candidate", type=Path)
    args = ap.parse_args()
    wz_emu.OUT.mkdir(parents=True, exist_ok=True)
    exe = wz_emu.build(args.fetch)
    normal = wz_emu.WIFI_NORMAL if args.wifi else wz_emu.NORMAL
    cases = {"panel": (normal[0], normal[1]), "safe": (wz_emu.SAFE[0], wz_emu.SAFE[1]), "fast-knobs": (FAST_MS, FAST)}
    problems = []
    for name, (ms, script) in cases.items():
        problems += compare(name, *(run(exe, p.resolve(strict=True), ms, script) for p in (args.reference, args.candidate)))
    for p in problems:
        print("DIFFERENCE", p)
    print("same" if not problems else "different")
    return int(bool(problems))


if __name__ == "__main__":
    sys.exit(main())

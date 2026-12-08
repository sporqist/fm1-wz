#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""C4: replay the same input on two packages in the pinned fm1-emu and require identical output.

The whole PCM recording from boot must be byte-identical (no alignment, no tolerance), and so must the screens:
every screen that stays at least five 16 ms frames (80 ms) in one build is shown at least three in the other, in order,
and the last frame is the same. The fast knob case compares the screen 200 ms after the last click of every burst. Two compilers' code draws at
different speeds, so a redraw may finish one 16 ms frame earlier or later and a frame caught half way through it
differs; those in-between frames and the time shift are reported, not compared. A misread knob, a lost click, a
wrong page or row shows as a different screen. The cases: wz_emu's panel workflow (Classic or Wi-Fi), SAFE START, and fast knob input
(detents 20-140 ms apart, bursts of 8 and 9, both directions, the SELECT knob and a track knob) on the menu, where
every click moves a row.

  wz_emu_diff.py [--wifi] [--speed N] REFERENCE.fwsc CANDIDATE.fwsc     exit 1 on any difference

--speed N turns the knobs N times faster: the time between knob events, counted from the first, is divided by N (2 and
3 turn a 20 ms detent spacing into 10 and 6.7 ms). Buttons keep their times."""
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


def scaled(script, ms, speed):
    """(ms, script): the key script with the knob events (eN:) `speed` times closer together, counted from the first
    one; buttons keep their times (a held HOME must stay held as long). The run length stays."""
    if speed == 1:
        return ms, script
    events = [e.split(":", 1) for e in script.split(",")]
    knobs = [int(t) for t, rest in events if rest[0] == "e" and rest[1].isdigit()]
    if not knobs:
        return ms, script
    t0 = knobs[0]
    out = [(t0 + round((int(t) - t0) / speed) if rest[0] == "e" and rest[1].isdigit() else int(t), rest)
           for t, rest in events]
    return ms, ",".join(f"{t}:{rest}" for t, rest in sorted(out, key=lambda e: e[0]))


HELD = 5                    # frames (80 ms): a screen this long is a state, not a redraw or an animation step
SEEN = 3                    # frames: the other build must show it at least this long (a frame of slack each way)


def runs(frames):
    """(first frame, hash, length) of every run of identical frames"""
    out = []
    for i, h in enumerate(frames):
        if out and out[-1][1] == h:
            out[-1][2] += 1
        else:
            out.append([i, h, 1])
    return out


def held(frames, n):
    """hashes of the screens held at least n frames, in order, consecutive repeats merged"""
    out = []
    for _, h, length in runs(frames):
        if length >= n and (not out or out[-1] != h):
            out.append(h)
    return out


def subsequence(needles, hay):
    it = iter(hay)
    return all(n in it for n in needles)


QUIET = 200                 # ms after the last input of a burst: the menu has drawn the result by then
GAP = 260                   # ms without input that ends a burst


def quiet_frames(script):
    """frame numbers 200 ms after every input that is followed by a gap of 260 ms or more"""
    times = sorted({int(e.split(":", 1)[0]) for e in script.split(",")})
    return [(t + QUIET) // 16 for t, nxt in zip(times, times[1:]) if nxt - t >= GAP]


def compare(name, a, b, script=None):
    (fa, pa), (fb, pb) = a, b
    problems = []
    if script:      # a burst's in-between rows are drawn or skipped with the loop's speed: the rows after it are not
        marks = quiet_frames(script)          # (a lost or doubled click moves the row for good)
        sa, sb = [fa[i] for i in marks], [fb[i] for i in marks]
        same_screens = sa == sb
        what = "checkpoint"
    else:           # every screen one build holds for 80 ms, the other holds for at least 48 ms, in the same order
        sa, sb = held(fa, HELD), held(fb, HELD)
        same_screens = subsequence(sa, held(fb, SEEN)) and subsequence(sb, held(fa, SEEN))
        what = "held"
    same_screens = same_screens and fa[-1] == fb[-1] and len(fa) == len(fb)
    if not same_screens:
        first = next((i for i, (x, y) in enumerate(zip(sa, sb)) if x != y), min(len(sa), len(sb)))
        problems.append(f"{name}: the screens differ at {what} {first + 1} of {len(sa)} and {len(sb)} "
                        f"(sequence of the reference: {len(sa)})")
    frames = sum(x != y for x, y in zip(fa, fb))
    if pa != pb:
        at = next((i for i in range(0, min(len(pa), len(pb)), 4) if pa[i:i + 4] != pb[i:i + 4]), min(len(pa), len(pb)))
        problems.append(f"{name}: PCM differs from stereo frame {at // 4} ({len(pa) // 4} and {len(pb) // 4} frames)")
    print(f"{name}: {len(sa)} {what} screens {'same' if same_screens else 'DIFFERENT'} ({frames} of {len(fa)} frames "
          f"caught at another moment), PCM {len(pa) // 4} stereo frames sha256 {sha256(pa).hexdigest()[:16]} "
          f"{'same' if pa == pb else 'DIFFERENT'}", flush=True)
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--wifi", action="store_true")
    ap.add_argument("--speed", type=float, default=1.0, help="turn the knobs N times faster (default 1)")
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
        ms, script = scaled(script, ms, args.speed)
        problems += compare(name, *(run(exe, p.resolve(strict=True), ms, script) for p in (args.reference, args.candidate)),
                            script=script if name == "fast-knobs" else None)
    for p in problems:
        print("DIFFERENCE", p)
    print("same" if not problems else "different")
    return int(bool(problems))


if __name__ == "__main__":
    sys.exit(main())

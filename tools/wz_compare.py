#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Differential WZ26 simulation. Candidate packages exist only during a run."""
import argparse
import array
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import fm1pkg_make
import wz_compare_project
import wz_emu as emu
import wz_reference as ref


def spaced_panel():
    # Keep the encoder count and order. Give panel polling 120 ms per detent.
    _, original, screens, audio = emu.NORMAL
    script = [original.split(",3700:")[0]]
    script.extend(f"{3700 + i * 120}:e0:+1" for i in range(8))
    script.extend(["4900:OCTUP", "5020:OCTUP^"])
    script.extend(f"{5250 + i * 120}:e0:+1" for i in range(9))
    script.extend(["6500:OCTUP", "6620:OCTUP^", "7300:HOME", "7430:HOME^"])
    indices = {"select-bt": 298, "select-recovery": 398, "no-backup": 441, "return": 490}
    checks = {name: (index, screens[name][1]) for name, index in indices.items()}
    return 7900, ",".join(script), checks, audio


def decode_sbc(path):
    raw = subprocess.check_output(["ffmpeg", "-v", "error", "-xerror", "-f", "sbc",
                                   "-i", path, "-f", "s16le", "-"], timeout=30)
    if len(raw) != 65536 * 4 or not any(raw):
        raise ValueError("expected a 65536-frame stereo SBC host capture")
    return dict(sbc_sha256=sha256(path.read_bytes()).hexdigest(), pcm_sha256=sha256(raw).hexdigest())


def samples(raw):
    if not raw or len(raw) % 4:
        raise ValueError("expected nonempty stereo S16LE")
    pcm = array.array("h", raw)
    if sys.byteorder == "big":
        pcm.byteswap()
    return pcm


def compare_pcm(a, b):
    left, right = samples(a), samples(b)

    def onset(pcm):
        return next((i // 2 for i, s in enumerate(pcm) if s), None)

    start_a, start_b = onset(left), onset(right)
    n = min(len(left), len(right))
    first = next((i // 2 for i in range(n) if left[i] != right[i]), None)
    if first is None and len(left) != len(right):
        first = n // 2
    result = dict(exact=a == b, first_difference_frame=first,
                  reference_onset=start_a, candidate_onset=start_b,
                  length_delta_frames=(len(right) - len(left)) // 2)
    if start_a is not None and start_b is not None:
        # Alignment is diagnostic only. Never grant an exact match for a shift.
        aligned = zip(left[2 * start_a:], right[2 * start_b:])
        peak, changed = 0, 0
        for x, y in aligned:
            if x != y:
                peak = max(peak, abs(x - y))
                changed += 1
        result.update(onset_delta_frames=start_b - start_a, aligned_max_abs_delta=peak,
                      aligned_changed_samples=changed)
    return result


def simulate(exe, package, folder):
    folder.mkdir()
    captures = {name: emu.capture(exe, package, folder / name, case)
                for name, case in (("normal", emu.NORMAL), ("safe", emu.SAFE))}
    captures["usb"] = emu.safe_identity(exe, package, folder / "usb")
    captures["project"] = wz_compare_project.replay(exe, package, folder / "project")
    panel = emu.capture(exe, package, folder / "spaced", spaced_panel())
    captures["spaced"] = panel["screens"]
    (folder / "report.json").write_text(json.dumps(captures, indent=2) + "\n", encoding="utf-8")
    return captures


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", nargs=2, action="append", metavar=("NAME", "PAYLOAD"), required=True)
    parser.add_argument("--package", type=Path, default=emu.PACKAGE, help="original WZ26 package")
    parser.add_argument("--loader", type=Path, default=emu.ROOT / "build/loader/ota.bin")
    parser.add_argument("--sdk", type=Path, default=os.getenv("AC79_SDK") or emu.ROOT / "build/pack-sdk")
    parser.add_argument("--fetch", action="store_true")
    parser.add_argument("--host-sbc", type=Path, nargs=2, metavar=("ORIGINAL", "PATCHED"),
                        help="also compare two host mix.sbc captures with FFmpeg")
    args = parser.parse_args()
    names = ["reference"]
    for name, _ in args.candidate:
        if name in names or not re.fullmatch("[a-z][a-z0-9_-]*", name):
            parser.error("candidate names must be unique lowercase identifiers distinct from reference")
        names.append(name)
    original = args.package.resolve(strict=True)
    if sha256(original.read_bytes()).hexdigest() != emu.REFERENCE:
        parser.error("reference package SHA-256 mismatch")
    ref.verify(args.sdk / "cpu/wl82/tools", ref.PACK)
    ref.verify(args.loader.parent, {args.loader.name: ref.OUTPUTS["loader/ota.bin"]})
    loader = args.loader.read_bytes()
    fm1pkg_make.SDK = args.sdk
    emu.OUT.mkdir(parents=True, exist_ok=True)
    exe = emu.build(args.fetch)
    root = Path(tempfile.mkdtemp(prefix="wz-compare-", dir=emu.ROOT / "build"))
    print(root, flush=True)
    summary = dict(emulator=emu.REV, mhz=240, builds={})
    if args.host_sbc:
        summary["host_sbc"] = [decode_sbc(path) for path in args.host_sbc]
    with tempfile.TemporaryDirectory(dir=root) as temp:
        packages = {"reference": original}
        for name, path in args.candidate:
            payload = Path(path).read_bytes()
            image = fm1pkg_make.flash_image(payload, fm1pkg_make.KEY)
            package = Path(temp) / (name + ".fixture")
            package.write_bytes(fm1pkg_make.ufw(image, loader, "FM-1_900"))
            packages[name] = package
            summary["builds"][name] = dict(payload_sha256=sha256(payload).hexdigest())
        with ThreadPoolExecutor(max_workers=2) as pool:
            jobs = {(name, i): pool.submit(simulate, exe, package, root / f"{name}-{i}")
                    for name, package in packages.items() for i in (1, 2)}
            for name, package in packages.items():
                first, second = (jobs[name, i].result() for i in (1, 2))
                record = summary["builds"].setdefault(name, {})
                record.update(package_sha256=sha256(package.read_bytes()).hexdigest(),
                              repeatable=first == second, usb=first["usb"], editor=first["project"])
                record["spaced_differences"] = [
                    key for key, screen in first["spaced"].items()
                    if screen["ppm_sha256"] != emu.NORMAL[2][key][1]]
                for case in ("normal", "safe", "project"):
                    def pcm(label):
                        return (root / f"{label}-1" / case / "work/audio.raw").read_bytes()
                    differences = (first[case]["differences"] if case != "project" else
                                   [k for k, value in first[case].items()
                                    if value != summary["builds"]["reference"]["editor"][k]])
                    record[case] = dict(differences=differences,
                                        pcm=compare_pcm(pcm("reference"), pcm(name)))
                print(name, json.dumps(record), flush=True)
    exact = all(r["repeatable"] and r["usb"]["matches"] and not r["spaced_differences"] and
                all(not r[c]["differences"] and r[c]["pcm"]["exact"] for c in ("normal", "safe", "project"))
                for r in summary["builds"].values())
    if args.host_sbc:
        exact &= summary["host_sbc"][0] == summary["host_sbc"][1]
    summary["exact"] = exact
    (root / "comparison.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    return int(not exact)


if __name__ == "__main__":
    sys.exit(main())

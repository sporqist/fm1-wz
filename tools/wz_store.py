#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Store a finished Wi-Fi edition build as a named package with what crash tracing needs next to it.

    python3 tools/wz_store.py [BUILD_DIR] [--dest DIR] [--branch NAME]

BUILD_DIR (default build/headphone-session-wz1.0-rc1-llvm) is what `make wifi` / `WZ_LINK_DIAG=1 make wifi` left:
the .fwsc, build-report.json, fit.elf and fit.map. Into DEST (default $WZ_PKG_DIR) go, named
WZ-<version>-<branch>-<sha7>[-diag]:
    .fwsc         the package                 .fwsc.sha256   its sha256 (sha256sum format)
    .elf / .map   the linked image and map    .json          build report + fw_version, link_diag, branch, name
    .lines.json   function -> file:line of its definition (tools/fm1_crash.py prints it with each address)
A tree with changes (source_dirty) is refused unless --dirty. Nothing in DEST is overwritten unless --force."""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import fm1_crash  # noqa: E402


def store(build, dest, branch=None, dirty=False, force=False):
    build, dest = Path(build), Path(dest)
    rep = json.loads((build / "build-report.json").read_text(encoding="utf-8"))
    pkg = build / rep["package"]
    data = pkg.read_bytes()
    if hashlib.sha256(data).hexdigest() != rep["sha256"]:
        raise SystemExit(f"{pkg}: its sha256 is not the build report's (built again since?)")
    if rep.get("source_dirty") and not dirty:
        raise SystemExit("the build is of a tree with changes (source_dirty); commit first, or --dirty")
    syms = fm1_crash.Symbols((build / "fit.elf").read_bytes())
    if "link_diag" not in rep:                      # (a report from before 2026-12-09: the ELF tells)
        rep["link_diag"] = any(n == "wz_link_diag" for _, _, n in syms.syms)
    if "fw_version" not in rep:                     # (likewise: the build script's default, WZ_FW_VERSION unknown)
        m = re.search(r'"WZ_FW_VERSION", "([^"]+)"', (ROOT / "tools" / "build_headphone.py").read_text(encoding="utf-8"))
        rep["fw_version"] = m[1] if m else "unknown"
    ver = rep["fw_version"]
    branch = branch or subprocess.check_output(["git", "rev-parse", "--abbrev-ref", "HEAD"], cwd=ROOT, text=True).strip()
    name = f"WZ-{ver}-{branch}-{rep['source_commit'][:7]}" + ("-diag" if rep["link_diag"] else "")
    out = {s: dest / f"{name}{s}" for s in (".fwsc", ".fwsc.sha256", ".elf", ".map", ".json", ".lines.json")}
    if not force and any(p.exists() for p in out.values()):
        raise SystemExit(f"{name}: already in {dest} (--force to replace)")
    dest.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(pkg, out[".fwsc"])
    out[".fwsc.sha256"].write_text(f"{rep['sha256']} *{name}.fwsc\n", encoding="utf-8", newline="\n")
    shutil.copyfile(build / "fit.elf", out[".elf"])
    shutil.copyfile(build / "fit.map", out[".map"])
    lines = fm1_crash.source_lines(ROOT, {n.split(".")[0] for _, _, n in syms.syms})
    out[".lines.json"].write_text(json.dumps(lines, indent=0, sort_keys=True) + "\n", encoding="utf-8", newline="\n")
    out[".json"].write_text(json.dumps(dict(rep, name=name, branch=branch), indent=2) + "\n", encoding="utf-8",
                            newline="\n")
    return name, rep["sha256"]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("build", nargs="?", default=str(ROOT / "build" / "headphone-session-wz1.0-rc1-llvm"))
    ap.add_argument("--dest", default=os.environ.get("WZ_PKG_DIR"), help="packages folder (default $WZ_PKG_DIR)")
    ap.add_argument("--branch", help="the name's branch part (default the checked-out branch)")
    ap.add_argument("--dirty", action="store_true", help="store a build of a tree with changes")
    ap.add_argument("--force", action="store_true", help="replace a package of the same name")
    a = ap.parse_args(argv)
    if not a.dest:
        raise SystemExit("no --dest and no WZ_PKG_DIR")
    name, sha = store(a.build, a.dest, a.branch, a.dirty, a.force)
    print(f"{name}.fwsc {sha}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

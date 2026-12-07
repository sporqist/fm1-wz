#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Opt-in Linux build from a Git revision, optionally overlaying named local edits."""
import argparse
import fcntl
from hashlib import sha256
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

import PIL
import wz_reference as ref

SCRIPT = Path(__file__).resolve()
ROOT = SCRIPT.parents[1]
HOST = (sys.version, PIL.__version__, sys.executable, os.uname().machine)


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def key(*parts):
    return sha256(json.dumps(parts, sort_keys=True).encode()).hexdigest()


def restore(entry, target):
    marker = entry.with_suffix(".sha256")
    if not marker.exists():
        return False
    if marker.read_text() != digest(entry):
        raise SystemExit(f"Corrupt cache entry {entry}. Use a fresh cache.")
    shutil.copyfile(entry, target)
    print("HIT", target, flush=True)
    return True


def store(entry, target):
    # The caller holds the exclusive lock. The digest publishes a completed write.
    entry.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(target, entry)
    entry.with_suffix(".sha256").write_text(digest(target))
    print("MISS", target, flush=True)


def generators(cache):
    """Create a Ninja graph for misses only. Each build starts in a fresh tree."""
    gen = Path("build/gen")
    gen.mkdir(parents=True)
    inputs = {
        "font": ["assets/fonts", "assets/wanderzirkus-logo.png", "assets/palapa-wz.png"],
        "tables": [],
        "samples": ["assets/samples-cc0", "tools/sampleio.py", "tools/gen_waves.py"],
        "seek": [],
    }
    graph = ["rule gen", "  command = " + shlex.quote(sys.executable).replace("$", "$$") +
             " tools/gen_$kind.py $in $out"]
    missing = {}
    for name, dependencies in inputs.items():
        files = [Path(f"tools/gen_{name}.py")]
        for path in map(Path, dependencies):
            files.extend(sorted(f for f in path.rglob("*") if f.is_file()) if path.is_dir() else [path])
        deps = [(str(p), digest(p)) for p in files]
        source = ""
        if name == "seek":
            source = gen / "felucca_samples.h"
            deps.append(("samples", sample_key))
        task = key(HOST, deps)
        if name == "samples":
            sample_key = task
        target = gen / f"felucca_{name}.h"
        entry = cache / "headers" / task
        if not restore(entry, target):
            missing[entry] = target
            graph.extend([f"build {target}: gen {source}", f"  kind = {name}"])
    if missing:
        ninja = Path("build/generated.ninja")
        ninja.write_text("\n".join(graph) + "\n")
        subprocess.run(["ninja", "-f", ninja], check=True)
        for entry, target in missing.items():
            store(entry, target)


def phase(name, cache):
    # Import only the selected checkout's build drivers and pin the same date
    # as the isolated release reproduction. No change to the repository scripts.
    sys.path.insert(0, str(Path.cwd() / "tools"))
    import build
    original = build.tc

    def tc(tool, *args):
        if tool != "cc" or "-c" not in args or "-o" not in args:
            return original(tool, *args)
        if build.FW / "src/felucca.c" in args:
            args = ("-Wno-builtin-macro-redefined", '-D__DATE__="Dec  6 2026"', *args)
        dest = args.index("-o")
        if dest != len(args) - 2:
            raise SystemExit("Unexpected compiler output options")
        target = Path(args[-1])
        # Keep absolute paths and line markers. A relocated SDK can cost hits
        # but will never silently change __FILE__ or shadow an included header.
        flags = [str(a.relative_to(build.SRC)) if isinstance(a, Path) else a for a in args[:dest]]
        flags[flags.index("-c")] = "-E"
        cpp = subprocess.check_output([build.toolchain() / "pi32v2/bin/clang", "-target", "pi32v2", *flags])
        entry = cache / "objects" / key(flags, sha256(cpp).hexdigest())
        if not restore(entry, target):
            original(tool, *args)
            store(entry, target)
        return ""

    build.tc = tc
    if name == "base":
        build.generate = lambda: generators(cache)
        sys.argv = ["tools/build.py"]
        raise SystemExit(build.main())
    import build_headphone
    sys.argv = ["tools/build_headphone.py", "--package"]
    raise SystemExit(build_headphone.main())


def build_one(work, env, revision, edits, cache=None):
    ref.git(ROOT, "clone", "--quiet", "--no-checkout", "--shared", str(ROOT), str(work))
    ref.git(work, "-c", "core.autocrlf=false", "checkout", "--quiet", "--detach", revision)
    for path, content in edits.items():
        dest = work / path
        if not dest.resolve().is_relative_to(work) or not dest.is_file() or dest.is_symlink():
            raise SystemExit(f"Only existing regular source files may be overlaid: {path}")
        dest.write_bytes(content)
    if cache:
        commands = [[SCRIPT, "--phase", p, "--cache", cache] for p in ("base", "headphone")]
    else:
        commands = [["tools/build.py"], ["-c", ref.HEADPHONE_BUILD, "--package"]]
    with (work.parent / (work.name + ".log")).open("w") as log:
        for cmd in commands:
            subprocess.run([sys.executable, *cmd], cwd=work, env=env,
                           stdout=log, stderr=subprocess.STDOUT, check=True)
    hashes = {p: digest(work / "build" / p) for p in ref.OUTPUTS}
    if hashes["loader/ota.bin"] != ref.OUTPUTS["loader/ota.bin"]:
        raise SystemExit("Update loader changed")
    return hashes


def run(options, cache):
    tc, pack, radio = (Path(os.environ[k]).expanduser().resolve(strict=True)
                       for k in ("JIELI_TOOLCHAIN", "AC79_SDK", "AC79_BT_SDK"))
    ref.verify(tc, ref.TC)
    ref.verify(pack / "cpu/wl82/tools", ref.PACK)
    revision = ref.git(ROOT, "rev-parse", "--verify", "--end-of-options",
                       options.revision + "^{commit}").decode().strip()
    if ref.git(ROOT, "rev-parse", "drum-v1.0.1^{commit}").decode().strip() != ref.UPDATE_REF or \
            ref.git(ROOT, "describe", "--tags", "--abbrev=0", "--match", "drum-v*", revision).strip() != b"drum-v1.0.1":
        raise SystemExit("Unexpected update reference")
    edits = {}
    for arg in options.overlay:
        path = Path(arg)
        if path.is_absolute() or ".." in path.parts or path.parts[0] not in ("tools", "assets", "firmware", "tests"):
            raise SystemExit(f"Invalid overlay path: {arg}")
        edits[path] = (ROOT / path).read_bytes()
    reference = revision == ref.WZ26 and not edits
    print(f"Revision {revision}, overlays {list(map(str, edits))}", flush=True)
    cache = cache / key(digest(SCRIPT), digest(Path(ref.__file__)), ref.TC, ref.PACK, ref.RADIO, HOST)
    cache.mkdir(exist_ok=True)
    output = cache / "reference"
    if reference and output.exists() and not options.compare_clean:
        ref.git(radio, "cat-file", "-e", ref.RADIO + "^{commit}")
        ref.verify(output, ref.OUTPUTS)
        print("Verified reference cache hit", output)
        return
    # Clang includes absolute SDK paths in line markers. Reuse a *name*, never
    # any files from a previous build. Preserve failed runs for diagnosis too.
    run_dir = cache / "work"
    run_dir.mkdir()
    archive = Path(tempfile.mkdtemp(dir=cache, prefix="run-")) / "work"
    print("Build and logs after exit", archive, flush=True)
    try:
        execute(run_dir, cache, options, tc, pack, radio, revision, edits, reference, output)
    finally:
        run_dir.rename(archive)


def execute(run_dir, cache, options, tc, pack, radio, revision, edits, reference, output):
    ref.radio_tree(radio, run_dir / "sdk")
    env = {"PATH": os.environ["PATH"], "HOME": str(Path.home()), "LC_ALL": "C.UTF-8",
           "PYTHONUNBUFFERED": "1", "JIELI_TOOLCHAIN": str(tc), "AC79_SDK": str(pack),
           "AC79_BT_SDK": str(run_dir / "sdk"), "FELUCCA_BLE": "1"}
    start = time.monotonic()
    hashes = build_one(run_dir / "cached", env, revision, edits, cache)
    print(f"Incremental driver {time.monotonic() - start:.2f} s")
    log = (run_dir / "cached.log").read_text().splitlines()
    print("Object and header hits/misses", *(sum(s.startswith(k) for s in log) for k in ("HIT ", "MISS ")))
    if reference and hashes != ref.OUTPUTS:
        raise SystemExit("Reference hash mismatch")
    if options.compare_clean:
        start = time.monotonic()
        clean = build_one(run_dir / "clean", env, revision, edits)
        print(f"Unmodified driver {time.monotonic() - start:.2f} s")
        if hashes != clean:
            raise SystemExit("Cached and clean output hashes differ")
        print("Clean app, loader and installer matched")
    if reference and not output.exists():
        staging = run_dir / "verified"
        for p in hashes:
            (staging / p).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(run_dir / "cached/build" / p, staging / p)
        ref.verify(staging, ref.OUTPUTS)
        staging.rename(output)
    print(json.dumps(hashes, indent=2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--revision", default=ref.WZ26, help="local Git revision, default frozen WZ26")
    parser.add_argument("--overlay", action="append", default=[], help="include this working-tree file")
    parser.add_argument("--compare-clean", action="store_true", help="also build without caches and compare")
    parser.add_argument("--cache", default=ROOT / "build/incremental", type=Path)
    parser.add_argument("--phase", choices=("base", "headphone"), help=argparse.SUPPRESS)
    args = parser.parse_args()
    cache = args.cache.resolve()
    if args.phase:
        phase(args.phase, cache)
    started = time.monotonic()
    cache.mkdir(parents=True, exist_ok=True)
    with (cache / ".lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        run(args, cache)
    print(f"Elapsed {time.monotonic() - started:.2f} s")


if __name__ == "__main__":
    main()

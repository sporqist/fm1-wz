#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The pinned open pi32v2 LLVM toolchain (https://github.com/jvitkauskas/pi32v2-llvm), native on Linux and Windows.

  llvm_tc.py fetch     download the release archive for this host, check its SHA-256, unpack it
  llvm_tc.py check     check the unpacked tools against their pins and print the directory

WZ_LLVM names an unpacked release directory (the one with bin/); the default is build/wz-llvm/<release>-<host>.
Every archive and every tool the firmware build runs is pinned by SHA-256 per host. Nothing of JieLi's is needed
to compile or link; the build still links JieLi's AC79 SDK libraries (Apache-2.0) and the pinned update loader."""
import hashlib
import os
from pathlib import Path
import platform
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

SRC = Path(__file__).resolve().parents[1]
RELEASE = "23.1.6-2"
COMMIT = "ecf4f2342f853ba6e18b22ea1ea50720a9b491eb"     # pi32v2-llvm, as `clang --version` and VERSION name it
WORK = SRC / "build" / "wz-llvm"
# archive SHA-256 from the release's SHA256SUMS; then the files the build runs, as unpacked (Linux: the targets of
# the clang and ld.lld links)
PINS = {
    "linux-x64": ("tar.xz", "b9aa6878a3e9863d54f7dea96ec5dd2e4f438b02a1503f7b042fa601bb5e4c22", {
        "bin/clang-23": "670589001bc7eebbe09125f872617914a803a77687b6af61b2267a8158aa2ab5",
        "bin/lld": "9514a8a0dbd3eb4c710b80d0a8cbb94d526a9aa0cbfe07ebf7af824e04347e6d",
        "bin/llvm-objcopy": "1e1772c56f28ae0354bcff5b5b70e8e981d5aca0ad6cc27ec6a3d0a5e6a7801b",
        "bin/llvm-objdump": "fbfbf9b34bb3eb17903df011aa762cf4da6026432364fddc42f3840010aba116",
        "lib/clang/23/lib/pi32v2/libclang_rt.builtins.a":
            "6a2df84b7e2aeb6368ed45654015df96280f07f7df3637bedd81d3b9ac44123b",
    }),
    "windows-x64": ("zip", "0b101ba4919c418f5708e4784bd6fc0b5c444300148e2c1fa213ddbe0d3a1d98", {
        "bin/clang.exe": "0e1a8f84a8dec893c851794d8b574218d236ac136941b6bb1d6825443f29b824",
        "bin/ld.lld.exe": "c341d08db81ae2d12b8cec617cee9139aebe56aa6a8a4a23a236a22f59a5bb37",
        "bin/llvm-objcopy.exe": "7ad23494556932cdddbfd40ba63aee04a73c314fed3c25f7ffdb5d97348b7c23",
        "bin/llvm-objdump.exe": "b4dbb544c75c1bfb61398d4275a659fabc6b7314a7218cdc97502988c018563e",
        "lib/clang/23/lib/pi32v2/libclang_rt.builtins.a":
            "ea3a357fadcade8dc46b6a99c57f599c20f3f3a6d84bd9cd411e14e56bfe5ce8",
    }),
}
TOOLS = {"cc": "clang", "ld": "ld.lld", "objcopy": "llvm-objcopy", "objdump": "llvm-objdump"}
BUILTINS = "lib/clang/23/lib/pi32v2/libclang_rt.builtins.a"


def host():
    machine = platform.machine().lower()
    if machine not in ("x86_64", "amd64"):
        raise SystemExit(f"the pinned open toolchain is checked on x86-64 only, not {machine}")
    if sys.platform == "win32":
        return "windows-x64"
    if sys.platform.startswith("linux"):
        return "linux-x64"
    raise SystemExit(f"no pinned open toolchain for {sys.platform}")


def stem(flavour=None):
    return f"pi32v2-llvm-{RELEASE}-{flavour or host()}"


def root():
    return Path(os.environ.get("WZ_LLVM") or WORK / stem()).resolve()


def exe(tool):
    name = TOOLS.get(tool, tool)
    return root() / "bin" / (name + (".exe" if host().startswith("windows") else ""))


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def fetch():
    flavour = host()
    kind, digest, _ = PINS[flavour]
    archive = WORK / f"{stem(flavour)}.{kind}"
    WORK.mkdir(parents=True, exist_ok=True)
    if not archive.exists():
        url = f"https://github.com/jvitkauskas/pi32v2-llvm/releases/download/pi32v2-{RELEASE}/{archive.name}"
        partial = archive.with_suffix(".part")
        urllib.request.urlretrieve(url, partial)
        partial.replace(archive)
    if sha(archive) != digest:
        raise SystemExit(f"{archive}: not the pinned pi32v2-llvm {RELEASE} archive")
    dest = WORK / stem(flavour)
    if not dest.exists():
        stage = WORK / (stem(flavour) + ".unpack")
        if stage.exists():
            raise SystemExit(f"remove the interrupted unpack at {stage}")
        stage.mkdir()
        if kind == "zip":
            with zipfile.ZipFile(archive) as package:
                package.extractall(stage)
        else:
            with tarfile.open(archive) as package:
                package.extractall(stage, filter="data")
        (stage / stem(flavour)).rename(dest)
        stage.rmdir()
    return check()


def check():
    flavour = host()
    base = root()
    for rel, digest in PINS[flavour][2].items():
        path = base / rel
        if not path.is_file():
            raise SystemExit(f"{path} missing: set WZ_LLVM to an unpacked pi32v2-llvm {RELEASE} "
                             "or run tools/llvm_tc.py fetch")
        if sha(path) != digest:
            raise SystemExit(f"{path}: not the pinned pi32v2-llvm {RELEASE} file")
    version = subprocess.run([exe("cc"), "--version"], capture_output=True, text=True).stdout
    if COMMIT not in version:
        raise SystemExit(f"{exe('cc')} is not pi32v2-llvm {RELEASE} ({COMMIT})")
    return base


def main():
    if sys.argv[1:] == ["fetch"]:
        print(fetch())
    elif sys.argv[1:] == ["check"]:
        print(check())
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()

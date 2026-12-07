#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
set -eu
scripts=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
mkdir -p "$WZ_DEPS"
cd "$WZ_DEPS"
exec 9>.bootstrap.lock
flock 9
stage=$(mktemp -d "$PWD/.install.XXXXXX")
trap 'rm -rf "$stage"' EXIT
sh "$scripts/get_toolchain.sh" "$PWD"
sdk() {
    if [ ! -d "$1" ]; then
        git -c core.autocrlf=false clone --depth 1 --branch "$2" https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git "$stage/$1"
        test "$(git -C "$stage/$1" rev-parse HEAD)" = "$3"
        mv "$stage/$1" .
    fi
    test "$(git -C "$1" rev-parse HEAD)" = "$3" || { echo "Unexpected SDK revision in $1" >&2; exit 1; }
}
sdk package AC79NN_SDK_V1.2.1_2023-12-13 d179b4484759423312073f5fbb232501aa491047
sdk bt AC79NN_SDK_V1.2.13_2026-04-20 64afb30b805af5f5d3c2e6471e970c3fd0ba40ad
# Build from the exact SDK objects, even with a user's CRLF or sparse checkout.
# Keep local SDK trees untouched. Reuse only a byte-for-byte verified export.
python3 -I -c '
from pathlib import Path
import os, sys
sys.path.insert(0, sys.argv[1])
import wz_reference as ref
import wz_report
pack = Path("package/cpu/wl82/tools").resolve()
ref.verify(pack, ref.PACK)
os.environ["JIELI_TOOLCHAIN"] = str(Path("toolchain").resolve())
os.environ["AC79_SDK"] = str(Path("package").resolve())
dest = Path("radio-export")
if not dest.exists():
    fresh = Path(sys.argv[2]) / "radio"
    ref.radio_tree(Path("bt"), fresh)
    wz_report.inputs(fresh)
    fresh.rename(dest)
else:
    wz_report.inputs(dest)' "$scripts" "$stage"

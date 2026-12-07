#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
# Download JieLi's Linux toolchain (clang 4.0.1 for pi32v2) and link it as DEST/toolchain.
#   tools/get_toolchain.sh [DEST]      (default: ~/.jieli)
set -eu
DEST="${1:-$HOME/.jieli}"
mkdir -p "$DEST"
bundle=jieli-linux-toolchains-20260730.1
sha=a1545cddbc451a06bac43eb5cd96d831470c42a97c5c0b1f98879a20fc7647bd
scripts=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
verify_tools() {
    python3 -I -c '
import sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
from wz_reference import TC, verify
verify(Path(sys.argv[2]), TC)' "$scripts" "$1"
}
if [ ! -e "$DEST/$bundle" ]; then
    tmp=$(mktemp -d "$DEST/.wz-install.XXXXXXXX")
    trap 'rm -rf -- "$tmp"' EXIT
    trap 'exit 1' HUP INT TERM
    if [ -n "${JIELI_ARCHIVE:-}" ]; then
        cp -- "$JIELI_ARCHIVE" "$tmp/compiler.tar.xz"
    else
        curl --proto '=https' --proto-redir '=https' -fL --retry 3 \
          "https://jl-update.oss-cn-shenzhen.aliyuncs.com/$bundle.tar.xz" -o "$tmp/compiler.tar.xz"
    fi
    (cd "$tmp" && printf '%s  compiler.tar.xz\n' "$sha" | sha256sum -c -)
    tar -xJf "$tmp/compiler.tar.xz" -C "$tmp" --no-same-owner
    verify_tools "$tmp/$bundle"
    mv -T -- "$tmp/$bundle" "$DEST/$bundle"
else
    verify_tools "$DEST/$bundle"
fi
ln -sfnT -- "$bundle" "$DEST/toolchain"
echo "JIELI_TOOLCHAIN=$DEST/toolchain ($bundle)"

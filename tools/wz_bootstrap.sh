#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
set -eu
mkdir -p "$WZ_DEPS"
cd "$WZ_DEPS"
exec 9>.bootstrap.lock
flock 9
stage=$(mktemp -d "$PWD/.install.XXXXXX")
trap 'rm -rf "$stage"' EXIT
compiler=jieli-linux-toolchains-20260730.1
digest=a1545cddbc451a06bac43eb5cd96d831470c42a97c5c0b1f98879a20fc7647bd
if [ ! -d "$compiler" ]; then
    curl -fL --retry 3 "https://jl-update.oss-cn-shenzhen.aliyuncs.com/$compiler.tar.xz" -o "$stage/compiler.xz"
    printf '%s  %s\n' "$digest" "$stage/compiler.xz" | sha256sum -c -
    tar -xJf "$stage/compiler.xz" -C "$stage"
    mv "$stage/$compiler" .
fi
sdk() {
    if [ ! -d "$1" ]; then
        git clone --depth 1 --branch "$2" https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git "$stage/$1"
        test "$(git -C "$stage/$1" rev-parse HEAD)" = "$3"
        mv "$stage/$1" .
    fi
    test "$(git -C "$1" rev-parse HEAD)" = "$3" || { echo "Unexpected SDK revision in $1" >&2; exit 1; }
}
sdk package AC79NN_SDK_V1.2.1_2023-12-13 d179b4484759423312073f5fbb232501aa491047
sdk bt AC79NN_SDK_V1.2.13_2026-04-20 64afb30b805af5f5d3c2e6471e970c3fd0ba40ad

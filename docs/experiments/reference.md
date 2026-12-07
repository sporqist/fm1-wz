# WZ26 vendor reference

The [Stage 0](../WZ-STAGE-0.md) reference command builds [14d2468](https://github.com/sporqist/fm1-wz/commit/14d2468) from its Git objects. It deliberately ignores later edits to the firmware and does not install anything. Use this reference to compare future builds. Keep normal development on the current checkout.

## Prepare Linux x86-64 or WSL

Use a full clone of this fork with tags, Git, curl, xz, tar, a C compiler and Python 3 with Pillow. The measured run used Debian, GCC 14.2, Python 3.13.5 and Pillow 11.1.0. Use fresh directories for these one-time steps. The two SDK revisions serve different purposes.

```sh
set -eu
deps="$HOME/.local/share/fm1-wz/reference"
mkdir -p "$deps"
sh tools/get_toolchain.sh "$deps"

sdk=https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git
git clone --depth 1 --no-checkout --branch AC79NN_SDK_V1.2.13_2026-04-20 "$sdk" "$deps/radio"
git clone --depth 1 --no-checkout --branch AC79NN_SDK_V1.2.1_2023-12-13 "$sdk" "$deps/pack"
git -C "$deps/pack" -c core.autocrlf=false checkout d179b4484759423312073f5fbb232501aa491047 -- \
    cpu/wl82/tools/uboot.boot cpu/wl82/tools/cfg_tool.bin cpu/wl82/tools/cfg/eq_cfg_hw.bin
```

The [installer](../../tools/get_toolchain.sh) checks the SHA-256 of the 20260730.1 compiler archive before extraction and rechecks five tool hashes on reuse. For offline installation set `JIELI_ARCHIVE` to the original tar.xz file. A corrupted test archive was rejected before extraction.

The radio checkout can be sparse. The runner reads the locked commit directly with line-ending conversion disabled, including `cpu/wl82/liba/lib_sbc_eng.a`. For development builds, also run `git -C "$deps/radio" checkout --detach 64afb30b805af5f5d3c2e6471e970c3fd0ba40ad` in this fresh clone. The archive in SDK 1.2.13 matches the previously supplied file byte for byte. A copy from an earlier build is unnecessary. Two of the three packaging files in SDK 1.2.13 differ from the WZ26 pins, so supply the 1.2.1 files separately.

## Run from the repository root

```sh
deps="$HOME/.local/share/fm1-wz/reference"
export JIELI_TOOLCHAIN="$deps/jieli-linux-toolchains-20260730.1"
export AC79_BT_SDK="$deps/radio"
export AC79_SDK="$deps/pack"
python3 tools/wz_reference.py --twice
```

Omit `--twice` for a single check. The [runner](../../tools/wz_reference.py) creates an ignored `build/reference-*` directory, two clean detached clones with different path lengths, and a common read-only input set for the builds. Both clones borrow Git objects from this repository. Retain the source repository if keeping those scratch clones. The command checks the vendor executables, plugin, packaging files and public update tag. WZ26 also checks archive, configuration, codec and loader hashes. Each run has its own log. A successful invocation writes `reference.json` with elapsed build times and verified hashes.

## Separate public source and stack comparison

Run `python3 tools/wz_public_baseline.py` with the same environment to build the committed HEAD and [drum-v1.0.1](https://github.com/DeadActive/Hortator/commit/c8cca2ce9a6a1ba5a055ef3bd4aadc9ef5237bb4) in the default configuration without Bluetooth. The [comparison](../../tools/wz_public_baseline.py) leaves the repository's original `frozen-base-11` pin and its build directory untouched. That object is missing here. This is a public alternative for WZ development with different coverage. The optional `--suite` also runs the legacy suite using an isolated WZ26 source pin. It still reports the unavailable historical comparison as skipped.

On 7 December at `972c8f7`, all 50 independently compiled frozen functions matched the public release. The comparison self-test caught changes to branches, stores, offsets, masks and calls. For inlined helpers the script compares the source of the loader, startup, storage, USB, OTA and HAL. Two HAL headers contain additional WZ26 helpers for the audio jack, interrupt state and fixed-point arithmetic. The script checks both complete headers against WZ26 and retains the original source guard's boot checks.

The static main path used 2,900 of 24,320 bytes, up from 2,880. Interrupt paths used 1,312 of 7,936 bytes, down from 1,544. The Classic build has cooperative task switches that explicitly replace the stack pointer. The non-Bluetooth stack analyzer rejects that instruction. These numbers cannot establish Classic stack headroom. Measure all active stacks separately on the hardware.

## Reproduction results

Two unmodified builds from fresh paths on 7 December 2026 agreed with each other. Against the original 6 December app, exactly one byte changed at offset 325201, counting from zero. The About page in `firmware/src/ui_menu.c` embeds the compiler's `__DATE__`. The vendor compiler ignored `SOURCE_DATE_EPOCH=0` in a preprocessor probe. The runner supplies the historical date only as a compiler definition on the WZ26 core compilation. No post-link patching is needed.

The final `--twice` run reproduced the original application, loader and installer byte for byte in both fresh checkouts. They ran concurrently in 104.13 and 104.09 seconds on WSL, including checkout and excluding initial SDK extraction. A deliberately mismatched loader hash was rejected. The compiler archive was downloaded independently and all five tool hashes matched the installed vendor bundle.

| Output | Bytes | Reference SHA-256 |
| --- | ---: | --- |
| Application | 580,780 | `e323cf3292d489b849e03b202f711852694cd51eb8877431899a26ec55dd9106` |
| Loader | 6,493 | `cc98eed224299fa42ca22a546073e0f8b98d8362e26b5f325a9aaeab287bdf5d` |
| Installer | 609,649 | `43d42a74af23894eb5c02e4e162009830354df59ee0c9118ffc9937e434d8285` |

## Verification limits

The WZ26 package checks the pinned loader, the public `drum-v1.0.1` update sources, 65 selected update functions against the same core linked with a radio stub, memory placement and Bluetooth boot. It also runs host audio and display checks. This does not exercise hardware.

The separate upstream frozen source, binary and stack comparisons require `frozen-base-11` at `33ef0f3f2e2461d9092fb2394896aa48352f2294`. On 7 December 2026 the public Hortator remote advertised tags only through `frozen-base-7` in that series and refused a direct fetch of the pinned object. The public release comparison has different coverage. Leave the original pin intact. Obtain the exact missing Git object and tag from the maintainer or review a replacement independently before reporting those comparisons as passed.

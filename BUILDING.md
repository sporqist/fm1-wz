# Building Felucca

For the Wanderzirkus installers, use `make -j2 release` on x86-64 Linux (the open LLVM build; `make wifi-vendor` is the JieLi fallback). The [Wanderzirkus build guide](WANDERZIRKUS.md#build-from-source) covers the host checks, compiler comparisons, and package outputs.

The build makes three files in `build/`:

| File | What |
| --- | --- |
| `felucca.bin` | the firmware app |
| `loader/ota.bin` | the update loader |
| `felucca.fwsc` | the installable package (app + loader) |

## Prerequisites (macOS)

- Python 3 with Pillow: `pip3 install Pillow`
- Docker Desktop. The JieLi toolchain is Linux x86-64 only; the build runs each tool in a
  `linux/amd64` `debian:bookworm-slim` container (Rosetta on Apple silicon). Keep the source
  tree in a folder Docker can share, e.g. under `/Users`.
- The JieLi Linux toolchain (clang 4.0.1 for pi32v2, from JieLi's package server):

  ```
  tools/get_toolchain.sh            # installs to ~/.jieli/toolchain
  ```

- The JieLi AC79 SDK (Apache-2.0). The package uses three of its files
  (`cpu/wl82/tools/uboot.boot`, `cfg_tool.bin`, `cfg/eq_cfg_hw.bin`); they are not part of this tree.

  ```
  git clone --depth 1 --branch AC79NN_SDK_V1.2.1_2023-12-13 \
      https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git ~/fw-AC79_AIoT_SDK
  ```

- Node.js (optional, for the web tests).

On Linux x86-64 the toolchain runs natively and Docker is not needed.

## Build

```
./build.sh
```

`JIELI_TOOLCHAIN` and `AC79_SDK` override the default locations
(`~/.jieli/toolchain`, `~/fw-AC79_AIoT_SDK`).

`./build.sh --release 0.9-beta` makes a release build: the package identity becomes
`FM-1_909` and the version string `0.9-BETA`; the package is `build/felucca-0.9-beta.fwsc`.

Build options (environment, `0` or `1`; defaults in `firmware/src/felucca.c`):

| Flag | Default | |
| --- | --- | --- |
| `FELUCCA_FLASH` | 1 | settings, presets and projects in flash |
| `FELUCCA_OTA` | 1 | update entry (needs `FELUCCA_FLASH`) |
| `FELUCCA_CDC` | 1 | USB serial console |
| `FELUCCA_UART` | 0 | TRS MIDI IN (not tested on hardware) |

## Wanderzirkus release build: the open LLVM (Linux and Windows), vendor compiler as fallback

The Wanderzirkus Wi-Fi edition (WZ1.0-RC1) is built for release with the open
[pi32v2 LLVM 23.1.6-2](https://github.com/jvitkauskas/pi32v2-llvm/releases/tag/pi32v2-23.1.6-2), natively on x86-64
Linux and on Windows (PowerShell, no WSL). `tools/llvm_tc.py` pins the release archive and the compiler, linker,
objcopy, objdump and builtins by SHA-256 for each host; Linux and Windows make the same bytes. The update loader stays
the pinned, JieLi-built `build/loader/ota.bin` (`tools/frozen_base.txt`): it is never rebuilt by the open compiler.
The decision, the measurements and the status of the hardware rounds are in
[docs/experiments/llvm.md](docs/experiments/llvm.md). The open build is host- and emulator-verified. The hardware
rounds qualify it, with the vendor build as the fallback.

Inputs (from `make bootstrap` on Linux, or a copy of them on Windows):

| Variable | What | Checked |
| --- | --- | --- |
| `AC79_BT_SDK` | the AC79 SDK 1.2.13 radio export (`$WZ_DEPS/radio-export`) | tree hash `SDK_SHA` |
| `AC79_SDK` | the SDK 1.2.1 package, or only its `cpu/wl82/tools` `uboot.boot`, `cfg_tool.bin`, `cfg/eq_cfg_hw.bin` | per-file hash |
| `WZ_LOADER` | the pinned update loader (default `build/loader/ota.bin`, made by `make loader`) | `LOADER_SHA256` |
| `WZ_LLVM` | optional: an unpacked toolchain instead of `build/wz-llvm` | per-binary hash |

Linux:

```sh
make bootstrap
make wifi                   # loader, then WZ1.0-RC1 with the open LLVM, host suites, gates, region headroom
make release                # bootstrap, host checks, the edition
```

The image is `build/headphone-session-wz1.0-rc1-llvm/`. `make wifi-vendor` builds the same sources with the JieLi
compiler into `build/headphone-session-wz1.0-rc1/` (the fallback, and the reference of the emulator comparison).
The Bluetooth-session edition (WZ26) is no longer built.

Windows (PowerShell):

```powershell
$env:AC79_BT_SDK = "$env:LOCALAPPDATA\fm1-wz\reference\radio-export"
$env:AC79_SDK = "$env:LOCALAPPDATA\fm1-wz\reference\pack"
$env:WZ_LOADER = "$env:LOCALAPPDATA\fm1-wz\reference\loader\ota.bin"      # from the Linux `make loader`
python tools/llvm_tc.py fetch
python tools/build.py --toolchain llvm            # build/headphone-session-wz1.0-rc1-llvm
```

Each build runs the same gates as the vendor one and stops on any failure, with no whitelist: the dataflow ROM
guard, RAM code inside `.ram_text`, the update path against its reference core, the Bluetooth boot, the BLE RAM gate,
the Wi-Fi DMA buffers below `0x01C20000` and the loader pin. `python3 tools/wz_regions.py BUILD_DIR` prints the headroom of
every region (app flash, RAM code, static RAM, pool, no-init). `python tests/wz_rom_guard_test.py` tests the guard.
`tools/wz_emu_diff.py` replays the same input on the vendor and the open package in fm1-emu (frames, audio, SAFE START,
knob input at 1x to 3x). `--release` is the original Felucca package and stays vendor-only. The CI workflow
`wz-llvm.yml` builds the edition on Linux and Windows, rebuilds them to prove them reproducible, compares the hashes
and runs the vendor fallback and the emulator comparison.

## Samples

The CC0 instrument samples that the SAMPLE engine uses are in `assets/samples-cc0/`
(Versilian Studios, see `ATTRIBUTION.txt` there). `tools/fetch_cc0.py` downloads them
again from the source repositories. Without that folder the build still works and the
SAMPLE engine has only the generated drum kit.

## Tests

```
tests/run_tests.sh
```

Runs the host tests (flash storage, user presets, MIDI parser, update entry, update
loader, a DSP render, the 4-track mix, project formats, the SLICER, the regression suite,
the command-line installer) and, with Node.js, the web page tests. Run it after `./build.sh`
(it uses `build/` and needs `AC79_SDK` set as for the build).

The regression suite (`tests/regress.c`) renders every engine and preset and compares a
hash of each render with `tests/golden.txt`; it also checks levels, voices and the CPU
cost (`tests/cpu_baseline.txt`, `tests/target_budget.txt`). After an intended change of
the sound, `GOLDEN_UPDATE=1 sh tests/run_tests.sh` rewrites the hashes; `BUDGET_UPDATE=1`
does the same for the cost files.

## Install

Use the web installer in Chrome or Edge:
<https://hugelton.github.io/Felucca/webapp/installer/>. It installs the released package.

From the command line (needs `pip3 install python-rtmidi`; with two FM-1s connected say which one, `--unit A|B` or `--flash-id HEX`: units are told apart by the id in their handshake reply, see `tools/fm1_ident.py`):

```
python3 tools/fm1_install.py build/felucca.fwsc
python3 tools/fm1_install.py --info          # identity of the connected FM-1
```

To keep a Wi-Fi edition build for later crash tracing, `WZ_PKG_DIR=<folder> make store` copies the last `make wifi`
package there as `WZ-<version>-<branch>-<sha7>[-diag].fwsc` with its `.sha256`, `.elf`, `.map`, `.json` (build report)
and `.lines.json` (`tools/wz_store.py`); `fm1_install.py` notes each install in that folder's `installed.jsonl`.
`python3 tools/fm1_crash.py` then prints each connected diagnostics build's reset cause, breadcrumbs and crash
addresses as function+offset with file:line (`--flash-id HEX` for one unit, `--record FILE` for a saved readout).

Or, to install your own build from the web installer, make a local copy of the site and open it from `localhost`
(Web MIDI needs a secure context):

```
python3 web/make_site.py build/felucca.fwsc dev /tmp/felucca-site
cd /tmp/felucca-site && python3 -m http.server 8000
# open http://localhost:8000/webapp/installer/
```

Installing firmware is at your own risk. If an install fails and the FM-1 no longer
starts, recovery needs [FM-1-transporter](https://github.com/kurogedelic/FM-1-transporter).

# C1 and C3 · Open pi32v2 compiler probe

**Decision on 8 December 2026: adopt for WZ 1.0, pending hardware.** WZ26 and WZ1.0-RC1 are released from the open pi32v2 LLVM build (`make firmware wifi`). The JieLi build stays as the documented fallback (`make firmware-vendor wifi-vendor`, same sources, same gates, its own installer). The update loader is the pinned JieLi-built `ota.bin` in both. Everything below is verified on the host and in the fm1-emu emulator. Nothing was flashed. The hardware rounds (one instrument, then the pair) qualify the open build; if they fail it, the fallback ships.

The earlier decision (7 December: keep the vendor compiler, three ROM findings) is kept below as the probe record. All three findings are resolved (C1 status table).

## Status of the C1 findings (8 December 2026)

| Finding of the probe | Status |
| --- | --- |
| Three constants trip the ROM guard (`core_fml_rx`, `ssnap_trigger`, `scrak_render`) | **Resolved.** The guard follows ROM-window constants by dataflow and is tested with negative fixtures (`tests/wz_rom_guard_test.py`, 30 tests). Both open images pass with no whitelist: no value that may be a ROM address is used as an address or leaves the analysis. The five numbers it followed (the three above, plus two in the SDK's `hci_controller_init`) are listed on every build. A pattern bug in the guard's immediates (a backspace and a SOH character where `\b` and `\1` belong) is fixed. |
| Vendor/open emulator divergence: fast encoder input and a boot offset (C4) | **Resolved**, two causes, both in the firmware. (1) `enc_drop` read the encoders at the end of a `ui_input` pass and lost a detent that the scan completed during the pass; whether it did depended on the pass's length, so on the compiler. (2) the LCD power-on waits were counted loops, whose length is the compiler's; they are timed with TIMER4. Table below. |
| Update path, loader | **Open for hardware only.** The loader is the pinned vendor-built `ota.bin`, byte-identical in both builds. The update path in the app is compiled by LLVM and matches the reference core linked by the same compiler (60 functions; the vendor build has 65, the five small helpers `ota_in_area`, `ota_now_ms`, `ota_wr16`, `ota_wr32`, `uac_s16` are inlined). Only 7 of the 60 have the vendor build's instruction text, so equivalence with the vendor code is not shown by listing; the hardware round must exercise USB update and SAFE START recovery with the open image. |
| RAM code region at 20 B spare (WZ26) | **Open, accepted.** Both editions have 20 B left in the 24,576 B RAM-code region (vendor: 132 B). The linker stops any growth. A new SDK or a change to the RF trim code must be checked against it. |
| Stack headroom | **Not measurable.** `tools/stack_depth.py` stops on `fm1_ctx_switch` (`sp = r1`) for the vendor and the open image alike. |
| Hardware | **Not done.** Timing, sound, radio behaviour and heat are untested on the open images. |

### Headroom per region, release images

`python3 tools/wz_regions.py build/headphone-session-<edition>[-llvm]`. Bytes, same sources.

| Region (limit) | WZ26 open LLVM | WZ26 JieLi | Wi-Fi open LLVM | Wi-Fi JieLi |
| --- | ---: | ---: | ---: | ---: |
| App flash image (581,564) | 570,720 / 10,844 spare | 578,032 / 3,532 | 563,596 / 17,968 | 570,992 / 10,572 |
| RAM code `.ram_text` + `.ram_bss` (24,576) | 24,556 / **20** | 24,444 / 132 | 24,556 / **20** | 24,444 / 132 |
| of it `.ram_text` | 6,928 | 6,816 | 6,928 | 6,816 |
| Static RAM `.data` + `.bss` (98,304; BLE gate 94,160) | 92,928 / gate 1,232 | 93,052 / 1,108 | 90,520 / 3,640 | 90,600 / 3,560 |
| Pool (344,064) | 335,672 / 8,392 | 335,676 / 8,388 | 332,484 / 11,580 | 332,488 / 11,576 |
| No-init (15,696) | 15,664 / 32 | 15,664 / 32 | 15,664 / 32 | 15,664 / 32 |

Gates on both open images (no whitelist, the same code as the vendor build): the ROM guard, RAM code with 2,271 instructions and 204 calls all inside `.ram_text` and no XIP address, the update path against its reference core, the Bluetooth boot reachability check, the BLE RAM gate, the Wi-Fi DMA buffers inside `0x01C08000..0x01C20000` (a linker assertion), the vendor-trim guard and the loader pin.

### Emulator comparison, JieLi and open build (C4)

`python3 tools/wz_emu_diff.py [--wifi] [--speed N] JIELI.fwsc OPEN.fwsc` in the pinned fm1-emu at 240 MHz. It replays the panel workflow, SAFE START and fast knob input (detents 20-140 ms apart, bursts of 8 and 9, both directions, the SELECT knob and a track knob) on both packages; `--speed 2` and `--speed 3` turn the knobs two and three times faster (10 and 6.7 ms apart). The PCM must match byte for byte; screens are compared as states (a redraw that lands one 16 ms frame earlier or later is not a difference).

| Builds compared | Screens | Audio |
| --- | --- | --- |
| Before both fixes (`3f3ad73`) | fast knobs differ from the first checkpoint | differs from stereo frame 97,427 (WZ26) and 97,463 (Wi-Fi) |
| Encoder fix only | fast knobs differ from the first checkpoint (the boot is still offset) | differs from the same frame |
| LCD wait fix only | panel and fast knobs differ (run at 1x and 3x): clicks lost or misread | identical |
| **Both (this branch)** | **identical, WZ26 and Wi-Fi, at 1x, 2x and 3x** | **identical: WZ26 280,147 / 101,470 / 282,352 stereo frames (panel / SAFE START / fast knobs), Wi-Fi 527,735 / 101,470 / 282,352** |

With both fixes 8 to 40 of 144 to 748 frames per case hash differently, always the frame that is caught half way through a redraw one frame earlier or later; none changes a held screen. The pinned checkpoints of `tools/wz_emu.py` (the LCD frames, the audio hash and the SAFE START USB identity) pass on the four packages: JieLi and open, WZ26 and Wi-Fi. The Wi-Fi audio pin moved (`84a846ae…` to `bc97af3b…`): the LCD wait change moves the boot's phase against the sequencer. Both compilers give the new value; WZ26's audio pin did not move.

### Reproducibility

Two builds from clean clones on Linux give the same bytes, the same as the Linux builds from the working tree and as native Windows (PowerShell, Python 3.11, the Windows archive of the same release): WZ26 `felucca.bin` `27b01f9c…`, `.fwsc` `13254887…`; Wi-Fi `felucca.bin` `fd98746d…`, `.fwsc` `d84c0c86…`. The JieLi builds reproduce too (`dbad52b3…`, `c8cb6810…`). The Wi-Fi link no longer carries three vendor inputs with identical bytes ([vendor-libs.md](vendor-libs.md), V5 and V6).

## Probe record (7 December 2026)

The original probe: measured on the then-current WZ26 source.

## Result

Both Linux x64 under WSL and native Windows x64 compiled the same WZ26 source using [pi32v2 LLVM 23.1.6-2](https://github.com/jvitkauskas/pi32v2-llvm/releases/tag/pi32v2-23.1.6-2), with archive hashes pinned separately for each platform. Clang and LLD compiled and linked the 13 units including startup assembly, Classic Bluetooth and SBC. This retained the pinned AC79 SDK 1.2.13 radio libraries. It used the existing vendor-generated WZ26 inputs and memory map. The app payload had the same SHA-256 on both hosts, `2b779cce0e3be6a30f3e9ab1690c761bceaf1c88a858347f4ded0704a512875c`.

| Measured bytes | Vendor WZ26 | Open LLVM |
| --- | ---: | ---: |
| Loadable application | 580,780 | 573,040 |
| Flash remaining | 784 | 8,524 |
| Static RAM including alignment | 93,180 | 92,860 |
| Pool | 335,676 | 335,672 |
| RAM-resident code | 6,816 | 6,928 |
| Spare in RAM code and adjacent BSS region | 132 | 20 |

The 7,740-byte saving applies to this WZ26 build only. RAM code is now very close to its boundary. Neither timing, sound, runtime safety nor the Wi-Fi build is established by these sizes.

### C2 cross-check with AC79 SDK 1.2.14

The second Linux run used the detached checkout from [the SDK comparison](../../tools/wz_sdk14.py). The probe checks the exact modified SDK pin table and the separate vendor baseline hash. It leaves the 1.2.13 results in place.

| Measured bytes on 1.2.14 | Vendor | Open LLVM |
| --- | ---: | ---: |
| Loadable application | 581,524 | 573,556 |
| Flash remaining | 40 | 8,008 |
| Static RAM including alignment | 93,220 | 92,884 |
| Pool | 335,676 | 335,672 |

LLVM saved 7,968 bytes compared with the same SDK on the vendor compiler. The application SHA-256 was `d90abb4434ca668227cf463ca76615fbe6a927b11cf3f3699c2df6d46542ba22`. The same assembly and relocation comparisons passed. The RAM-code region again had only 20 bytes free. The audit also stopped on the same three constants, so updating the SDK alone cannot address the release blocker.

## Reproduce

Follow the [reference instructions](reference.md) to produce a verified run. Use its printed directory for `run`. Keep the same Linux vendor toolchain for the optional independent audit. Use Python with Pillow and Git, plus tar extraction filters on Linux. Execute from the main repository root. The probe writes to ignored `build/wz-llvm` only. Use `--fetch` once per platform, then omit it.

```sh
export WZ26_TREE="$run/one"
export AC79_BT_SDK="$run/sdk"
python3 -B tools/wz_llvm_probe.py --fetch
python3 -B tests/wz_llvm_test.py
python3 -B tools/wz_llvm_probe.py --audit
```

The final command intentionally returns failure while the ROM findings remain. Inspect `build/wz-llvm/probe-linux-x64/audit.json`. The first two commands exercise linking and comparison independently of the vendor inspection step.

For native Windows, use the same reference folder through its Windows path. Set `$run` first.

```powershell
$env:WZ26_TREE = (Resolve-Path "$run/one").Path
$env:AC79_BT_SDK = (Resolve-Path "$run/sdk").Path
python -B tools/wz_llvm_probe.py --fetch
python -B tests/wz_llvm_test.py
```

Each host saves the command arguments and outputs for each step in `build/wz-llvm/probe-<platform>`. The probe produces an ELF and extracted sections for inspection only. It never packages a loader or writes a device.

For the additional Linux run, use the directory printed by `tools/wz_sdk14.py` as `sdk14`. Its results go under `build/wz-llvm/sdk14-linux-x64`.

```sh
WZ26_SDK14=1 WZ26_TREE="$sdk14/src" AC79_BT_SDK="$sdk14/sdk" python3 -B tools/wz_llvm_probe.py --audit
WZ26_SDK14=1 python3 -B tests/wz_llvm_test.py
```

## What had to change in the experiment

1. Default calls to RAM-resident `__wrap_memcpy` exceeded the signed long-branch range. The [pi32v2 toolchain](https://github.com/jvitkauskas/pi32v2-isa/blob/main/docs/TOOLCHAIN.md) accepts the large-program backend flag. Applying it to the core and codec and at LTO removed the relocation failures, but the initial application exceeded flash by 3,636 bytes.
2. Sharing core text with `-fno-function-sections` and setting the core inline threshold to zero restored fit. The SDK configuration and radio remain LTO inputs. The probe preserves WZ26's build date.
3. An initial successful link still made RAM-only RF trim code read lookup tables from flash. Disabling switch lookup conversion and requesting data sections at LTO removed those references. The vendor audit then counted 2,270 RAM instructions and 204 internal calls, with no XIP reference. The Bluetooth boot check passed.
4. Open objcopy extracted the original WZ26 application byte for byte. The startup, interrupt vector, context and ISR objects matched across assemblers in payload and all 134 relocations after removing symbol table index differences. The 31 linked startup and ISR instructions matched after normalizing relative call distances while retaining symbolic targets. Negative tests replay the saved output with an omitted interrupt barrier, changed call, redirected IRQ and incorrect stack target.

## Before considering a release (as found on 7 December; see the status table above)

The unchanged ROM guard flags three constants in both Linux builds. The disassembly and emitted LLVM IR point to integer arithmetic in each case.

| PC and loaded bit pattern | Observed use |
| --- | --- |
| `0x02003946` · `0xffc1be7f` | `core_fml_rx` compares against −4,080,001. The optimized IR uses an unsigned comparison for the [live event acceptance window](../../firmware/src/bt_live.c), from −10 to +160 ms at 24,000 ticks/ms. The taken branch returns. The fall-through either returns through the queue-full path or overwrites the register before use. |
| `0x0200ea7c` · `0xffcccccd` | In [ssnap_trigger](../../firmware/src/dm_snare.c), the compiler adds 2,516,582 then −3,355,443 to the clamped signal. The net −838,861 equals −Q24(0.05). The result is stored as a value through a separate base register, then the constant register is overwritten. |
| `0x0200f1d2` · `0xffcccccc` | In [scrak_render](../../firmware/src/dm_snare.c), the two oscillator terms include a preceding +1,677,722 from the stack. Adding −3,355,444 gives the intended −Q24(0.1) bias. The register is then overwritten before the fixed-point multiply. |

No dereference of those immediates was observed. Keep the existing failure until a separate review can distinguish these uses from real ROM references with negative test cases. Do not whitelist addresses or functions.

Next run full update-path equivalence, stack and radio allocation checks, emulator boot and audio differential tests. Measure the Wi-Fi edition separately. Preserve the vendor loader and require authorized hardware tests before promoting the compiler. The [backend notes](https://github.com/jvitkauskas/pi32v2-isa/blob/main/docs/LLVM.md) describe SDK bitcode support and target limitations.

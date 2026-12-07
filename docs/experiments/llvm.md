# C1 and C3 · Open pi32v2 compiler probe

**Decision on 7 December 2026.** Keep the WZ26 vendor toolchain for releases. The open compiler is a useful second build and its assembler and object tools can cross-check the reference. The candidate fails three existing ROM guard checks. No firmware was installed.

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

## Before considering a release

The unchanged ROM guard flags three constants in both Linux builds. The disassembly and emitted LLVM IR point to integer arithmetic in each case.

| PC and loaded bit pattern | Observed use |
| --- | --- |
| `0x02003946` · `0xffc1be7f` | `core_fml_rx` compares against −4,080,001. The optimized IR uses an unsigned comparison for the [live event acceptance window](../../firmware/src/bt_live.c), from −10 to +160 ms at 24,000 ticks/ms. The taken branch returns. The fall-through either returns through the queue-full path or overwrites the register before use. |
| `0x0200ea7c` · `0xffcccccd` | In [ssnap_trigger](../../firmware/src/dm_snare.c), the compiler adds 2,516,582 then −3,355,443 to the clamped signal. The net −838,861 equals −Q24(0.05). The result is stored as a value through a separate base register, then the constant register is overwritten. |
| `0x0200f1d2` · `0xffcccccc` | In [scrak_render](../../firmware/src/dm_snare.c), the two oscillator terms include a preceding +1,677,722 from the stack. Adding −3,355,444 gives the intended −Q24(0.1) bias. The register is then overwritten before the fixed-point multiply. |

No dereference of those immediates was observed. Keep the existing failure until a separate review can distinguish these uses from real ROM references with negative test cases. Do not whitelist addresses or functions.

Next run full update-path equivalence, stack and radio allocation checks, emulator boot and audio differential tests. Measure the Wi-Fi edition separately. Preserve the vendor loader and require authorized hardware tests before promoting the compiler. The [backend notes](https://github.com/jvitkauskas/pi32v2-isa/blob/main/docs/LLVM.md) describe SDK bitcode support and target limitations.

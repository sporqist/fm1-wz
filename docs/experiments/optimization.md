# O1–O3 · WZ26 optimization measurements

**Decision on 7 December 2026.** Keep the existing release flags and DSP implementations. The only smaller vendor link used LTO for SBC alone. It saved 116 bytes and passed the image, update comparison and Bluetooth startup checks. Its audio timing still needs measurement. These experiments compile pi32v2 objects and run host workloads. No FM-1 was programmed or timed.

## Reproduce on Linux x86-64

Build the [WZ26 reference](reference.md) and run the [open compiler probe](llvm.md) for SDK 1.2.13 first. Use the same `JIELI_TOOLCHAIN` environment and set `run` to the reference directory containing `one` and `sdk`. The host measurements used GCC 14.2 with UBSan and Clang, compiler-rt and llvm-profdata 19.1.7 on Debian under WSL.

```sh
cc19=$(command -v clang-19)
prof=$(command -v llvm-profdata-19)
python3 -B tools/wz_opt.py "$run"
python3 -B tools/wz_opt_kernels.py "$run" --host-clang "$cc19" --profdata "$prof"
python3 -B tools/wz_opt_music.py "$run" --host-clang "$cc19" --profdata "$prof"
```

Each script prints a fresh directory under `build/wz-opt-*` with logs and `results.json`. The relink matrix includes deliberately failing configurations. Inspect `failure` and `codec_checks.errors` before considering a candidate. The kernel probe can omit both host LLVM flags to skip profile consumption. No command builds a package or contacts a device.

## O1 · Selective link-time optimization

The [matrix](../../tools/wz_opt.py) retains each compiler's separately linked native core, startup, SDK bitcode and original memory map. Both control payloads matched the respective input ELF byte for byte. Vendor control also matched the frozen app hash. Values are the sum of the loadable text, RAM code and data sections in bytes, checked against the extracted binary length.

| Change from WZ26 control | Vendor | Open LLVM 23.1.6-2 |
| --- | ---: | ---: |
| Control | 580,780 | 573,040 |
| Omit `lib_sbc_eng.a` | identical | identical |
| Also omit `lib_ccm_aes.a` and `circular_buf.c.o` | unresolved AES and cbuf | unresolved AES and cbuf |
| Compile `headphone_radio.c` without LTO | 580,944 (+164) | 573,696 (+656) |
| Enable LTO for `sbc.c` and `bits.c` | **580,664 (−116)** | **572,900 (−140)** |
| Enable LTO for `headphone_audio.c` | 580,808 (+28) | 573,144 (+104) |
| Enable LTO for all three audio and SBC files | broken module at `@memcpy` | 572,976 (−64) |

Native radio required the large-program flag on both compilers to reach `__wrap_memcpy`. The codec-only vendor link left 900 bytes of application space, with 93,180 bytes of static RAM and a 335,676-byte pool, both unchanged. Its 65 update functions matched the frozen core-only link. All 229 calls in the RAM code stayed in RAM. The open compiler still requires the [independent safety review](llvm.md).

The archive omission trial applies to the WZ26 Bluetooth build. Repeat the matrix on the cloud Wi-Fi sources when available. The DSP lives inside the native core, so a separate DSP LTO trial needs a matching core-only update reference. Before promotion, check DMA buffer placement and runtime reachability, compare actual encoded packets and measure worst-case render time with the radio active.

## O2 · Profile-guided optimization

Both target compilers generated `__llvm_prf_cnts`, `__llvm_prf_data` and `__llvm_prf_names` in the isolated native kernel object. The vendor relocatable object grew from 832 to 4,476 bytes and the open one from 1,120 to 5,416. These are file sizes. No target profile runtime or collector was available in either bundle.

The vendor compiler rejected a merged LLVM 19 host profile as an unsupported format. The open compiler read it but failed object emission with an unknown relocation. Removing the single `.cg_profile` directive from the scratch assembly allowed reassembly with the same 230-byte modal function. Keep this diagnostic workaround out of release builds.

The [music probe](../../tools/wz_opt_music.py) trains Clang on 98 model and resonator cases from the firmware benchmark. It excludes the heavy kits from training and rejects overlap by rendered hash. The most frequent functions were `mulq15` (579,368,160 calls), `clamp` (326,332,302) and `qm` (185,605,448). These counts identify places to measure on the target. They do not establish per-function CPU cost.

All eight held-out stereo hashes and peaks matched across seven alternating runs per build. Each figure is median host CPU time in milliseconds to render and hash about two seconds of audio after half a second of warm-up.

| Held-out kit | Clang -O2 | With profile |
| --- | ---: | ---: |
| phys-heavy | 15.951 | 14.793 |
| phys-heavy-reson | 9.337 | 8.072 |
| heavy+filter | 10.545 | 9.751 |
| heavy+comp | 9.447 | 9.119 |
| heavy-fx+comp | 5.739 | 5.742 |
| heavy+sidechain | 9.858 | 9.349 |
| heavy-fx+sidechain | 6.068 | 5.974 |
| heavy+2acid | 11.069 | 10.535 |

## O3 · DSP arithmetic

The [kernel probe](../../tools/wz_opt_kernels.py) extracts WZ26's filter accumulation and physical model source. It compiles portable and pi32v2 versions with `-Oz` and records object disassembly. The [C harness](../../tools/wz_opt_kernels.c) also compares the current panning multiply with a wide multiply. Each cell reports portable / explicit native symbol sizes in bytes.

| Function | Vendor | Open LLVM |
| --- | ---: | ---: |
| Panning product | 6 / 10 | 6 / 10 |
| Rounded filter sum | 24 / 26 | 36 / 28 |
| Modal synthesis | 210 / 244 | 192 / 230 |

The vendor compiler already used two signed multiply-accumulates in the portable filter. Open LLVM used separate multiplies and additions there. The explicit native filter produced two signed multiply-accumulates with both compilers. Keep the bounded 32-bit pan product.

On the host, signed 64-bit C models the native instructions. UBSan, ordinary GCC and GCC with a separate training seed agreed on 28,679 gain and signal combinations, 100,000 random filter vectors plus signed rounding and cancellation edges, and 100,000 modal blocks including partial blocks and forced state extremes. Both loop orders produced hash `5c3af1e7`. The seven-run medians were 0.491 / 0.497 µs per sample-major block and 1.247 / 1.212 µs per mode-major block for ordinary / profiled GCC. These times include input generation and hashing. Target cycles, saturation behavior on silicon and maximum render deadlines remain hardware checks.

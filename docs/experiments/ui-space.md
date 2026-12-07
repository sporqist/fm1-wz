# Flash savings from shared drawing helpers

The WZ26 Classic vendor link saved **3,440 bytes**, bringing application headroom from 784 to 4,224 bytes. Static RAM, the buffer pool, the sample bank and the memory map stayed unchanged. The code paths exercised on the host produced identical pictures and encoded audio. Timing on an FM-1 remains unmeasured.

## Where the bytes went

The [reference build](reference.md) at `14d2468` had 264,182 bytes of ordinary code and 103,505 bytes of read-only data in the native core object before linker garbage collection. Its largest data items were the 58,139-byte compressed factory sample payload, 10,780 bytes of combined string literals and the 1,586-byte rim-shot click. Together with its codebooks the factory bank occupied 59,243 bytes, down from 74,424 bytes of original ADPCM. The main 2× text face already used only 475 bytes of rows plus 95 widths. Changing the drawing calls preserved the visual assets and kept extra work out of sample decoding.

The common label uses `MD_F3` at scale 2. `md_label` and `md_width` supply those defaults once, with `md_ink` and `md_bg` for the frequent theme colours. `cv_ink` and `cv_bg` similarly share rectangle setup. The original general-purpose routines remain available for accents, icons, other faces and scales. The helpers read the active colours at draw time and preserve the returned text position. `HOT` and `RATIO` share repeated column calculations. `str_append` measures the current length once and checks capacity before copying.

| Linked symbol | WZ26 bytes | With helpers | Saved |
| --- | ---: | ---: | ---: |
| `draw_columns` | 5,450 | 4,654 | 796 |
| `graph_paint` | 10,218 | 9,500 | 718 |
| `fm1_main` | 20,836 | 20,122 | 714 |
| `draw_menu` | 7,726 | 7,288 | 438 |
| `draw_graph` | 8,290 | 8,078 | 212 |
| `draw_foot` | 2,512 | 2,342 | 170 |

The full linked image includes the cost of the helpers and alignment. The vendor flags, native update comparison, SDK, project format and session protocol stayed fixed.

## Validation on 7 December 2026

The comparison used isolated WZ26 checkouts, the [pinned vendor toolchain and SDK](reference.md), the WZ26 About date and the Classic build without audio profiling. Only the nine UI source files differed. For a repeat, build both trees with `FELUCCA_BLE=1`, then run the vendor headphone build and the `ui_test`, `gfx_test`, `bt_page_test` and `redraw_test` commands from [the drum suite](../../tests/run_drum_tests.sh) in each checkout. Compare the complete relative filename sets and contents under `build/ui_shots` and compare `build/headphone-session-wz26/mix.sbc`. Use clean screenshot directories so stale files cannot mask omissions.

| Check | Observed result |
| --- | --- |
| Application payload | 580,780 → 577,340 bytes |
| Static RAM and pool | 93,180 and 335,676 bytes in both links |
| UI, graphics, Bluetooth page and incremental redraw | Both suites passed with identical bytes in all 886 PPM files |
| Simulated headphone output | Both SBC captures had SHA-256 `fc05a5415661b483311f4d3e12159dd52a05f0c090f29f4e9874ef1ef01440c6` |
| Factory sample seeks | All 127,196 zone bytes matched in forward, backward and interleaved reads |
| Update and startup | 65 update functions matched, Bluetooth boot and loader checks passed |
| RAM-only code | All 229 calls stayed inside RAM code, no flash references found |

## Additional constant-bound experiment

Many call sites in the headphone build pass the same MIDI (0 through 127) or PCM (−32,768 through 32,767) limits to the signed clamp. A separate experiment dispatched those compile-time pairs to one-argument functions using `__builtin_constant_p`. Variable bounds retained the original implementation. With the same vendor flags this reduced the Classic image to 579,980 bytes alone, or **576,524 bytes with the drawing changes**. The combination saved 4,256 bytes and left 5,040 application bytes free. Linker alignment and register allocation make the two savings non-additive.

GCC and Clang host tests checked both ranges over −40,000 through 40,000 and signed 32-bit extremes. Arguments with side effects were evaluated once. The 115 cases from [the firmware benchmark](../../tests/bench_host.c) produced the same stereo hashes and peaks over two seconds each with and without the specialization. The combined link again passed the update and boot checks, and all 886 screenshots and the SBC capture matched. Measure render deadlines on the FM-1 before drawing conclusions about execution time.

## Integrated comparison

On top of `f5e3117`, the combined optimization also scopes the held-step redraw key to grids and steps. Two Linux checkouts generated 898 identical LCD fixtures before and after the change, including LAYER. Both passed the random full-repaint comparison and Bluetooth panel tests. Vendor builds passed the loader, boot and 65 update-function checks. The Wi-Fi application used 532,476 bytes, saving 4,192 bytes versus the merged 536,668-byte control. The Classic variant with LAYER used 577,004 bytes. Static and pool sizes were unchanged. The host pair and Wi-Fi outage tests passed. Physical redraw and audio deadline measurements are still pending.

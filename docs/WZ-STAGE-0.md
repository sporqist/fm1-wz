# Stage 0 · Engineering foundation

**Goal.** Make WZ26 and its Wi-Fi successor reproducible, then find out which open tools and radio components can improve the FM-1. Stage 0 owns the experiments. [Stage 1](WZ-STAGE-1.md) ships the instrument. See the [full roadmap](WZ-ROADMAP.md).

**Status on 7 December 2026.** In progress. See the [living checklist and results](WZ-PROGRESS.md). The inventory below records the initial audit. All experiments are in scope, including the ones that may turn out to be impractical. Keep the vendor build working alongside every candidate. A smaller binary alone cannot justify a change that makes a drum hit late or makes recovery unreliable.

## 1. Recover and lock the inputs

| Component | Starting point | Stage 0 action |
| --- | --- | --- |
| Firmware | [WZ26 at 14d2468](https://github.com/sporqist/fm1-wz/commit/14d2468), based on [Hortator 44c9ad4](https://github.com/DeadActive/Hortator/commit/44c9ad4) | Preserve the exact source, compiler flags, package identity and checksums. Keep a restorable reference image outside public source. |
| Cloud workspace | WZ26-WIFI, LAYER, radio tests, Firmware Room, memory reports, packet probes and design research | Capture the base revision, tracked changes and new files on an integration branch. Review the firmware separately from experiments, browser tools and design studies. Check licences and provenance before merging. |
| Target compiler | JieLi pi32v2 Clang 4.0.1, Linux bundle `20260730.1` | Use the [verified installer](../tools/get_toolchain.sh) and keep the compiler and SDK outside temporary directories. See [reference setup](experiments/reference.md). |
| SDK | Radio checkout [1.2.13](https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK/tree/AC79NN_SDK_V1.2.13_2026-04-20) at `64afb30`. Packaging uses a separate set of [pinned files](../tools/build.py). | Lock radio libraries, configuration, headers, packaging assets and loader independently. Compare [1.2.14](https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK/tree/AC79NN_SDK_V1.2.14_2026-10-13) at `5fa84a9` in isolation. |
| Audio | [Google SBC](https://github.com/google/libsbc/commit/6e505650145c9973d08a0bdd5e5f5e1914305e40) plus a separately supplied `lib_sbc_eng.a` | Retain source hashes. Identify a reproducible source for the extra archive or prove that omitting it leaves the linked result identical. A previous build directory must never be a prerequisite. |
| Host | WSL with Python 3.13.5, Pillow 11.1, GCC 14.2, separately staged Clang 19 and Ninja 1.12.1 | Record and lock tested dependencies, including simulator and browser tooling. Separate host compiler upgrades from target changes. |

Keep credentials, private network keys, personal projects, device backups, raw logs, signing keys and generated installers out of public source. Publish redistributable dependencies or verified acquisition instructions. Record exactly which vendor components each configuration still needs, including packaging files.

## 2. Establish the comparison

- [x] Provide one documented clean-build command per configuration. Verify from two fresh checkout paths with empty build directories. Compare application, loader and package hashes separately. Explain any differing bytes before claiming reproducibility. *Done for WZ26 and the Wi-Fi package on Linux and WSL ([reference](experiments/reference.md), [cloud](experiments/cloud.md)). Windows firmware builds are pending open LLVM.*
- [x] Reproduce WZ26 and the recovered cloud build with their original tools first. Run the [existing regressions](../WANDERZIRKUS.md#verification), both session role orders and the cloud Wi-Fi tests. Verify the same firmware can provision two distinct units. *Done on the host. Provisioning two units was simulated. Panel pairing supplies credentials at runtime. Physical units are pending.*
- [x] Resolve the missing `frozen-base-11` reference and absent upstream binary comparison in the [host suite](../tests/run_tests.sh). Recover the exact reference or establish a reviewed public equivalent with documented coverage. Keep the public `drum-v1.0.1` comparison distinct. Report skipped checks explicitly and never silently relax loader, stack or update checks. *Partly: the [public equivalent](experiments/reference.md#separate-public-source-and-stack-comparison) matched all 50 non-BLE functions. The frozen-base-11 reference was not recovered and stays explicitly skipped. Classic task stacks need physical measurements.*
- [ ] Freeze synthetic fixtures for a busy eight-track set, song rejoin, preset browsing, missing assets, transfers during edits and two independent headphone streams. Use fixed seeds and event traces. Record baseline output before tuning. *Partly: the [eight-track paired baseline](experiments/pair.md) is captured.*

For every trial record the source revision, tool and dependency hashes, command, flags, test fixture, hardware or simulator, and raw result location. Change one variable at a time. Combine the winners only after independent comparisons and rerun the full suite.

## 3. Experiment register

Each row starts **planned**. Record one decision per row with a link to measurements, remaining risks and a fallback. Use **adopt**, **retain baseline** or **blocked** with the exact dependency and next test. A failed experiment is useful evidence.

| ID | Experiment | Comparison and decision |
| --- | --- | --- |
| C1 | [Open pi32v2 LLVM 23.1.6-2](https://github.com/jvitkauskas/pi32v2-llvm/releases/tag/pi32v2-23.1.6-2) | Build the same app with Clang and LLD alongside JieLi. Check calling conventions, inline assembly, interrupt entry, vendor bitcode, linker sections, RAM code and stack. Keep the known loader fixed. Test native Windows and Linux with the [open toolchain](https://github.com/jvitkauskas/pi32v2-isa/blob/main/docs/TOOLCHAIN.md). |
| C2 | SDK 1.2.14 | Review library and ABI changes. Rebuild with the reference compiler, then open LLVM. Compare link results, Wi-Fi and Bluetooth behaviour, OTA prerequisites and recovery. Keep the old pins available. |
| C3 | [Open assembler, disassembler and linker](https://github.com/jvitkauskas/pi32v2-isa) | Cross-check instruction decoding, relocations, interrupt routines and critical symbols against vendor output. Validate known-good and intentionally broken fixtures before using new tools for release checks. |
| C4 | Automated differential testing | Replay identical inputs on vendor and open builds. Compare sequencer events, project bytes, LCD images, PCM, decoded SBC and boot behaviour. Require exact deterministic state and explain any numeric audio tolerance before accepting it. |
| O1 | Selective link-time optimization | Vary LTO by module across Wi-Fi, radio, SBC and DSP. Keep DMA buffers reachable and retain the native core used by update-path comparisons. Compare with the cloud relink and check worst-case render time. |
| O2 | Profile-guided optimization | Probe target support for profile collection and consumption first. Train on real musical workloads and evaluate on different projects. If target instrumentation is unavailable, use host profiles to identify hot functions and confirm results on hardware. |
| O3 | Native DSP intrinsics | Compare portable fixed-point kernels with supported pi32v2 operations for mixing, filters and synthesis. Test saturation, accumulator range, rounding, extremes and cycles per block. Retain a portable reference. |
| R1 | [Independent Bluetooth and Wi-Fi stacks](https://github.com/charlesvestal/fm1-base) | Inventory which open Wi-Fi components the cloud port already uses. Compare the mixed implementation with independent Bluetooth Classic A2DP/SBC and Wi-Fi AP/station stacks. Check pairing, volume, bonds, reconnect, USB audio and two simultaneous local headsets across the pair. |
| R2 | Open radio scheduling | Compare bounded radio service, encoder batches and clock-first queues under scans, transfers and reconnects. Track queue age, late audio halves, packet stalls, audible loss and edit latency. Keep [audio recovery](WZ-AUDIO-RESEARCH.md) independent of session resets. |
| R3 | [Ableton Link](https://github.com/Ableton/link) | Prototype optional Time Sync with a compatible external peer over local Wi-Fi. Test tempo, phase, start/stop, peer loss, clock authority, memory and licensing. Keep shared projects and FM-Link ownership independent. |
| M1 | Packed RAM | Compare the current partitions with [fm1-base's packed layout](https://github.com/charlesvestal/fm1-base#what-each-costs). Check DMA address limits, interrupt and main stack high-water marks, RAM-resident code and simultaneous buffer use. Report reclaimed usable bytes after reserves. |
| M2 | Alternative flash layouts | Model a larger application partition and OTA staging against a fully occupied device. Map every overlap with presets, samples, projects, recovery, boot and settings. Use synthetic flash images first. Reject any layout with silent data loss or unsafe downgrade. |
| M3 | Wi-Fi OTA feasibility | Trace both phases of the USB loader handoff. Prototype signed-package verification and simulate interrupted transfers, writes, boot failure and rollback. Deliver a layout and recovery decision for the [Stage 1 OTA plan](WZ-STAGE-1.md#wi-fi-firmware-updates). Preserve USB rescue. |

## 4. Build and test automation

- [x] Benchmark clean, incremental and unchanged builds. Evaluate Ninja and dependency-aware caching. Invalidate generated tables, fonts, SDK configuration and linked outputs when their inputs change. Compare cached results with a clean build. *[Measured](experiments/incremental.md): keep clean release builds.*
- [x] Add GitHub Actions for Linux and supported Windows builds. Pin actions and tools. Run GCC and Clang host tests, AddressSanitizer and UndefinedBehaviorSanitizer, protocol fault injection and automated audio comparisons. Separate public jobs from restricted SDK inputs and signing. *Host, Windows and Wi-Fi candidate jobs pass ([run 47908190943](https://github.com/sporqist/fm1-wz/actions/runs/47908190943)). Windows firmware builds are pending open LLVM.*
- [x] Integrate [fm1-emu](https://joakimeriksson.github.io/fm1-emu/dev/) with Firmware Room. Boot actual packages, script panel interactions, capture LCD and audio, and check startup, updates to the screen and recovery navigation. Retain source-level paired simulations for packet loss and timing. *[Done](experiments/emulator.md) for both packages.*
- [x] Report flash, static RAM, buffer pool, stack headroom, DMA placement and largest symbol changes per build. Flag regressions against the same configuration. Keep firmware checksums, build provenance and signed release manifests verifiable outside CI. *[Signed reports](experiments/report.md) verify. Runtime stack headroom is unknown until measured on hardware.*
- [ ] Measure the [Stage 1 workload](WZ-STAGE-1.md#measurement-targets) with both physical FM-1s when available and authorized. Swap roles and headsets independently. Include no headset, one and two, walking, reconnects and heavy edits. Keep emulator timing separate from real audio deadlines and listener reports.

## 5. Vendor dependency reduction

**Objective.** Measure the binary-only JieLi code each edition links, then reduce it where that frees flash or RAM without risking audio or recovery. Flash comes first, because the Wi-Fi edition has 468 bytes of application room left. Compare **replace**, which swaps in open stacks, against **trim**, which keeps the vendor stack and lets link-time optimization drop what WZ never calls. Keep the vendor build and its checks working alongside every candidate. A radio change needs the physical pair before release. The [measurements](experiments/vendor-libs.md) are attributed by archive, member and calling WZ function.

| ID | Experiment | Comparison and decision |
| --- | --- | --- |
| V1 | [Inventory](experiments/vendor-libs.md#v1--inventory) | Vendor archives take 187,947 bytes of WZ26's image and 126,416 of the Wi-Fi edition's, plus 32,760 bytes of pool. **Adopt** the [attribution tool](../tools/wz_vendor_libs.py). Rerun it after every link change. |
| V2 | Replace `btctrler.a`, `btstack.a` and `wl_rf_common.a` with [fm1-base](https://github.com/charlesvestal/fm1-base)'s stack in the Wi-Fi edition | A host relink saved 76,888 bytes of flash and 43,280 of pool, and cost 1,640 bytes of static RAM. It passed the release image checks, gate 3 and the update-path comparison. **Retain baseline**, blocked on porting WZ's headphone queue, pairing pages and bonds to the open API. Next, run WZ's headphone simulations against the port, then test RF calibration, Wi-Fi coexistence, interrupt timing and both headset models on the pair. |
| V3 | Trim the vendor stack in place | **In progress.** See [vendor-trim.md](experiments/vendor-trim.md). Compare its saving on the same Wi-Fi build with V2. |
| V4 | Open P-192, SHA-256 and HMAC instead of `crypto_toolbox_Osize.a` | Saves 1,188 more bytes with V2 and removes the last vendor member. A host check matched 16 reference values. **Adopt with V2.** Alone it is **blocked**, because `btctrler.a` needs the archive for pairing. Next, check that a vendor-crypto unit and an open-crypto unit agree on guided pairing. |
| V5 | Drop `lib_ccm_aes.a` and `system.a`'s `circular_buf.c.o` from the Wi-Fi edition | Identical application bytes. **Adopt** after the open-LLVM branch merges, because both change the link list. Classic needs both for BLE encryption. |
| V6 | Drop `lib_sbc_eng.a` | Identical application bytes in both editions. This settles the archive's provenance question in section 1. **Adopt** with V5. |
| V7 | `wl_rf_common.a`, `system.a` `lbuf.c.o`, `cpu.a` `wlc.c.o` and `encryption.c.o` | About 18 KB together. Open equivalents in felucca-bsp calibrate at every start. **Retain baseline.** They leave with V2 and share its hardware tests. |
| V8 | Replace the Classic edition's stack | **Blocked.** WZ26 runs two BLE links at once for FM-Link and MIDI, and fm1-base's open BLE host supports one. Next, revisit when the open host supports a second link and a GATT client. |
| V9 | `libcompiler_rt.a`, 2,578 bytes of soft double arithmetic | Only vendor radio code uses `double`. LLVM's compiler-rt is the same code family and saves nothing. **Retain baseline.** It leaves with V2. V3 targets its callers. |
| V10 | Packaging files | `uboot.boot`, `cfg_tool.bin` and `eq_cfg_hw.bin` from SDK 1.2.1 stay in the installer. The boot ROM and the existing flash head expect them. **Retain baseline**, required while Stage 0 keeps the flash layout. |

## Handoff to Stage 1

Deliver a reproducible reference build, the recovered Wi-Fi candidate, a tested build matrix, an experiment report and a rollback procedure. Identify the chosen compiler, SDK, radio stack and memory layout with evidence for each. Document which components still require JieLi and why. Publish a separate OTA decision with the remaining constraints.

Keep an unverified alternative experimental. If hardware is unavailable, name the outstanding tests, retain the reference configuration and continue independent work. Qualify any change to the release toolchain on the physical pair before promoting it. Stage 0 does not change a player's flash layout, begin the Stage 2 redesign or authorize device installation.

# C4 · Packaged firmware comparison

**Keep the vendor compiler for releases.** The vendor build with the [audio arithmetic fixes](https://github.com/sporqist/fm1-wz/commit/5a1b529) reproduced the WZ26 observations exactly. Both [open compiler builds](llvm.md) failed the strict comparison. Each result repeated twice on the [pinned simulator](emulator.md) at a simulated 240 MHz. These are simulator and host results from 7 December 2026. No physical device or radio was used.

**Update, 8 December 2026.** Both causes found here are fixed in the firmware (the encoder drop in `ui_input` and the compiler-dependent LCD waits). The open build now makes the same frames and byte-identical audio as the vendor build in the emulator and is the release build, pending the hardware rounds: [llvm.md](llvm.md). The text below is the 7 December record.

## Measurements

| Observation | Vendor WZ26 and patched vendor | Open LLVM with SDK 1.2.13 | Open LLVM with SDK 1.2.14 |
| --- | ---: | ---: | ---: |
| Normal LCD checkpoints identical to WZ26 | 9/9 | 5/9 | 4/9 |
| Spaced encoder checkpoints identical | 4/4 | 4/4 | 4/4 |
| SAFE START image, silence and virtual USB identity | Exact | Exact | Exact |
| Normal first nonzero stereo frame | 97,683 | 97,427 | 97,427 |
| Edited pattern first nonzero stereo frame | 75,653 | 75,397 | 75,397 |
| Start, stop and save state reports in simulated ms | 1712, 2766, 3721 | 1712, 2756, 3717 | 1712, 2756, 3717 |
| Edited project bytes matching WZ26 | 3,840/3,840 | 3,840/3,840 | 3,840/3,840 |

The normal recording contains 280,147 stereo frames. Both open builds began 256 frames earlier in **both** audio fixtures (5.80 ms at the emulator's 44,118 Hz recording timebase). Aligning the first nonzero frame produced zero differences over the overlapping samples on either channel. This is diagnostic only. The script requires exact unaligned PCM and report timings. Simulated USB report times include polling and queue delays.

At the fast encoder setting both open builds still had a blank screen at the 128 ms splash checkpoint. The 1.2.13 build selected **Speaker** instead of **Recovery** and changed its value on confirmation. The 1.2.14 build landed on **Hardware Calibration** instead of **Bluetooth** and entered calibration. These actions occurred only in temporary emulator instances. Replaying the same 8 and 9 detents as individual pulses 120 ms apart reached the intended Recovery view and returned home in every build. Investigate input sampling and emulator quadrature timing before attributing dropped detents to hardware or accepting the compiler.

The [project replay](../../tools/wz_compare_project.py) programs track 1 at step 1 through track 8 at step 8 via the [editor protocol](../../web/EDITOR_PROTOCOL.md). It plays the sequence, stops it, saves to the simulator's empty slot A using the panel and reassembles 15 virtual USB reads. Every build produced the same three 17-byte state reports and the same CRC-checked FDRG record with all eight edits. Its SHA-256 was `6a26a368c350d6b52bbf7dd473fa95c51b9cbf3aa34ae25af8ddd8001043b266`. Transport reports and rendered PCM cover observable sequencing here. Direct per-voice interrupt event logs remain unmeasured.

For the separate host test, FFmpeg 9.0.2 decoded the reference and patched 44.1 kHz `mix.sbc` captures to identical 65,536-frame stereo S16LE streams (SHA-256 `070a59c189ca90b316358b0a4275c01ba42513bcfc4157b228d04937d7fe6e63`). These came from the native host harness. The emulator does not exercise A2DP. Target-compiled SBC, RF behavior, power recovery and actual acoustic timing still require separate validation.

## Reproduce

Use the [reference build](reference.md) and set `run` to its absolute output directory. Retain its toolchain and packaging environment variables. Prepare the [open compiler payloads](llvm.md), [emulator](emulator.md) and FFmpeg. For the patched vendor measurement, pin the same release date and work in an isolated clone.

```sh
export AC79_BT_SDK="$run/sdk" FELUCCA_BLE=1
patched=$(mktemp -d "$PWD/build/wz-compare-vendor-XXXXXXXX")
git clone --shared --no-checkout . "$patched/src"
git -C "$patched/src" -c core.autocrlf=false checkout --detach 5a1b529d76157c11969c05901b60d0583a6dd2e3
dated=$(PYTHONPATH=tools python3 -c 'import wz_reference as r; print(r.HEADPHONE_BUILD)')
(cd "$patched/src" && python3 tools/build.py && python3 -c "$dated")
base="$run/one/build/headphone-session-wz26"
fix="$patched/src/build/headphone-session-wz26"
python3 tests/wz_compare_test.py
python3 tools/wz_compare.py \
  --package "$base/Wanderzirkus-FM1-WZ26.fwsc" --loader "$run/one/build/loader/ota.bin" \
  --candidate patched "$fix/felucca.bin" \
  --candidate llvm build/wz-llvm/probe-linux-x64/payload.bin \
  --candidate llvm14 build/wz-llvm/sdk14-linux-x64/payload.bin \
  --host-sbc "$base/mix.sbc" "$fix/mix.sbc"
```

Use the actual paths printed by the LLVM probes. The patched payload SHA-256 was `418a0f5c805f980ab2b803c88bc8c8ab0d96d63f0a9ad92dbe9847d9189ebc7d`. Candidate packages are ephemeral emulator fixtures. No release guard changes or installation step are involved. The tool prints the output directory containing `comparison.json`, screenshots, audio, synthetic project records and traces. Expect exit 1 for the matrix above due to the open builds. Omit the two open candidates for the vendor regression check. The optional host comparison requires two matching captures.

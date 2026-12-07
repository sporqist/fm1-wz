# Stereo master protection

**Classic preserves the WZ26 mix.** It already links both channels through a peak limiter and then a soft clipper. **Peak Guard** adds a temporary ceiling during fast attacks. It reuses the same gain division and applies one gain to both channels, without lookahead, added delay or a second release envelope.

The detector still follows the louder channel. Guard raises only the working denominator to at least `9 × ceil(peak / 16)`. With the existing 18,000 threshold and signed four-bit input shift this bounds either channel to 32,000 immediately before the soft clipper. A single byte written by `master_guard_set()` selects the mode. The next sample uses it and the detector keeps its history. Digital Only, USB level and output alignment are unchanged.

## What the meters mean

- `master_meter_take()` is a foreground read and reset with a brief interrupt guard. Discard the initial reading on entry to the mixer. The UI owns peak decay and clip hold.
- `l` and `r` hold absolute Q15 sample peaks after the master soft clipper, before separate monitor scaling. With USB fixed, this represents the full-level USB master even with the monitor turned down.
- `reduction` is peak linear gain loss in Q15. Zero means unity. A reading of 16,384 means half gain. The meter can show gain reduction on an entirely clean master.
- `clip` bits 0 and 1 identify left and right reaching the flat end of the soft-clip table. Its last two values are 31,570 and 31,588. Only an input magnitude of 65,536 or above reaches the latter. This detects hard saturation, independent of track distortion, limiter activity and headphone volume.
- Existing `trk[k].peak` still measures post-insert, post-level, pre-pan magnitude. Above 32,767 is a hot track in the wider mix bus. It need not clip the master. The master reader leaves those eight counters alone.

## Software results

Measured on an isolated `64ad191` tree with only the DSP change. The new test used the real mixer, including a loud eight-track kit with distortion at 80. Both modes peaked at 23,198 on each channel, with gain loss 29,788/32,768 and no master saturation. The median of five alternating four-second host CPU runs was 98.81 ns/frame Classic and 99.98 ns/frame Guard. The existing heavy benchmark measured 97.08 ns/frame before and 98.32 after in Classic, ten runs per version in alternating groups. These host timings include normal machine variation. They cannot establish FM-1 interrupt headroom.

An opposite-polarity stereo impulse at ±1,000,000 reached the flat 31,588 ceiling on both channels with Classic. Guard held the peak to 24,615. Across 150,000 seeded stereo pairs covering all three EQ settings Guard stayed within the bound. A 300,000 impulse over a quiet pilot returned to unity in 14,134 frames in each mode. Detector state agreed sample for sample and the pilot differed only on the attack sample. Listening for pumping and measuring physical output timing remain hardware checks.

The existing performance suite generated identical 41,979,392-byte Classic PCM streams before and after, SHA-256 `dcb1dfc3696cde4559dc02d186d4a4872ed8a474886fe27423d5f654ec62d902`. The [paired dual-SBC simulation](pair.md) retained its baseline JSON digest. A supplementary UBSan run passed the direct master vectors, then stopped in the existing resonator at `reson.c:342` on a left shift of a negative sample. The integrated build replaces the signed shift with bounded multiplication. Both full kit renders then passed GCC UndefinedBehaviorSanitizer.

| Standalone target | Original image | With DSP | Static RAM change |
| --- | ---: | ---: | ---: |
| Bluetooth | 577,148 B | 577,356 B | +16 B |
| Wi-Fi | 532,604 B | 532,700 B | +16 B |

Both PI32V2 builds passed the RAM, boot, loader and update-reference checks. These deltas exclude UI and settings integration. Neither image was flashed.

## Repeat

Use the existing Linux generation dependencies. Repeat the performance commands in the unmodified tree for direct comparison. The final two builds need the pinned toolchain and SDKs.

```sh
set -e
python3 tools/build.py --gen-only
cc -O2 -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src tests/wz_master_test.c -lm -o build/master-test
build/master-test
cc -O2 -Wno-int-to-pointer-cast -DFELUCCA_HEADPHONE_AUDIO=1 -Ibuild/gen -Ifirmware/src tests/wz_perf_test.c -lm -o build/perf
build/perf pcm | sha256sum
build/perf measure
python3 tests/wz_pair.py --json build/meter-pair.json
sha256sum build/meter-pair.json
FELUCCA_BLE=1 python3 tools/build_headphone.py --standalone --package
FELUCCA_BLE=1 python3 tools/build_headphone.py --standalone --wifi --package
```

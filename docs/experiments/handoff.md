# Engineering handoff · 7 December 2026

## Reproducible inputs

Use the [reference procedure](reference.md) to reproduce the frozen WZ26 image and the [cloud import](cloud.md) to reproduce WZ26-WIFI. Use the [candidate recipe](report.md) on a clean commit to test Stage 1. A checkout of current main built with the Classic switches contains later changes. For an exact WZ26 rollback use `14d2468` and verify its installer against the reference hash.

| Choice for qualification | Reason |
| --- | --- |
| Open pi32v2 LLVM 23.1.6-2 for the application; JieLi pi32v2 Linux toolchain 20260730.1 for the pinned update loader and the fallback build | From 8 December the [open toolchain](llvm.md) is the release build, pending the hardware rounds, and the JieLi build is the fallback (`make firmware-vendor wifi-vendor`). The ROM checks pass and [package replay](comparison.md) no longer shows timing or encoder differences after two firmware fixes. |
| AC79 radio 1.2.13, separate pinned packaging inputs, existing Classic stack and Google SBC | [1.2.14](sdk14.md) left only 40 bytes on the baseline Classic build. The [radio alternatives](radio.md) require interoperability testing. The chip startup, radio libraries, packaging and reference loader still depend on vendor inputs. |
| Direct WPA2 for sessions and local Classic headphones | [Measured join improvements](bulk.md) and [headphone diagnostics](headphone-queues.md) justify pair testing. RF coexistence remains open. BLE stays available separately. |
| Clean rebuilds for candidate packages | [Incremental builds](incremental.md) help iteration. Keep [compiler experiments](optimization.md) and relinking opt-in until validated at audio deadlines. |
| Existing flash partitions, stopped writes and USB updater | [Memory ownership](layout.md), [interruption testing](stopped-recovery.md) and the [OTA decision](ota.md) support retaining the current recovery path. |

## Integration checkpoint 275df13

Two empty Linux build directories produced identical applications and installers from [275df13](https://github.com/sporqist/fm1-wz/commit/275df13). Each report independently matched the known loader, pinned SDK export, compiler, clean Git revision and package bytes. These local reports were unsigned. Use the revision and digest to identify this checkpoint because later test builds may have the same panel label.

| Output | Bytes | SHA-256 |
| --- | ---: | --- |
| Application | 575,380 | `cf4883efefc5bb98f6a4cd50fb1a5bc93b6a09769f972253b771e123a7c3f563` |
| USB loader | 6,493 | `cc98eed224299fa42ca22a546073e0f8b98d8362e26b5f325a9aaeab287bdf5d` |
| Installer | 609,649 | `1778c10a940b5df5dc63a0b0ae541af8352f49417f1b48e614afad4fe172e582` |

The linker leaves 6,184 application bytes, 132 RAM-code bytes, 2,840 static bytes and 4,032 pool bytes after reserves. The Classic DMA placement margin is 11 bytes. Runtime stack margins remain unknown. The recovery stage lacks 4,758 bytes even before adding a signature verifier to the proposed Wi-Fi path.

The muted Firmware Room pad script reached 6,729 ms of guest time with 121 nonuniform LCD samples and a stereo peak of 0.18494. The frozen WZ26 control reached 6,712 ms with 117 samples and the same peak. This verifies package startup and non-silent PCM in the emulator. It cannot measure physical frame rate, headset audibility or inter-device timing.

## Physical qualification still required

1. Obtain consent before flashing. Identify each unit, capture unsaved work and verify separate backups. Record original roles, route preferences and installed package identity. Keep the original installer and [USB recovery](../RECOVERY.md) available offline.
2. Install matching verified bytes only after authorization. Confirm normal boot, update mode, saved sample and project hashes, route and partner identity. Do not enable a speaker for a listening test without agreeing on that route.
3. Follow the [measurement matrix](../WZ-STAGE-1.md#measurement-targets). Record control latency, display cadence, stack and DMA timing separately from listening. Swap devices and headsets independently. Include cold joins, interrupted bulk transfers, edits at bar boundaries, stopped saves, both named headset models and a 30-minute walking and editing test.
4. Keep the [known gaps](state.md) visible. Preserve user work and return to the verified USB fallback if any release gate fails. Keep identifiers, raw logs, local recordings and device dumps out of Git.

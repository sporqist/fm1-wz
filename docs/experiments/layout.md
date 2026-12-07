# M1–M3 · Memory and recovery

**Decision on 7 December 2026.** Keep the WZ26 memory map, data formats and USB recovery. A full second image cannot fit in internal flash. The signed streaming experiment below is a host model. No wireless writer or new bootloader has been installed.

Run from the repository root with Python 3 and OpenSSL 3. Pass the map from a [reference build](reference.md) to include the RAM measurements.

```sh
python3 tools/wz_layout.py --map build/headphone-session-wz26/fit.map
python3 tests/wz_update_model.py -v
```

## M1 · Packed RAM

The [vendor linker layout](../../firmware/app_ble.ld) places RAM code and variation banks below a reserved 8 KiB debug gap. Static data ends before the [Classic controller DMA pools](../../tools/build_headphone.py). The pool ends before the guarded stacks. WZ26 leaves 132 bytes in RAM code and adjacent BSS, 980 static bytes after the build reserve, and 196 pool bytes after its reserve. The controller uses 32,756 bytes of its 32,767-byte addressing allowance.

Pooling these margins could at best make 1,308 bytes fungible. It creates no new memory. Reclaiming the debug gap would raise this theoretical bound to 9,500 bytes before realignment and DMA constraints. Retain the gap and stack guards until a separate linker experiment proves the debug, interrupt, radio calibration and Wi-Fi DMA requirements on the combined build. No stack high-water measurements are implied by this calculation.

## M2 · Flash boundary tests

The [package format](../../tools/fm1pkg_make.py) allocates 581,564 application bytes. The [loader](../../firmware/loader/ldr_core.c) updates 143 sectors of 4,096 bytes from 0x4000 up to 0x93000. Even treating every byte above that as disposable would leave 446,464 bytes, 135,100 short of a second application slot. Those bytes include the user's music and device state.

| Proposed exclusive end | Result with occupied WZ26 storage |
| --- | --- |
| 0x93000 | Existing loader and decryption boundary. Retain. |
| 0x97000 | Enters 16 KiB outside the current write window. No assumption that it is free. |
| 0xCE000 | Also overwrites project and recovery sectors, one radio record, two complete sample slots, variations and 24 KiB of the third sample. Reject. |
| 0xE0000 | Also consumes the rest of sample 3, lock banks and user presets. Reject. |

The model protects [settings and musical records](../../firmware/src/storage.c), [radio state](../../firmware/src/bt_set.c), [sample boundaries](../../firmware/src/eng_sample.c), the loader staging area and factory calibration. Check these boundaries again after importing Wi-Fi. The 20 KiB [loader staging range](../../firmware/hal/fm1_flash.h) has an existing purpose.

## M3 · Signed sector experiment

The current [USB updater](../../firmware/src/ota.c) stages a loader, then the loader requests the image over USB. A Wi-Fi session in the main application will disappear at that handoff. The existing loader cannot fetch an update over Wi-Fi.

The synthetic test signs a 4,596-byte model, sequence, bounds and digest table with a disposable Ed25519 key using [OpenSSL](https://docs.openssl.org/3.0/man1/openssl-pkeyutl/). It tests strict sequence advancement following the [SUIT information model](https://www.rfc-editor.org/rfc/rfc9124.html#section-3.2). It checks each incoming sector before erase and reads it back. On a simulated restart the model recomputes outstanding sectors from flash. It tests interruption after erase, halfway through programming, after programming and after verification at each of 143 positions. It rejects stale, incomplete, misdirected or altered data and accepts duplicate completed sectors without rewriting them.

The model assumes a protected verifier, retained signed table, trusted sequence state and an external source that can retransmit. A failed first boot needs an external copy of the known-good application. A separately signed recovery fixture demonstrates that distinction. The test uses synthetic memory and simulated reset points. It cannot prove real power-loss behaviour or an on-device root of trust.

**Next decision.** Measure whether a trusted, independently bootable recovery path can verify and resume with the actual radio code, without moving calibration, weakening USB recovery or erasing a project. Until that is proven, keep Wi-Fi writes disabled. A staging-only transfer followed by mandatory USB flashing would not meet the [Stage 1 goal](../WZ-STAGE-1.md#wi-fi-firmware-updates).

# V1–V10 · Vendor dependency reduction

**8 December 2026.** Measured on the host. Nothing was flashed, packaged for release or heard. The Wi-Fi edition has 468 bytes of application flash left with the vendor libraries. Relinked on fm1-base's independent Bluetooth stack, it leaves 78,544 bytes and links no binary-only vendor code. The relink passed the release image checks, the Bluetooth boot gate, the update-path comparison and the upstream host suites. Radio behaviour, coexistence and headset interoperability are untested. **Retain the vendor stack for the release.** Port the Wi-Fi edition's headphone path to the open stack as a separate candidate and qualify it on the pair.

## Reproduce

Use the [reference setup](reference.md) and a `WZ_DEPS` directory as in the [Wi-Fi recipe](report.md). These commands run on Linux or WSL with the JieLi `20260730.1` compiler. They only write under `build/`.

```sh
make firmware-vendor && make wifi-vendor
# Bytes per archive, archive member and WZ object, and what pulls each archive in
python3 tools/wz_vendor_libs.py build/headphone-session-wz26 --json build/vendor-libs/wz26.json
python3 tools/wz_vendor_libs.py build/headphone-session-wz1.0-rc1 --json build/vendor-libs/wz1.0-rc1.json
# Byte-identical omission trials on the Wi-Fi link (existing)
python3 tools/wz_wifi_relink.py
# Pinned fm1-base and felucca-bsp, their Bluetooth and Wi-Fi suites, then the open relink
python3 tools/wz_radio.py --fetch --only suites
python3 tools/wz_vendor_replace.py
python3 tools/wz_vendor_replace.py --open-crypto
CC=gcc python3 tests/wz_open_crypto.py
```

The SDK archives are LLVM bitcode, so the linker merges them into one LTO object and its map cannot size them. The [attribution tool](../../tools/wz_vendor_libs.py) turns every included member back into IR with the vendor clang. It assigns each sized ELF symbol to the input that defined it and every native input section to its file. Bytes in the LTO object without a sized symbol stay **unattributed**. Static functions defined by both WZ and the SDK under one name are **ambiguous**. Each table sums exactly to the image, `.data + .bss` and `.pool`. Inlining moves code into its caller, so an archive's figure covers the symbols it kept after LTO.

## V1 · Inventory

Both editions were built from `2aa2996` in a clean clone with the vendor toolchain. Flash is the loaded `.text`, `.ram_text` and `.data`. Static RAM is `.data + .bss`, the quantity the BLE RAM gate checks against 94,160 bytes.

| Archive (members linked) | Classic WZ26 flash / static / pool | Wi-Fi WZ1.0-RC1 flash / static / pool |
| --- | ---: | ---: |
| `btctrler.a`, controller, LMP, baseband, BLE link layer (89) | 87,430 / 2,937 / 4,196 | 57,550 / 2,682 / 4,196 |
| Classic ACL DMA pools reserved for `btctrler.a` in the linker script | 0 / 0 / 28,564 | 0 / 0 / 28,564 |
| `btstack.a`, L2CAP, SDP, AVDTP, AVRCP, A2DP source; GATT and SM in Classic (52) | 72,379 / 5,176 / 0 | 41,588 / 4,200 / 0 |
| `wl_rf_common.a`, RF and PHY start-up and calibration (13) | 16,091 / 201 / 0 | 16,083 / 201 / 0 |
| `crypto_toolbox_Osize.a`, micro-ecc P-192, SHA-256, HMAC, AES-CMAC, bigint (8) | 6,505 / 0 / 0 | 6,703 / 0 / 0 |
| `libcompiler_rt.a`, soft double arithmetic (7, native) | 2,578 / 0 / 0 | 2,578 / 0 / 0 |
| `system.a` members `lbuf.c.o`, `circular_buf.c.o` | 1,618 / 0 / 0 | 1,264 / 0 / 0 |
| `lib_ccm_aes.a`, AES-128 and CCM for BLE encryption (2) | 696 / 0 / 0 | 0 / 0 / 0 |
| `cpu.a` members `wlc.c.o`, `encryption.c.o` | 650 / 0 / 0 | 650 / 0 / 0 |
| `lib_sbc_eng.a`, `sbc_cal_energy` (1 member pulled, nothing kept) | 0 / 0 / 0 | 0 / 0 / 0 |
| **Vendor archives** | **187,947 / 8,314 / 32,760** | **126,416 / 7,083 / 32,760** |
| WZ radio module: `ble.o` (OS port, heap, tasks), `headphone_radio.o`, SDK config objects | 13,874 / 1,472 / 28,760 | 10,838 / 1,008 / 26,908 |
| WZ headphone encoder: `headphone_audio.o`, Google SBC `sbc.o` and `bits.o` | 7,058 / 68 / 10,920 | 7,908 / 520 / 10,920 |
| Ambiguous and unattributed LTO bytes | 2,592 / 1,372 / 0 | 1,902 / 1,400 / 0 |
| Image total | 579,228 / 93,212 / 335,676 | 581,096 / 91,392 / 332,488 |

The list in the build scripts is complete. No other archive and no other `system.a` or `cpu.a` member enters either link. The WZ startup, vectors and update loader are already WZ's own. The SDK's OS and C library stay out. The WZ radio module's pool is the vendor heap of 19,456 bytes and 7,440 bytes of vendor task stacks. Its flash includes the SDK's 2,048-byte RF look-up table in `ble_rf_tables.c`.

**What pulls each archive in.** WZ calls 23 `btstack.a` symbols from `headphone_radio.c`, `headphone_audio.c` and the SDP records in `bt_profile_config.c`. Classic adds 23 more from the BLE central, GATT server and FM-Link in `ble.c`. It calls only three `btctrler.a` functions: `bredr_get_rssi_for_address`, `bredr_bulk_change` and `le_controller_set_mac`. Everything else is pulled by the vendor libraries themselves.

- `wl_rf_common.a` enters through `btctrler.a`'s low-power code and its RF start-up. WZ never calls it. The open Wi-Fi in the Wi-Fi edition relies on that start-up.
- `crypto_toolbox_Osize.a` serves Secure Simple Pairing and BLE in `btctrler.a`. In the Wi-Fi edition, guided pairing in `wz_sas.c` also calls its P-192 ECDH, SHA-256 and HMAC.
- `libcompiler_rt.a` is pulled only by double-precision code in the vendor radio: `wf_rf_init` and the AFH channel classification in `btctrler.a`. No WZ function uses `double`.
- `lib_sbc_eng.a` is pulled by `a2dp_media_codec.c.o` in `btstack.a`. Its only member contributes nothing after LTO, because WZ encodes with Google libsbc.
- `lib_ccm_aes.a` and `system.a`'s `circular_buf.c.o` are pulled by `btctrler.a` and keep bytes only in Classic, where BLE needs them.

### Byte-identical omissions

`tools/wz_wifi_relink.py` relinks the Wi-Fi build's own inputs. Omitting `lib_sbc_eng.a`, `lib_ccm_aes.a` or `circular_buf.c.o`, singly or together, gave the same application bytes. `crypto_toolbox_Osize.a`, `wl_rf_common.a`, `lbuf.c.o`, `wlc.c.o` and `encryption.c.o` are required. The [O1 trial](optimization.md#o1--selective-link-time-optimization) already showed that Classic links identically without `lib_sbc_eng.a` but needs `lib_ccm_aes.a` and `circular_buf.c.o`. The same run also measured 2,348 bytes saved by LTO on `wz_wifi.c`. It could not complete the `-Os` SBC trial because the image no longer fit.

**Applied (8 December 2026).** The Wi-Fi link list no longer carries `lib_sbc_eng.a`, `lib_ccm_aes.a` and `circular_buf.c.o` (`tools/build_headphone.py`). The application and the installer are byte-identical before and after with both compilers: JieLi 570,992 bytes (sha256 `7eaaa96a…`) and the open LLVM 563,596 bytes (sha256 `fd98746d…`). Classic keeps all three. Host-verified; nothing flashed.

## Open candidates

| Vendor part | Open replacement and source | Licence |
| --- | --- | --- |
| `btctrler.a`, `btstack.a` | [fm1-base `bt/br`](https://github.com/charlesvestal/fm1-base/tree/94bfb85395073f8816bba439e72fd1acc48c9f52/bt/br): inquiry, page, SSP, L2CAP, SDP, AVDTP, AVRCP volume, A2DP source and AFH, with the [BR/EDR driver](https://github.com/hugelton/felucca-bsp/blob/7a9d4da25e966b7635b6282f6da87025a4568e7e/chip/fm1_bredr.h). [`bt/ble`](https://github.com/charlesvestal/fm1-base/tree/94bfb85395073f8816bba439e72fd1acc48c9f52/bt/ble) provides the BLE link layer and host. Both come from [Optimist](https://github.com/w0ts/optimist/tree/517d1de2136f2b426257b8154dc39b7dd425068c). See [BT-CLASSIC.md](https://github.com/charlesvestal/fm1-base/blob/94bfb85395073f8816bba439e72fd1acc48c9f52/docs/bt/BT-CLASSIC.md). | `GPL-3.0-only OR MPL-2.0`. The fm1-base glue is MPL-2.0 without the incompatibility notice. |
| `wl_rf_common.a`, `cpu.a` `wlc.c.o` | felucca-bsp [`fm1_ble_rf.h`](https://github.com/hugelton/felucca-bsp/blob/7a9d4da25e966b7635b6282f6da87025a4568e7e/chip/fm1_ble_rf.h) and [`fm1_rf_cal.h`](https://github.com/hugelton/felucca-bsp/blob/7a9d4da25e966b7635b6282f6da87025a4568e7e/chip/fm1_rf_cal.h). These calibrate on every start, as described in [RF-CALIBRATION.md](https://github.com/charlesvestal/fm1-base/blob/94bfb85395073f8816bba439e72fd1acc48c9f52/docs/bt/RF-CALIBRATION.md). WZ already carries the open coexistence table in `fm1_wifi_wlc.h`. | MPL-2.0. The start-up tables are JieLi's Apache-2.0 data in source form. |
| `system.a` `lbuf`, `circular_buf`; `cpu.a` `encryption.c.o` | Not needed by the open stack. felucca-bsp already supplies [startup and vectors](https://github.com/hugelton/felucca-bsp/tree/7a9d4da25e966b7635b6282f6da87025a4568e7e/chip) for fm1-base. WZ links none of the vendor OS or startup. | MPL-2.0 |
| `crypto_toolbox_Osize.a` | [micro-ecc](https://github.com/kmackay/micro-ecc) is already in fm1-base as `bt/br/uECC.c`. SHA-256 and HMAC come from fm1-base `bt_sha256.c`. [TinyCrypt](https://github.com/intel/tinycrypt) offers SHA-256, HMAC and P-256 but no P-192. [Monocypher](https://monocypher.org/) offers X25519 and no NIST curves, so it would change the guided-pairing protocol. | BSD-2-Clause, `GPL-3.0-only OR MPL-2.0`, BSD-3-Clause, CC0-1.0 or BSD-2-Clause |
| `libcompiler_rt.a` | [LLVM compiler-rt builtins](https://github.com/llvm/llvm-project/tree/main/compiler-rt/lib/builtins), built by the [open pi32v2 LLVM](https://github.com/jvitkauskas/pi32v2-llvm). This is the same code family, so the swap saves nothing. Removing the vendor double users removes the archive. | Apache-2.0 WITH LLVM-exception |
| `lib_sbc_eng.a` | None needed. WZ already encodes with [Google libsbc](https://github.com/google/libsbc/commit/6e505650145c9973d08a0bdd5e5f5e1914305e40). The open Bluetooth stack instead carries AOSP's encoder (`bt/br/sbc`). | Apache-2.0 |
| `lib_ccm_aes.a` | Only Classic's BLE needs it. The own BLE stack's `ble_aes.c` covers LE encryption. | `GPL-3.0-only OR MPL-2.0` |

**Licence note.** This is not legal advice. Every open candidate above is GPL-3.0 compatible. The vendor archives are Apache-2.0 but are distributed only as bitcode, without source. [fm1-base's licensing](https://github.com/charlesvestal/fm1-base/blob/94bfb85395073f8816bba439e72fd1acc48c9f52/LICENSING.md) states that a GPL firmware linking JieLi's binary libraries needs an additional GPL-3.0 section 7 permission from every copyright holder of its GPL code. This repository's [section 7 permission](../../LICENSING.md#additional-permission-gpl-30-section-7) covers only the Felucca Assets. Review this before the next binary release. The V2 relink with V4 links no binary-only library into the Wi-Fi application.

## V2 · Replace the Bluetooth stack in the Wi-Fi edition

This is the **replace** approach. The [trim experiment, V3](vendor-trim.md), instead keeps the vendor stack and lets LTO drop its unused profiles. Compare the two on the same Wi-Fi build.

The [relink](../../tools/wz_vendor_replace.py) reuses every input of `make wifi-vendor`. `felucca.o`, `wz_wifi.o` and the startup objects are the release objects, unchanged. It removes `ble.o`, `headphone_radio.o`, `headphone_audio.o`, Google SBC, the SDK configuration objects, the extracted `system.a` and `cpu.a` members, and `btctrler.a`, `btstack.a`, `wl_rf_common.a`, `lib_ccm_aes.a` and `lib_sbc_eng.a`. In their place it adds one unit, [`wz_own_radio.c`](../../experiments/own-radio/wz_own_radio.c). That unit compiles fm1-base's `device/radio.c` with `FM1B_BLE_OWN` and `FM1B_BT_AUDIO`, and implements WZ's existing `ble_core.h`, `headphone_radio.h` and `headphone_audio.h` on `bt_audio.c`. The Classic ACL pool reservation leaves the linker script. A control relink reproduces the `make wifi-vendor` image first.

| Wi-Fi WZ1.0-RC1 | Flash | Static RAM | Pool | RAM code |
| --- | ---: | ---: | ---: | ---: |
| Vendor Bluetooth, `make wifi-vendor` | 581,096 | 91,392 | 332,488 | 6,816 |
| fm1-base Bluetooth, vendor crypto for guided pairing | 504,208 | 93,032 | 289,208 | 6,588 |
| Net | **−76,888** | +1,640 | −43,280 | −228 |
| Also V4, open SHA-256 and HMAC | 503,020 | 93,036 | 289,208 | 6,588 |
| Net | **−78,076** | +1,644 | −43,280 | −228 |

Application room rises from 468 to 78,544 bytes. Static RAM still passes the gate with 1,124 bytes left, against 2,760 bytes before. The pool keeps 54,856 bytes free. With V4, the map shows no vendor archive member at all. `libcompiler_rt.a` stays on the command line, but nothing is pulled from it. The release image checks from `build_headphone.py` passed: entry stub, ROM references, all 2,059 RAM-code instructions inside `.ram_text`, Wi-Fi DMA buffers below `0x01C20000` and the RAM gate. Gate 3 found no Bluetooth start reachable at boot. The 65 update-path functions match the release's core-only reference. The first relink failed that comparison because felucca-bsp's flash-UID RAM routine entered the update path, so the adapter takes WZ's address source instead.

The new unit uses 69,633 bytes of flash, 11,595 bytes of static RAM and 27,308 bytes of pool. About 12 KB of that is fm1-base's BLE link layer and host. That code is needed because the radio's start-up and calibration live on the BLE side (`rf_share.h`), even though WZ never advertises. AOSP's SBC encoder accounts for about 3.8 KB and micro-ecc for about 3.4 KB. The adapter itself is 1.4 KB. Like WZ's own radio module, it starts the radio only from BLUETOOTH ON.

Three choices make it fit. These are measured layout decisions, not qualified ones.

- Following fm1-base's own default, the BR/EDR link state, audio queue and receive ring use the pool, along with the SBC encoder state.
- `BLE_DIAG` is off.
- radio.c's 1,280-byte reset-surviving log moves to the pool because `NOINIT` has no room.

### V4 · Open crypto and functional checks

- **fm1-base suites.** At the pinned revisions, `wz_radio.py --only suites` passed all 37 Bluetooth and 20 Wi-Fi cases. The simulated A2DP source application passed 27 assertions. These test the upstream stack on GCC, not this adapter.
- **V4 crypto.** `tests/wz_open_crypto.py` compiled the open P-192, SHA-256 and HMAC exactly as linked. It matched 16 reference values from Python's `hashlib`, `hmac` and an independent P-192 implementation, including keys over 64 bytes and a rejected off-curve point. Whether a vendor-crypto unit and an open-crypto unit derive the same pairing key is untested. Both use the micro-ecc API with big-endian keys.
- **WZ host checks.** `CC=gcc sh tools/wz_host_checks.sh`, `sh tools/wz_candidate_checks.sh` and `make wifi-test` passed. The release sources are unchanged, so these checks show that nothing regressed. They do not exercise the adapter. The repository's headphone simulations model the vendor SDK API, which the adapter no longer uses.

### Gaps before this could be a candidate

The adapter is a size prototype, not a port.

- It feeds the master tap straight into fm1-base's encoder from the render. WZ moved SBC encoding out of the audio interrupt, behind a [bounded queue](headphone-queues.md).
- It drops WZ's queue statistics, RSSI and AVRCP volume read-back. It uses one remembered-device list instead of WZ's settings record, so existing bonds would need migration.
- Pairing prompts, Digital Only and the watchdog task marks need reconnecting.
- The open stack runs in the radio's interrupts at priority 2. It recalibrates at every start instead of using the stored trim from `core_rf_keep`.
- fm1-base [sets AVRCP volume to 90/127](https://github.com/charlesvestal/fm1-base/blob/94bfb85395073f8816bba439e72fd1acc48c9f52/bt/br/bt_acl.c) when the control channel opens. The adapter then sends WZ's user steps.

**Effort.** Allow about two to four weeks to port the headphone path with WZ's queue, UX, storage migration and simulations against the open API. Then qualify on the physical pair. Simultaneous Wi-Fi FM-Link and A2DP coexistence, calibration across units, interrupt timing against the audio deadline, both named headset models, reconnects and bonds all need hardware. fm1-base has run the stacks on FM-1s, but not with WZ's workload.

## V8 · Classic edition

**Blocked.** WZ26 Classic runs FM-Link and MIDI over BLE as central and device, with two BLE links at once. fm1-base's own BLE stack handles [one link at a time](https://github.com/charlesvestal/fm1-base/blob/94bfb85395073f8816bba439e72fd1acc48c9f52/device/bt_own.c). Replacing Classic's vendor stack therefore needs a second simultaneous LE link and FM-Link's GATT client and server on the open host before any size comparison is meaningful. The Wi-Fi edition is the better target. It needs no BLE beyond the radio start-up.

## V10 · Packaging that stays vendor

The installer format still embeds three SDK 1.2.1 files read at build time: the first-stage loader `uboot.boot`, `cfg_tool.bin` and `eq_cfg_hw.bin`. The chip's boot ROM and the existing flash head expect this second-stage loader and these area entries. Replacing them would change the boot chain of instruments in use, which Stage 0 rules out. Each package also uses the chip key's SFC encryption, implemented openly in `fm1pkg_make.py`. The USB update loader is WZ's own source. fm1-base uses the same three files. Removing the radio libraries therefore leaves only packaging inputs from JieLi.

## Recommended order

1. **V6 and V5.** Drop `lib_sbc_eng.a` from both editions. Drop `lib_ccm_aes.a` and `circular_buf.c.o` from the Wi-Fi edition. Application bytes are identical, so no qualification is needed. Make the change after the open-LLVM branch merges, because it touches the link list.
2. **V2 with V4 for the Wi-Fi edition.** Port the headphone path to the open stack on a branch and keep the vendor build alongside. This is the only change that frees meaningful flash: 78,076 bytes against 468 left. It also removes every binary-only library from the application. Gate it on the hardware matrix above.
3. **V7 and V9.** `wl_rf_common.a`, the `system.a` and `cpu.a` members and `libcompiler_rt.a` disappear with V2. If the vendor stack stays, the [trim experiment](vendor-trim.md) targets the double users.
4. **Classic.** Revisit after the open BLE host supports two links. Until then retain the vendor stack, or apply the trim results.

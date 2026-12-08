# Vendor radio stack trim

**Keep the trim. It is small and changes no reachable radio behaviour.** Link-time stubs and one profile flag remove 1,112 bytes of flash and 192 bytes of static RAM from the Wi-Fi edition, and 1,116 and 176 bytes from WZ26. The pool does not change. The Classic controller, RF calibration, A2DP source and AVRCP paths are untouched, and no vendor binary was patched. All figures are host-measured link results or simulator runs from 8 December 2026. No device or radio was used.

## Result

| Build | Flash | `.data`+`.bss` (BLE RAM gate) | Gate headroom | Pool |
| --- | ---: | ---: | ---: | ---: |
| Wi-Fi edition before | 581,096 | 91,400 | 2,760 | 332,488 |
| Wi-Fi edition after | 579,984 | 91,208 | 2,952 | 332,488 |
| WZ26 before | 579,228 | 93,212 | 948 | 335,676 |
| WZ26 after | 578,112 | 93,036 | 1,124 | 335,676 |

Both builds keep their boot, loader, update-reference (65 functions), BLE RAM gate and DMA checks. The WZ26 pool still has 196 bytes before its 8 KiB reserve (2 KiB since 2026-12-08, [FIT.md](../ble/FIT.md)).

## Knockouts

Each knockout was linked alone and then combined. RAM here is the raw `.data`+`.bss` section total. The gate figures above include alignment.

| Knockout | Method | Wi-Fi flash | Wi-Fi RAM | WZ26 flash | WZ26 RAM | Pool |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Make the radio configuration variables `const` | (a) | 0 | 0 | 0 | 0 | 0 |
| `--gc-sections`, `-ffunction-sections` and LTO | (d) | Already on | | | | |
| BIP cover art: no-op `avrcp_image_handle`, BIP entry stubs | (c) | −888 | −16 | −908 | −16 | 0 |
| TWS earbud pairing: 50 entry stubs, 5 data stubs, exact copies of the empty BLE link hooks | (c) | −44 | −172 | −44 | −172 | 0 |
| SPP, SPP update, PAN, IAP and OPP entry stubs | (c) | −52 | 0 | −52 | 0 | 0 |
| All three stub groups (799c15b) | (c) | −1,096 | −188 | −1,100 | −188 | 0 |
| `more_hfp_cmd_support = 0` | (b) | −16 | 0 | −16 | 0 | 0 |
| **Applied total** (be68165) | | **−1,112** | **−188** | **−1,116** | **−188** | **0** |
| ANCS client knockout, WZ26 only, **not applied** | (c) | | | −1,536 | 0 | 0 |

The vendor archives are LLVM bitcode. LTO already folds every `const` and never-written configuration global, so (a) and (d) saved nothing. "Archive member included" in the map overstates what survives LTO. Most pulled members are removed again. The stubs work earlier, at archive extraction. A weak bitcode stub satisfies the reference, so the member is never pulled.

`tools/vendor_trim.py` keeps this safe. The build fails if any of the 28 listed members is linked, because its strong definitions would then override a stub. It also fails if `wz_trim_unreachable` survives LTO. Every dead stub calls that function, so the build fails if any stub is still reachable.

## Why each subsystem was alive

- **BLE in the Wi-Fi edition.** The BLE link layer, LE Audio CIS and BIS, extended and periodic advertising, scan, DUT, FCC, `h4_uart` and the GATT, ATT, SM, ANCS and AMS members are pulled through cross-member references. Examples are `hci_controller` to `ll_link_for_handle`, `lmp` to `tws_api_get_role_internal` and `bredr_link` to `dut_clear_tx_buf`. All contribute 0 bytes after LTO. `config_btctler_modules` is Classic-only and the other flags fold. The only BLE item left is `le_controller_set_mac` with its 172-byte `le_param`. **The Wi-Fi edition does not use BLE.**
- **TWS.** `lmp` calls the TWS role queries, and `tws_phone_link_state_change` kept the 176-byte `tws_conn` alive. That function only writes when `tws_conn` byte 16 is 2. Nothing writes `tws_conn`, so a no-op is equivalent. The 8-byte `.tws_func_stub` table is defined in `lmp.c` and stays.
- **BIP.** `avrcp_get_element_attributes_rsp` calls `avrcp_image_handle`. That function returns at once because `bip_info` is never set. The call alone kept 480 bytes of BIP code and 164 bytes of data.
- **Profile suspend hooks.** The kept `.bt_sleep` and `.sys_event` linker tables reference a suspend hook in HID, HFP, IAP, PAN and SPP. Each costs 12 bytes of code and a 12-byte table entry. The stubs remove SPP, PAN, IAP and OPP. HFP, HID and RFCOMM stay linked, because stubbing them left `wz_trim_unreachable` reachable.
- **Left in place.** eSCO (about 2.9 KB in `lmp` and `bredr_link`), `multi_bd`, `aec_sco` and the SDP record blobs are reached through runtime jump tables in vendor code. Removing them would mean patching vendor binaries.
- **WZ26 ANCS** is genuinely active. It allocates 176 bytes and registers an HCI event handler, so the knockout would change behaviour and is left out.

## Double-precision soft float

None of our code uses `double`. The only users are vendor-internal: `lmp_acl_c_handler` and `wf_rf_common_init` pull about 2,452 bytes of soft-float helpers. Both sit in the Classic controller and RF calibration, which must stay.

## Heap and pool

| Item | Size | Finding |
| --- | ---: | --- |
| `ble_heap` (`.pool`) | 19,456 | Shared by the Classic controller, host stack, RF code and stereo PCM buffering. It is not BLE-only. The BLE-only allocators (at least 11.2 KB of constant requests) are absent from the Wi-Fi edition. The Classic constant requests total about 5.6 KB, not all live at once, plus variable LMP buffers. The physical peak was 15,384 bytes through pairing and shared playback. **Do not shrink it** without a new high-water measurement. `heap_high` is copied out only in `BLE_CONSOLE` builds. |
| `tasks` | 7,440 | Three tasks in both editions (`ble_os.c` `NTASK`). Unchanged. |
| `bd_base` | 4,196 | The controller's DMA base. Fixed. |
| `profile_bredr_pool_hdl` (`.bss`) | 2,104 | A vendor-static pool of fixed size. Unchanged. |

The trim saves no pool. The static RAM saving comes from `tws_conn` and the BIP data.

## Simulator comparison

The tool was `fm1-live.exe` with the `wz_emu.py` fixtures at a simulated 240 MHz. It compared every LCD frame hash and the full PCM capture of untrimmed and trimmed packages.

| Run | Frames differing | Audio | Pinned checkpoints |
| --- | ---: | --- | --- |
| WZ26 normal | 0/397 | Identical | 9/9 |
| WZ26 SAFE START | 0/144 | Identical | 1/1 |
| Wi-Fi normal | 443/748 | Identical | 6 of the 7 that untrimmed matches |
| Wi-Fi SAFE START | 1/144 | Identical | 1/1 |
| Controls: untrimmed against itself, also with input 3× slower | 0 | Identical | |
| Control: only the 16-byte HFP change, input 1×, 2× and 3× slower | 0 | Identical | |
| Wi-Fi, one knockout at a time | BIP 21, TWS 333, profiles 0 | Identical | |
| Wi-Fi, layout padded back to the untrimmed sizes | 1 at 1×, 53 at 2×, 1,315 at 3× | Identical | |

WZ26 matched exactly. In the Wi-Fi edition, the first difference is one encoder detent. At frame 305 the menu highlights **Color** instead of **Mixer**. Later key presses then act on different menu rows, which also turns Bluetooth on in one run. At 3× slower input a single `e0:-1` at 14.97 s moved the highlight in one build and not the other. SAFE START drew the same screen one frame (16 ms simulated) later. Changes that move code addresses produce these differences, but the 16-byte change does not. This matches the encoder sensitivity in the [packaged comparison](comparison.md), where open-compiler builds dropped fast detents. The simulator does not run A2DP or the radio, so it cannot show radio equivalence. **Treat the Wi-Fi difference as input timing.** Bluetooth behaviour has not been shown in the simulator.

## What the trimmed stack can no longer do

These features were already unreachable before the trim. No call path, configuration or profile registration enabled them. The stubs remove dead code only.

- No TWS earbud-pair mode or TWS media, call and power sync.
- No BIP cover art over AVRCP.
- No SPP or SPP update, PAN or BNEP, OPP, OBEX or vCard, or IAP.
- No HFP three-way-call commands (`more_hfp_cmd_support`). HFP itself was already unused.
- No BLE in the Wi-Fi edition. It was already off.

HFP, HID, RFCOMM, the A2DP sink SDP record, eSCO and AEC remain as in the vendor build.

## Hardware checks still needed

- Pair with WH-1000XM5 and Pixel Buds Pro from scratch and from a stored key. Stream audio on both.
- AVRCP absolute volume in both directions, and track metadata. BIP lives on that response path.
- Reconnect started by the FM-1 and by the headset, after power cycling and after going out of range.
- Sniff mode, role switch and link supervision timeout.
- Wi-Fi and Bluetooth coexistence in the Wi-Fi edition during session traffic.
- WZ26 BLE sessions with ANCS-capable phones nearby.
- `ble_heap` high-water in a `BLE_CONSOLE` build across all of the above. Only then can the heap be resized.
- Encoder input on hardware, to separate simulator quadrature timing from firmware sampling.

## Reproduce

```sh
export WZ_DEPS=/path/to/deps
make wifi-vendor        # Wi-Fi edition, runs the trim guard
make firmware-vendor    # WZ26, runs the trim guard
CC=gcc sh tools/wz_host_checks.sh
sh tools/wz_candidate_checks.sh
make wifi-test
python3 tools/wz_space.py build/headphone-session-wz26
```

At be68165 both target builds and all three host suites passed on WSL with GCC.

Commits: 799c15b adds `firmware/src/ble/vendor_trim.c`, `tools/vendor_trim.py` and the `tools/build_headphone.py` hook. be68165 sets the HFP command flag.

# C2 · AC79 1.2.14 compatibility

**Keep 1.2.13 for the release and the WZ26 reference.** Both integrated profiles fit with 1.2.14. The change costs flash and static RAM on both profiles, and the new libraries have not been tested over the air. The compiler, packaging SDK, production archive pins and USB loader are unchanged.

## Integrated Stage 1 comparison

On 7 December 2026 the vendor compiler built four detached copies of [`e640354`](https://github.com/sporqist/fm1-wz/commit/e640354d30a2bbc674fe24027b2179d0ef1fcdc2). The Wi-Fi profile uses the integrated WZ1.0-RC1 WPA2 session and Classic headphones. The Classic comparison uses BLE FM-Link and Classic headphones. Each control extracted the vendor 1.2.13 radio sources from `64afb30`. Each candidate extracted 1.2.14 from `5fa84a9` and substituted the seven verified radio archive hashes in the build process only. All four detached source trees stayed clean.

| Integrated profile | App bytes | App free | Static bytes | Static free after reserve | Pool bytes | Pool free after reserve |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Wi-Fi 1.2.13 | 576,484 | 5,080 | 91,320 | 2,840 | 331,840 | 4,032 |
| Wi-Fi 1.2.14 | 577,196 | 4,368 | 91,344 | 2,816 | 331,840 | 4,032 |
| Classic 1.2.13 | 579,228 | 2,336 | 93,212 | 948 | 335,676 | 196 |
| Classic 1.2.14 | 579,972 | 1,592 | 93,252 | 908 | 335,676 | 196 |

All four maps left 132 bytes in the RAM-code region and 11 bytes in the 15-bit Classic DMA window. The Wi-Fi links also passed the TX and RX DMA placement assertions. Each build matched the 69 ABI probes, 65 updater functions and pinned 6,493-byte loader. Simulated audio, jitter and headset recovery tests passed. The probe refused inherited packaging switches and produced no installer.

These checks cover build compatibility. Before changing the release SDK, compare physical WPA2 joins and recovery, live edits with two active headsets, dropout counters, retained bonding, and recovery on both FM-1s. A matching loader does not verify Wi-Fi OTA transport or interrupted updates.

## Frozen WZ26 comparison

On 7 December 2026 the vendor compiler built the same WZ26 source and historical About date with each SDK. Seven archives changed. The controller and profile configuration sources, compiler runtime and SBC energy archive retained their hashes. The 69 measured ABI symbols matched on both SDKs, including the probed OS layouts and Bluetooth command and event values. This check does not cover every interface in the libraries.

| Eight-track headphone build | 1.2.13 | 1.2.14 |
| --- | ---: | ---: |
| App bytes | 580,780 | 581,524 |
| Application bytes remaining | 784 | 40 |
| Static RAM bytes | 93,180 | 93,220 |
| Static bytes after reserve | 980 | 940 |
| Pool bytes after reserve | 196 | 196 |

Both runs passed the RAM-code and Bluetooth startup checks, the 65-function update comparison and pinned loader verification. The 1.2.14 probe stops before packaging. The standalone BLE app shrank by 44 bytes while the full headphone build grew by 744. Use the full build to evaluate fit.

## Reproduce on Linux

Start with the [reference prerequisites](reference.md). Use a separate checkout of the [official tag](https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK/tree/AC79NN_SDK_V1.2.14_2026-10-13). The probe extracts Git objects by commit into a temporary directory and applies the seven candidate pins only there.

```sh
python3 tools/ble_libs.py check-abi
git clone --depth 1 --no-checkout --branch AC79NN_SDK_V1.2.14_2026-10-13 \
  https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git build/sdk14
AC79_BT_SDK="$PWD/build/sdk14" python3 tools/wz_sdk14.py
```

For the integrated comparison, select the firmware revision by checking it out before running the probe. Set `sdk13` and `sdk14` to Git checkouts containing the two pinned commits. A header-only export cannot supply the Git objects.

```sh
sdk13="$HOME/.local/share/fm1-wz/reference/radio"
sdk14="$PWD/build/sdk14"
for profile in --wifi --classic; do
  AC79_BT_SDK="$sdk13" python3 tools/wz_sdk14.py "$profile" --control
  AC79_BT_SDK="$sdk14" python3 tools/wz_sdk14.py "$profile"
done
```

The standalone header comparison requires the SDK headers to be checked out. The isolated probe reads Git objects and performs that comparison on the extracted files. It uses committed HEAD for either integrated profile, ignoring local edits. Without a profile flag it still builds frozen WZ26 and retains the detached pin table required by the [open LLVM experiment](llvm.md). The production hashes remain in [ble_libs.py](../../tools/ble_libs.py).

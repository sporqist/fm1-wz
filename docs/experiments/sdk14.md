# C2 · AC79 1.2.14 compatibility

**Keep 1.2.13 for the WZ26 reference.** The 1.2.14 radio build fits with only 40 bytes of application space to spare. The new libraries have not been tested over the air. Keep the existing packaging SDK and USB loader unchanged.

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

The standalone header comparison requires the SDK headers to be checked out. The isolated build reads the SDK from Git and performs that comparison on the extracted files. The production hashes remain in [ble_libs.py](../../tools/ble_libs.py). Repeat on the recovered Wi-Fi code before deciding whether to advance the candidate to the physical pair.

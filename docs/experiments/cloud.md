# Recovered Wi-Fi reference and engineering handoff

The original cloud workspace started at [WZ26](https://github.com/sporqist/fm1-wz/commit/14d2468). On 7 December 2026 we reconstructed its firmware edits from source changes recorded in the development session, then fetched the [fm1-base revision](https://github.com/charlesvestal/fm1-base/tree/12f0a0d5aed45fa0a80f8c748b81db2cfa79279c) and the exact BSP submodule it names. See [third-party notices](../../firmware/third_party/fm1_wifi/README.md). The package contains no pair-specific password. The instrument generates the code at pairing time. The historical build that embedded a key is excluded.

The first clean checkout exposed an untracked header in the cloud build. The reviewed Wi-Fi helper reads the WL82 random register for pairing and nonces. [The source check](../../tools/check_update_path.py) accepts **only the reviewed SHA-256** for that new header. A negative test changes the address and requires rejection. The USB loader, recovery, boot and storage sources retain their original checks.

## Reproduce both references

Use the [pinned Linux environment](reference.md) and a full Git clone. The reference commands build only historical commits. Choose the development command below to test current edits.

```sh
python3 tools/wz_reference.py --twice
python3 tools/wz_reference.py --wifi --twice
```

Two independent clean builds of [21c4461](https://github.com/sporqist/fm1-wz/commit/21c4461) matched the original cloud installer SHA-256. The fixed date enforces the exact About screen. A second run through the reference command verified all three hashes in both paths. Each took 23.22 seconds in the Linux filesystem during that parallel run.

| WZ26-WIFI output | SHA-256 |
| --- | --- |
| Application | `de3b214ee9f791a4ddafcee427d8cedfc9770aa28acb4e07c40d566d92c27dfc` |
| USB loader | `cc98eed224299fa42ca22a546073e0f8b98d8362e26b5f325a9aaeab287bdf5d` |
| Installer | `c3a50282d2d0ba6c189ca9ff0f8dd489d63671e6eaf46365522fa7f5561e247a` |

## Development build

Use fresh Linux checkouts with Git line-ending conversion off. A converted SDK config file will fail the library guard. Start with `make bootstrap` or use the same pinned environment as above with a checked-out radio SDK.

```sh
make wifi-vendor
python3 tests/wifi/pair.py --layer-bench
python3 tools/wz_layout.py --map build/headphone-session-wz26-wifi/fit.map
```

The merged build includes the sanitizer fixes and has a different digest. Its application still uses 536,668 bytes and the 65 update functions match. Compared to WZ26, application headroom rises from 784 to 44,896 bytes. Static and pool margins after reserves rise from 980 and 196 bytes to 4,524 and 4,304 bytes. Wi-Fi replaces BLE session transport in this configuration. It keeps Classic Bluetooth headphones, the full factory bank and the slicer. LAYER adds three presets at the end of the factory list.

Simulated pairs passed wrong-code rejection, saved pairing, bidirectional messaging, loss and role exchange, independent stereo encoding and save/reload to A–D from either panel. Wider save replies reduced the combined count from 668 to 146. This experiment covers saving. The [paired baseline](pair.md) separately measures initial and warm project transfers. Neither test measures RF coexistence.

## Stage 1 selection and rollback

Keep the [JieLi compiler](llvm.md), [SDK 1.2.13](sdk14.md), separate 1.2.1 packaging inputs, original USB loader, host-side signing checks and [original flash map](layout.md). The vendor Bluetooth Classic libraries and packaging blobs still require the pinned SDKs. Use the recovered WPA2 stack for the Wi-Fi candidate. Keep WZ26 available for BLE sessions and controllers. The [open compiler comparison](comparison.md) shows why a smaller build cannot yet replace this reference.

Before any physical test, obtain consent, save active work and verify separate backups of each instrument. Preserve named projects, samples and personal settings. Do not downgrade a project containing LAYER to WZ26. Keep a separate pre-upgrade copy. If qualification fails, restore the verified original package via the [USB recovery path](../RECOVERY.md) and compare restored data to the matching pre-upgrade backup. Wireless writing remains disabled.

**Hardware pending.** Measure both role orders, saved pair reconnect, headset coexistence, audio deadlines, edit and rejoin latency, LCD and LEDs, stack high-water marks, power loss and listening results. The recovered image is an engineering reference. It has no hardware release qualification.

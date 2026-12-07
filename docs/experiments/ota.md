# Wireless update decision and USB recovery

**Stage 1 decision — keep wireless installation disabled.** The FM-1 has a single application bank. Its independent updater needs a USB host to supply the application again after restart. A local Wi-Fi transfer ends when that updater takes over. The [Stage 1 recovery requirement](../WZ-STAGE-1.md#wi-fi-firmware-updates) rules out overwriting the only working radio while depending on it to finish the update.

## Measured space

These are packaged builds and host simulations. No device writes, keys or real power cuts were used here. The [layout audit](layout.md) and [partition definitions](../../tools/wz_layout.py) cover the entire 1 MiB flash. All end addresses below are exclusive.

| Flash range | Existing owner |
|---|---|
| 0x00000–0x04000 | Boot and device head |
| 0x04000–0x93000 | Application update window, 143 sectors including metadata and padding |
| 0x93000–0x97000 | Reserved below projects |
| 0x97000–0xE0000 | Projects, recovery, variations, locks, samples, presets and radio A |
| 0xE0000–0xE5000 | USB loader staging and update record |
| 0xE5000–0xFC000 | Stock configuration and calibration |
| 0xFC000–0x100000 | Settings, radio B and reserved final sector |

| Bytes | WZ26-WIFI `21c4461` | Stage 1 Wi-Fi `692c574` |
|---|---:|---:|
| Application in 581,564-byte slot | 536,668 | 538,868 |
| Unused application bytes | 44,896 | 42,696 |
| Whole padding sectors in bytes | 40,960 | 40,960 |
| Standalone application rounded to sectors | 540,672 | 540,672 |
| Application compressed with zlib 9 | 411,648 | 414,436 |
| Application compressed with XZ 9 | 374,540 | 376,808 |
| Retained Wi-Fi object in executable flash | 15,004 | 15,016 |
| Same object packed as loader blocks | 13,646 | 13,660 |

The frozen package SHA-256 is `c3a50282d2d0ba6c189ca9ff0f8dd489d63671e6eaf46365522fa7f5561e247a`. The 609,649-byte local Stage 1 package measured here had SHA-256 `9cd5109dd78547944b15d2ce6139f21a408490f2bb4ef049a1e7ab7f7fc3b1ba`. These identify test inputs only. Packaging metadata may vary between builds.

### Why the candidate paths fail

1. **Inactive bank.** Even all 446,464 bytes after the application window would fall 94,208 bytes short of the rounded application alone. Those bytes are already occupied or reserved. There are zero independently available sectors in the current map.
2. **Complete compressed staging.** The [package writer](../../tools/fm1pkg_make.py) pads the slot. The [loader](../../firmware/loader/ldr_core.c) checks and replaces changed sectors throughout that window. Its padding cannot hold an independent update. Even assigning all ten whole padding sectors to staging would leave a 335,848-byte deficit for the Stage 1 XZ payload alone. XZ here measures compression potential without budgeting a decoder. The [RAM audit](../../tools/wz_layout.py) also leaves only 8,864 bytes in aggregate after reserves, split across three regions.
3. **Independent radio and sector replay.** The [running app](../../firmware/src/ota.c) accepts at most 19,968 loader-body bytes in the 20 KiB staging area. The packed USB body already takes 6,461, leaving 13,507. Repacking just the retained Stage 1 Wi-Fi object as independent 4 KiB LZ4 blocks takes 13,660. Adding the existing [M3 digest table](layout.md) of 4,596 bytes exceeds the budget by 4,749 bytes before the signature, verifier, radio dependencies, independent startup, credential handling or transfer service. This measures reuse of current components. A redesigned boot path would need separate evidence. A delta update also needs verified recovery for every interrupted state and a way to retrieve the missing base or candidate.

[JieLi's AC79 guide](https://doc.zh-jieli.com/AC79/zh-cn/master/module_example/system/update.html) distinguishes dual-bank network updates from single-bank local staging and reserved resource writes. The existing [RAM loader](../../firmware/loader/loader.c) implements USB. Its CRCs and chip checks do not authenticate a release. It clears the update record before testing the new app's health. No persistent trusted sequence, signed manifest verifier or failed-boot rollback has been demonstrated on the FM-1. The M3 simulation assumes these facilities and an external sender.

Reopen the decision only with an independently bootable, space-accounted recovery design that preserves USB and all user data. Demonstrate authenticated model, version, pairing compatibility and image checks, downgrade rejection, power and saved-work checks, local confirmation and cancellation before erase, progress and restart instructions, then interrupted resume and failed-first-boot recovery without USB. Test physical power loss only with separate permission.

## USB recovery evidence

[The fault harness](../../tests/wz_ota_resume.c) runs the actual loader core against synthetic NOR and the repository's simulated USB peer. It forces all application sectors to differ. At each of 143 sectors it simulates a disconnect during download, an erased sector, a torn page, completed programming and completed readback. Each replay assumes the boot code re-enters the loader and the same USB package is available. It checks the surviving record and protected bytes, counts outstanding erases, compares the entire 1 MiB after recovery and repeats a complete installation to check that unchanged sectors need no rewrite.

Both packages passed 715 interruptions each. The Stage 1 package also passed with GCC undefined-behavior sanitization. The app-side staging tests, installer mocks and simulated ROM rescue passed. Optional JavaScript package comparison and stock V15 install checks lacked their local fixtures and were skipped. The harness cannot establish physical flash behavior, boot ROM re-entry, USB enumeration, interrupted record cleanup or healthy first boot.

### Operator procedure for a separately authorized install

1. Stop playback. Check battery power, save any unsaved take without overwriting occupied slots and verify a separate backup of each unit's projects, samples and settings. Check release compatibility with both units and existing project features. Keep the previous compatible package and backups. Connect one FM-1 by a reliable USB data cable and close other MIDI clients.
2. Verify the exact package SHA-256 against a trusted release record with `sha256sum` or PowerShell `Get-FileHash`. In a Python environment with `mido` and `python-rtmidi`, run `python tools/fm1_install.py --info` and verify the target. Run `python tools/fm1_install.py path/to/verified.fwsc`, review the prompt and leave USB attached through both phases. Keep the package and loader checks enabled.
3. If the transfer stops, follow the installer's reconnect message. Check `--info` again. If the update loader is present, rerun the same command with the **same verified file**. The [installer](../../tools/fm1_install.py) resumes the loader phase and the loader skips matching sectors. If the running application returns, check its actual version before deciding whether to retry. USB product identity alone does not establish the firmware build.
4. After restart check the version from the firmware console, projects, samples, audio routing and normal operation before touching the second unit. If neither the app nor loader responds, stop ordinary installation. Follow the [documented Mac ROM rescue](../RECOVERY.md) with the pinned stock V15 image and two matching flash reads. Preserve the full backup. Once stock USB operation is restored, reinstall a compatible release via USB before editing projects. ROM rescue is a separate operation requiring authorization.

## Reproduction and link sweep

Use a clean checkout with the pinned Linux build inputs. These commands target build artifacts and mock devices only.

```sh
FELUCCA_BLE=1 python3 tools/build_headphone.py --standalone --wifi --package
out=build/headphone-session-wz26-wifi
python3 tools/wz_ota_fit.py "$out"
cc -O3 tests/wz_ota_resume.c -o build/resume
build/resume "$out"/*.fwsc
cc -O2 tests/ota_test.c -o build/phase1
build/phase1 "$out"/*.fwsc
python3 tests/install_test.py
python3 tests/fm1_uboot_test.py
FELUCCA_BLE=1 python3 tools/wz_link_sweep.py
```

The [link sweep](../../tools/wz_link_sweep.py) rebuilds a temporary reference and refuses to compare unless it matches the original application byte for byte. It checks layout, updater disassembly and radio startup for each successful link. On `692c574`, merging constant globals saved 212 bytes, scheduler mode 3 saved 44, and an inline threshold of −5 saved 8. Per-function and data sections added 544. Lowering the link optimization level to O1 exposed unresolved vendor dependencies. The other tested options offered no greater saving. These static checks provide no audio or RF timing guarantee. Keep the release flags and runtime registration tables intact. Any further reduction should measure individual retained vendor services against feature and radio regressions.

# Firmware Room · WZ26-WIFI

**Both Wi-Fi packages passed the virtual instrument test on 7 December 2026.** They produced identical stereo samples during the scripted pad demo. The LCD captures differed during startup and animation. The final sampled screen matched. This test covers one virtual FM-1 at a time. It does not exercise network discovery, pairing, Wi-Fi traffic, Bluetooth headphone output, physical audio timing or installation.

## Package identity

Each local installer was 609,649 bytes. Before boot, the filename, SHA-256 and source revision were checked against its adjacent cloud build report. Both reports indicated clean source trees, 536,668 application bytes, the pinned [WZ26 loader](reference.md) and vendor compiler, and codec optimization `Oz`. Matching a local build report is an integrity check. It does not authenticate an update.

| Source | Installer SHA-256 |
| --- | --- |
| Recovered cloud build `21c44618ee515d9ca09a10f28a6442789e444b10` | `c3a50282d2d0ba6c189ca9ff0f8dd489d63671e6eaf46365522fa7f5561e247a` |
| Integrated candidate `e389b53f920b21be1a4417ffee2a7fbb087d4779` | `34e17a049dc19256c6d6d86244e972896365452e93135bcdcd42ce40a18a49d9` |

## Replay

Use a checkout containing the recovered Firmware Room files. Keep each package and its `build-report.json` in a separate ignored directory. The following example uses `build/room-inputs/cloud` and `build/room-inputs/merged`. The browser's local file picker and the Node test's extra package arguments do not check build reports themselves.

```sh
set -eu
python3 tools/build_firmware_room.py --fetch
for edition in cloud merged; do
    dir="build/room-inputs/$edition"
    python3 - "$dir" <<'PY'
import hashlib, json, pathlib, sys
root = pathlib.Path(sys.argv[1])
report = json.loads((root / "build-report.json").read_text())
name = "Wanderzirkus-FM1-WZ26-WIFI.fwsc"
digest = hashlib.sha256((root / name).read_bytes()).hexdigest()
if report["package"] != name or report["sha256"] != digest:
    raise SystemExit("Package and report disagree")
print(report["source_commit"], digest)
PY
    node tests/firmware_room.mjs "$dir/Wanderzirkus-FM1-WZ26-WIFI.fwsc" pads
done
```

Compare the two printed pairs with the table. The first build downloads the [upstream browser VM](https://github.com/joakimeriksson/fm1-emu/tree/badaa012777a7d395c7af4a254abedffe622556c/web) to ignored build storage if absent. It verifies WASM SHA-256 `4b5a993a50be27742954318e2c783c944bcc0b5e7f959ab7cbf6d1d726e7a5a0` and worklet SHA-256 `33fabc20a8b823a550ab9b2064b5904d87d5f3d6ad6eaeced90562fb0b77bd75`. Keep the matching upstream MIT licence with the browser files. The separate [native reference captures](emulator.md) can be included with `--capture build/emu0/capture-…`. That gallery uses the verified 240 MHz WZ26 reference and does not certify a Wi-Fi image.

## Observed results

Node 26.11.1 ran the real worklet against an in-process stereo output at 44.1 kHz, 128 frames per call. The 120 MHz guest booted from scratch flash. The demo tapped HOME at 1,800 ms and played F3, A3, G3, A3 four times at 250 ms intervals starting at 2,400 ms.

| Metric | Cloud | Integrated |
| --- | ---: | ---: |
| Guest time at test exit | 6,729 ms | 6,729 ms |
| Nonblank LCD updates | 119 | 119 |
| Peak magnitude, each channel | 0.1849365 | 0.1849365 |
| Guest halts | 0 | 0 |

An additional instrumented replay compared every output quantum and LCD update. Across 2,244 calls, SHA-256 of the two successive 128-sample little-endian Float32 channel buffers per call, left then right, was `ba7ca43d364f6b9a1cb7b9c2500aec2c891c58d4aaf4c4359b8f0b38906c73bb` for both images. The worklet reported zero starved halves in the intervals it reported. These summary tests do not establish glitch-free playback on hardware.

The instrumented replay paired non-null RGB565 LCD buffers by update number. **56 of 119 buffers differed.** At 775 ms the two images were partway through drawing different portions of TRACKS. At 2,446 and 6,346 ms the control labels agreed and the displayed scope waveforms differed. The last LCD update at 6,520 ms matched. The differential run was a separate diagnostic. The standard Node smoke test checks progress, nonblank LCD updates, peak level and halts.

Muted headless Chrome 158.0.8127.108 with Playwright 1.64.0 passed all four combinations of package and viewport, 390 × 860 with touch support and 1,280 × 860. Each run used a fresh browser context, a loopback-only static site and blocked external requests. Checks covered 27 note keys, 14 panel buttons, horizontal fit, rejection of an invalid file, recognition of the local Wi-Fi demo, a nonuniform 240 × 240 LCD, nonzero audio meter, pause, resume and power-off. The optional gallery showed all ten reference screenshots. No listening test was performed.

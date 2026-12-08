# Packaged emulator baselines

> Since 1.3.0 the runner checks the Wi-Fi edition only: the WZ26 fixture and the `--wifi` option are gone (the text below is the record of 1.0 to 1.2).

## Wi-Fi edition

Run `python tools/wz_emu.py` on the [002214f build](https://github.com/sporqist/fm1-wz/commit/002214f). For a later installer use `--observe --package PATH` and inspect the differences. Keep the older WZ26 fixture for rollback checks.

Two clean vendor builds gave the same application SHA-256 `aa350adef1fa063a6b8651fa90cef7233a890e62310b03b276438cf46af6910b` and installer SHA-256 `a99d9fb84e0ecf09581bb703cc0eb47631499fb058a860c389ed406307e12851`. The application used 577,860 bytes. Neither installer was flashed.

I inspected the 240 × 240 captures of Neon, Session, Recovery, empty recovery, Home, Sounds and Mixer. Repeating the script reproduced all 12 normal image hashes and 527,735 stereo frames of PCM. SAFE START matched its original image, 101,470 silent frames and the emulated USB identity. The runner rejected the WZ26 package under the Wi-Fi profile. The WZ26 profile still passed.

The old WZ26 menu sequence now lands on Hardware Calibration because the menu order changed. A burst of four simulated detents also sometimes advanced three rows on the Wi-Fi build. This test spaces individual detents by 140 ms. Verify fast turns independently on the physical panels. The capture period of 16 ms describes the emulator recorder, not how frequently the firmware updates the LCD.

## WZ26 reference

**Adopt for host regression tests.** On 7 December 2026 the unchanged [reference installer](reference.md) booted under [fm1-emu 0.5.1](https://github.com/joakimeriksson/fm1-emu/tree/badaa012777a7d395c7af4a254abedffe622556c). The normal and SAFE START runs matched ten reviewed LCD frames and both complete audio captures byte for byte. A separate SAFE START boot answered the installer's identity query over emulated USB. These are software tests. No instrument was connected to the runner or flashed.

## Reproduce

The measured host was Windows x64 with Python 3.11.9, Pillow 12.3.0 and Cargo 1.95.0. Install Git, Rust with a native linker, Pillow and the [upstream build prerequisites](https://joakimeriksson.github.io/fm1-emu/dev/). Build the [WZ26 reference](reference.md) or supply its exact 609,649-byte package with `--package PATH`.

```sh
python tools/wz_emu.py --fetch
python tools/wz_emu.py
python tools/wz_emu.py --observe --package path/to/candidate.fwsc
```

The first command obtains the pinned source. Cargo builds `fm1-live` with its lockfile and may download dependencies. All emulator sources and results stay under ignored `build/emu0/`. The [runner](../../tools/wz_emu.py) checks the source revision, tracked changes and package digest. The default image is `build/headphone-session-wz26/Wanderzirkus-FM1-WZ26.fwsc`. A WZ25 image was rejected before execution. A separately built WZ26 reference reproduced the same captures.

Every invocation prints a fresh capture directory. Its `report.json` records the package and emulator, scripted key events, simulated times, hashes, differences and USB result. Under each of `normal/` and `safe/` are named PNGs, `audio.wav`, the original PCM in `work/audio.raw` and a trace. The USB identity transcript lives in `usb/trace.log`. Use these artifacts as the handoff to Firmware Room. The [Firmware Room import](room.md) now works with the original capture. The `--observe` mode permits other images and always reports an observation, even when the hashes match. Frame names describe the expected WZ26 state. Inspect the images when testing new UI or changed timing.

## Observations

Each run starts from the package with no supplied flash dump, no attached MIDI equipment and a virtual 240 MHz clock. [Upstream's recorder](https://github.com/joakimeriksson/fm1-emu/blob/badaa012777a7d395c7af4a254abedffe622556c/crates/fm1-live/src/main.rs) samples the LCD every 16 simulated milliseconds, including repeated frames, and records stereo signed 16-bit little-endian audio at a nominal **44,118 Hz** with startup silence. This is the emulator's recording convention. LCD sample count does not measure the firmware's frame rate.

| Boot | Virtual time | LCD samples | Stereo frames | Absolute peak |
| --- | ---: | ---: | ---: | ---: |
| Normal | 6,350 ms | 397 | 280,147 | 1,971 |
| SEQ held at boot | 2,300 ms | 144 | 101,470 | 0 |

The exact comparisons use SHA-256 of each original 240 × 240 PPM including its header and the complete PCM file. The following screens were inspected visually.

| Simulated ms | Expected display |
| --- | --- |
| 128 | Wanderzirkus seal and HORTATOR splash |
| 1,280 | All eight track rows at 120 BPM |
| 1,888 and 2,176 | PLAY active, sequencer cursor advancing |
| 3,600 and 4,016 | HOME held to open MENU, then SELECT on BLUETOOTH |
| 4,800 | Bluetooth page with RECOVERY selected |
| 5,520 | Local slot A, RECOVER, NO BACKUP and READ ONLY |
| 6,240 | HOME returned to all eight tracks |
| 2,176 on the second boot | SAFE START, NO AUDIO and USB UPDATE READY despite PLAY and C4 input |

The third boot holds SEQ and attaches the emulator's virtual USB host. The host configured Hortator at 354 ms, sent the read-only [installer query](../../tools/fm1_install.py) at 1,800 ms and received `FM-1_900` at 1,816 ms. The parser matched the package identity. The run never sent an update command.

The WZ25 control in observation mode also matched all ten frames, both recordings and the identity. Package verification matters because this panel path alone cannot distinguish those versions.

These checks cover empty-state recovery navigation and safe-start availability. They do not exercise a saved recovery copy, interrupted flash writes, physical USB, radio coexistence, headphone output or the FM-1's real timing. Retain paired source simulations and authorized hardware checks for those paths.

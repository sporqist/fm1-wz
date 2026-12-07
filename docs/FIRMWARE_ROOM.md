# Firmware Room

Firmware Room boots an FM-1 installer in the [fm1-emu](https://github.com/joakimeriksson/fm1-emu) browser emulator. No USB connection is needed. The physical devices are never programmed by this page.

## Try a package

Run from the repository root with Python 3, Git and a recent browser.

```sh
make demo
python3 -m http.server 8080 --bind 127.0.0.1 --directory build/firmware-room
```

Open [the local room](http://127.0.0.1:8080/) and choose a build or open a local installer. Start with low listening volume. The first build fetches and verifies the pinned emulator. Later builds can use `python3 tools/build_firmware_room.py` offline. Community examples fetch their own packages when selected. The room only bundles local WZ packages present at build time.

Use `python3 tools/build_firmware_room.py --capture build/emu0/CAPTURE` with a [passing native WZ26 capture directory](experiments/emulator.md) in place of CAPTURE to include the reference gallery. The builder checks its LCD and audio hashes. See [the browser replay results](experiments/room.md) for the worklet tests. Each emulated panel runs alone. Use the paired C simulations and physical tests for multiplayer behaviour.

## Screen studies

Open **Design review** or [browse the six directions](http://127.0.0.1:8080/directions/) in the local room. Select a direction and expand **Browse all six pages**. Compare how the designs show a changed parameter, the selected sound and a partner's activity. The [cloud research](research/README.md) records the design rationale. The previews use browser synthesis and simulated controls. They do not describe installed device features.

## Distribution

The builder only assembles files it knows. `--community-only` excludes local firmware, captures and design studies. `--zip` creates a static site archive. A distributable WZ package needs a matching clean build report or the exact historical WZ26 digest. The matching source comes from a committed Git revision. Keep local previews and test packages private and check the included notices before redistribution.

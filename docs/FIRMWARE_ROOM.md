# Firmware Room

From the repository root, run `make demo` to assemble the phone and desktop player. The first run downloads the pinned emulator and verifies its SHA-256. With the VM cached, `python3 tools/build_firmware_room.py` works offline.

```sh
python3 -m http.server 3000 --bind 127.0.0.1 --directory build/firmware-room
```

Open [the local player](http://127.0.0.1:3000/) in a browser and tap **Start firmware** to enable audio. On a phone, use an HTTPS preview. Select a bundled build, load a local installer, or select a community example. A community example needs network access the first time its package is loaded. Pause preserves the running instrument. A new boot starts with scratch flash.

The personal room picks up packages from the local WZ build directories and checks their digests. Pass `--community-only` for the public catalogue without local packages. The [builder](../tools/build_firmware_room.py) handles clean-source requirements for distributable bundles.

With a local WZ package present, run `node tests/firmware_room.mjs` after assembly to exercise the audio worklet. The virtual machine drives one LCD and one stereo output. Use `make wifi-test` for the two-peer software regressions. See the [emulator comparison](research/firmware-emulation.md) for what each test exercises.

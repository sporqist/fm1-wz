# Running FM-1 firmware on a computer

> Historical cloud research from 7 December 2026. Measurements and proposals refer to the cloud working tree. These notes do not describe a verified release or authorize Stage 2.

**A browser can execute the actual WZ26 and WZ26-WIFI installable images.** We booted both original `.fwsc` packages with the pi32v2 machine in `fm1-emu`, sent front-panel inputs, and captured changing LCD frames and nonzero audio. We repeated the checks with a published Felucca 1.5 package from a separate project. This makes binary execution a practical way to compare instruments while preserving each firmware's own controls, sequencer and synth engine.

## Which implementation answers which question?

| Implementation | What runs | Evidence and limits |
| --- | --- | --- |
| **fm1-emu** by Joakim Eriksson | Emulates the FM-1 CPU and peripherals. Its Rust core runs natively and as WebAssembly. The browser worklet accepts a package, boots it, advances guest time, exports stereo PCM, and reports LCD/LED changes. The upstream native runner can also save flash, send scripted keys, and collect USB audio. | **Executed here** with the three packages below. The list on its public site distinguishes exercised firmwares and catalog entries available to try. The upstream README also reports stock V13/V15/V16. Radio interoperability and physical DAC latency were outside our tests. [Pinned implementation](https://github.com/joakimeriksson/fm1-emu/tree/badaa012777a7d395c7af4a254abedffe622556c) · [Worklet ABI and render loop](https://github.com/joakimeriksson/fm1-emu/blob/badaa012777a7d395c7af4a254abedffe622556c/web/worklet.js) · [Public emulator](https://joakimeriksson.github.io/fm1-emu/) |
| **fm1-emulator** by Simon Johansson | A separate QEMU-based emulator for FM-1 application images and update packages. Upstream's native version models two cores, audio and the panel. Its experimental browser build shows the LCD. | **Upstream tests**, including stock FM-1_015 and Felucca 1.5, panel smoke tests and stress runs. The documented browser version has no sound yet. The stock Wi-Fi radio is modeled as inert. [Pinned compatibility table and browser caveats](https://github.com/simonjohansson/fm1-emulator/blob/519a13b879d744f5c05bfe3c4e5d4e04d8d4ae34/README.md) |
| **WZ/Hortator source simulator** | Rebuilds the instrument's C UI, sequencer and DSP as WASM against a host hardware layer. The native harness exposes internal state for fast deterministic assertions. The build script accepts an explicitly selected source revision. | **Repository source and build documentation.** Useful for comparing individual DSP renders or testing pending source changes. Importing an arbitrary `.fwsc` requires the binary emulator above. For session semantics the repository also has a two-instrument simulation. [Simulator build](../../tools/build_sim.sh) · [What is modeled](../SIMULATOR.md) · [Paired instrument test](../../tests/session_pair.py) |
| **fm1-mobile-emu** | Multiple selected firmware C trees compile against their host simulators. A common touch panel drives the active module. Rendering in an AudioWorklet advances time and periodically reports the instrument LCD. | **Upstream implementation and version list.** Felucca 1.7.0, SLOOP 2.8.3, X0X and Melodee appear among the supported source ports. A new firmware needs a compatible host port/build; its mere presence on a firmware hub does not make it compatible. [Pinned supported firmware and architecture](https://github.com/hb3p8/fm1-mobile-emu/blob/98d8a7242a1ac619cf4dbc69c5be762523971ad3/README.md) |
| **fm1-base and Optimist** | fm1-base exposes a simulated platform for application builds, including an in-process Wi-Fi access point or client, DHCP and UDP events. Optimist publishes a source simulator and a separate emulator build path. | **Upstream implementation and documentation.** Controlled network scenarios are valuable for message loss, reconnect and state convergence. Simulated peers do not measure Wi-Fi/Bluetooth coexistence, radio airtime or headphone acoustics. [fm1-base networking and emulator](https://github.com/charlesvestal/fm1-base/blob/94bfb85395073f8816bba439e72fd1acc48c9f52/README.md) · [Optimist build targets](https://github.com/w0ts/optimist/blob/517d1de2136f2b426257b8154dc39b7dd425068c/BUILDING.md) |

## What actually ran

The Linux x86-64 native runner came from the official v0.5.1 release. For the browser target we retrieved the actually deployed WASM and worklet tagged `badaa01` on the upstream page. A Node 24 port shim invoked the real AudioWorklet processor with stereo 128-frame buffers, 44.1 kHz and JIT enabled. This exercises the worklet/VM boundary. A browser's audio-device permission, user-gesture policy and speaker latency require separate UI checks. [Native release](https://github.com/joakimeriksson/fm1-emu/releases/tag/v0.5.1) · [Felucca 1.5 publisher release](https://github.com/hugelton/Felucca/releases/tag/v1.5)

| Actual package | SHA-256 | VM time at 240 MHz | Changed LCD frames delivered | Peak left PCM, full scale = 1 |
| --- | --- | ---: | ---: | ---: |
| WZ26 | `cb3259d43c347921cbaf250583a1931aa941978ae10c0f7543396d7984b8cff4` | 4,502 ms | 49 | 0.18494 |
| WZ26-WIFI | `c3a50282d2d0ba6c189ca9ff0f8dd489d63671e6eaf46365522fa7f5561e247a` | 4,501 ms | 49 | 0.18494 |
| Felucca 1.5 | `65edcbda2ef65bbbaf28384b95e052228432539fb606c4454a077410f82d761f` | 4,501 ms | 71 | 0.19913 |

All three reported zero halt status and no worklet errors. Peak analog samples on the native runner were 6,060, 6,060 and 6,525 respectively, on a signed 16-bit scale. Both WZ images returned peak 12,120 on a separate native USB-audio capture. The unplayed WZ control produced 190,464 analog stereo frames with peak zero. **An advancing audio-frame counter alone therefore cannot establish that the instrument is producing music.**

At boot, WZ opens TRACKS and its white keys edit steps. The first demo tap moves to HOME. A separate two-bar test tapped F3, A3, G3, A3 repeatedly at 250 ms intervals on HOME (120 BPM eighth notes) with 60 ms presses and no final PLAY. At 100, 120 and 240 MHz both WZ packages produced a nonzero waveform and changing panels without a guest halt. At 120 MHz standard/Wi-Fi produced 175,984/176,030 nonzero left samples over 6,700 guest ms. These are compatibility observations; the machine clock is an emulator setting.

### Reproduce the analog audio check

Use the Linux `fm1-live` from the linked native release and an unmodified package. The argument to `--bench` is guest milliseconds. A good smoke test starts a clean flash image for every run. The same script string can be passed as UTF-8 bytes to the upstream worklet's `script` boot field. For Felucca we used `2000:C4@115,2600:C4^,2850:D4@120,3200:D4^`.

```sh
FM1_BENCH_KEYS='1500:HOME,1580:HOME^,2000:F3@120,2100:F3^,2250:G3@110,2350:G3^,2500:A3@115,2600:A3^,2850:F3@120,2950:F3^,3200:PLAY,3280:PLAY^' \
FM1_BENCH_WAV=audio.raw FM1_BENCH_PANEL=panel.ppm \
fm1-live --fwsc build/headphone-session-wz26-wifi/Wanderzirkus-FM1-WZ26-WIFI.fwsc --mhz 240 --bench 4500
```

The measured WASM SHA-256 is `4b5a993a50be27742954318e2c783c944bcc0b5e7f959ab7cbf6d1d726e7a5a0` and the worklet SHA-256 is `33fabc20a8b823a550ab9b2064b5904d87d5f3d6ad6eaeced90562fb0b77bd75`. Upstream's emulator is MIT-licensed. Firmware images have their own licensing and source-distribution terms. An imported package needs its own flash-save identity, so changing firmware never silently loads another instrument's settings. [Emulator license](https://github.com/joakimeriksson/fm1-emu/blob/badaa012777a7d395c7af4a254abedffe622556c/LICENSE) · [Upstream persistence implementation](https://github.com/joakimeriksson/fm1-emu/blob/badaa012777a7d395c7af4a254abedffe622556c/web/persistence.js)

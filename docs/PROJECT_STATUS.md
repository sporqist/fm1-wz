# FM-1 Wanderzirkus project status

> Historical cloud status from 7 December 2026. The claims below refer to the cloud working tree. Consult the current project plan and test records before installing or distributing firmware.

**7 December 2026.** The working tree contains a packaged **WZ26-WIFI** build for two FM-1s. It pairs from the panel, carries FM-Link over direct Wi-Fi and renders a local stereo mix for each player’s Bluetooth headphones. The build still includes the existing synth engines, factory samples and user sample support. The synthesis-only redesign is at the specification and research stage.

The checkout is on `main` at `14d2468`. That commit added next-bar rejoin to WZ26. The Wi-Fi edition, build pipeline changes and synthesis research include uncommitted work. The local installer’s build report records `source_dirty: true`, so the commit alone does not identify this binary.

The current design work joins editable synth voices, a shared musical project and generative panel feedback. The browser studies cover 36 screens, including Undertow’s note history and the simulated two-player harbour. The design brief records the choices made through play and the proposed first firmware duet. [Current design brief](research/README.md#current-design-brief)

## What is implemented

| Area | Current behavior |
| --- | --- |
| Pairing and audio | Standard WZ26 uses Bluetooth FM-Link. In WZ26-WIFI the host creates a channel 6 WPA2 network and the guest enters a 16-digit hex code on the panel. Compatible units can pair after independent builds. Session data travels over UDP. Each FM-1 renders at 44.1 kHz and encodes SBC for its own Classic A2DP headset. [Wi-Fi setup](../WANDERZIRKUS.md#wi-fi-host--join-with-classic-headphones) |
| Multiplayer | Shared gives either panel access to all eight tracks. Split assigns four tracks to each player. Time Sync gives each player an independent project on the same transport. Players can browse independently, save a shared project to either unit and rejoin a running song on a bar boundary. [Session guide](../WANDERZIRKUS.md#open-a-session) |
| Projects and sync | The FDRG save uses a 3,840-byte project record with linked lock and variation objects. Shared saves check library dependencies. Wi-Fi file saves negotiate up to 192 data bytes per reply. Ordinary project joins still use FM-Link replies of up to 20 bytes. [Save format](../firmware/src/project.c) · [File transfer](../firmware/src/bt_session_file.c) · [Join protocol](../firmware/src/bt_replica.c) |
| Sound | The playable catalogue includes two-operator FM, a gated ACID voice, modal percussion and sample playback. The new LAYER voice has a pitched body, a click and a noise tail, with LYRKICK, LYRTOM and LYRSNARE patches. Adding it and its patches cost 448 bytes of application flash and reused existing voice RAM. [LAYER controls and benchmark](../WANDERZIRKUS.md#layer-percussion) |

## Build and verification

The verified local installer is `build/headphone-session-wz26-wifi/Wanderzirkus-FM1-WZ26-WIFI.fwsc`. Its SHA-256 is `c3a50282d2d0ba6c189ca9ff0f8dd489d63671e6eaf46365522fa7f5561e247a`. The table comes from the same build’s ELF and linker map. Available RAM excludes the build’s reserves.

| Region | Used | Reserved | Available |
| --- | ---: | ---: | ---: |
| Application flash | 536,668 B | 0 B | 44,896 B |
| Static RAM | 89,636 B | 4,144 B | 4,524 B |
| Buffer pool | 331,568 B | 8,192 B | 4,304 B |

Since 2026-12-08 the pool reserve is 2,048 B (user decision for the frozen 1.x line, [FIT.md](ble/FIT.md)). The table is the 7 December build against the old reserve.

From the repository root, `make wifi-test` runs the host pair and save regressions. On x86-64 Linux, `make bootstrap` followed by `make wifi-vendor` also builds the installer, linker map, build report and interactive `space.html` in the directory above. The target uses the pinned JieLi PI32v2 Clang 4.0.1 fork with size optimization and selective link-time optimization. The CI workflow defines GCC and Clang host jobs and a clean-worktree installer comparison for standard WZ26. The Wi-Fi target and its reproducibility check currently sit outside that workflow. [Make targets](../Makefile) · [Current host CI](../.github/workflows/wz-host.yml)

**Host tests passed on 7 December.** The Wi-Fi pair regression exercised panel pairing, role exchange, recovery after packet loss and independent A2DP reconnects. Both panels saved to both units across slots A–D and reloaded the same project data. Across the save fixtures, two bulk-capable endpoints needed 146 file replies. Pairings using the legacy format needed 668. [Pair test](../tests/wifi/pair.py) · [Cross-version save test](../tests/wifi/save.py)

**Hardware evidence.** Earlier WZ13 and WZ16 runs exercised two physical FM-1s on Bluetooth FM-Link. WZ13 also recorded a stream to one physical headset. For WZ26-WIFI, the panel, transport and headphone evidence comes from host simulation. Two physical units streaming to two headsets during Wi-Fi sync still need measurements of missed audio deadlines, dropouts, event lateness and acoustic alignment. Published LAYER timings cover the mixer on the host. [Device measurements by version](../WANDERZIRKUS.md#hardware-playback-and-sync)

Both WZ26 packages boot and produce audible PCM in the phone/desktop Firmware Room virtual machine. Its two-bar audition uses timed panel input. [Run the demo](FIRMWARE_ROOM.md) · [Compatibility measurements](research/firmware-emulation.md)

## Research and design decisions

| Direction | Evidence and remaining work |
| --- | --- |
| Synthesis-only instruments | The design calls for an expressive percussion voice and a held-note melodic synth with editable patches. Seven factory sample objects occupy 66,035 B of application flash. A target type-layout probe removed 7,808 B across eight live tracks by omitting sample-layer and playback state. Net space and render cost depend on the replacement instruments. [Sound and firmware research](research/modern-firmware-opportunities.md) |
| Shared musical state | The proposal gives patches, parameters, patterns and automation stable identities across saves, panel edits and sync. The host orders accepted operations against musical time. Replay must account for seeded randomness, simultaneous events and voice allocation. Today each unit can shed a voice independently under load. A lossless join-packing experiment reduced one arrangement fixture from 293 data replies to 24 and from 4,631 to 2,821 application bytes. The packet format is a host prototype. [State design and reproducible probe](research/session-state-opportunities.md) |
| Panel and radio | Proposed UI work includes ordinary four-control sound editing on both panels, step-lock scope, pairing-code entry on the 16 white keys and screen-reader output. An isolated target relink recovered 8,340 B of pool RAM by removing the generic offline waveform preview. A connectionless Wi-Fi transport also exists as a bench experiment. The packaged firmware uses WPA2. [Panel research](research/panel-ui-opportunities.md) · [Connectionless prototype](../experiments/connectionless/README.md) |

The proposed first milestone ties these together. Two players shape a snare and bass, record a fill and a step lock, save the project, and reopen it on the other FM-1. Compare the saved state and a replay from a common starting point before local output processing, then measure both radios under load. [Integrated design review](research/README.md)

The follow-up research compares candidate synthesis algorithms and patch encodings, including source studies, host measurements and isolated target compilations. [Synthesis and shared-patch research](research/synthesis-patch-research.md)

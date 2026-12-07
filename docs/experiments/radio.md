# Stage 0 · Radio and Link experiments

**7 December 2026.** Keep the WZ26 reference. Qualify shorter foreground work and clock-first queues in the recovered Wi-Fi build. Keep the independent Bluetooth implementation and Ableton Link experimental. These results cover host tests and cross-compilation. No FM-1 was flashed or heard.

## Reproduce

From the repository root on Linux or WSL, use Git, Python 3.11+ with Pillow, GCC and G++ with C++17, binutils and the sanitizer runtimes. The runner checks repository revisions and keeps third-party sources, logs and all example images under ignored `build/radio0/`. The pinned third-party test scripts run locally. No radio hardware or multicast connection is required.

```sh
# Only the WZ encoder and synthetic foreground model, offline
python3 tools/wz_radio.py --only schedule
# Download pinned test dependencies and run all host checks
python3 tools/wz_radio.py --fetch
# Repeat individual suites with cached sources
python3 tools/wz_radio.py --only suites
python3 tools/wz_radio.py --only interop
# Optional reference example builds with JIELI_TOOLCHAIN and AC79_SDK set
python3 tools/wz_radio.py --only platform
```

The interop check also measures a standalone pi32v2 object when `JIELI_TOOLCHAIN` is set. The platform comparison uses the compiler and SDK packaging files. **Do not install the example builds.** Their project storage map belongs to the example. They have no WZ data compatibility or recovery qualification.

The [runner](../../tools/wz_radio.py) pins [fm1-base](https://github.com/charlesvestal/fm1-base/tree/94bfb85395073f8816bba439e72fd1acc48c9f52), [felucca-bsp](https://github.com/hugelton/felucca-bsp/tree/7a9d4da25e966b7635b6282f6da87025a4568e7e), [Optimist](https://github.com/w0ts/optimist/tree/517d1de2136f2b426257b8154dc39b7dd425068c), [Ableton Link](https://github.com/Ableton/link/tree/a8486ac313ad7c49942e4273eb6851f3e6b797d3) and [Asio](https://github.com/chriskohlhoff/asio/tree/8806a6803cde7054c3049d3666d3ec36786568c5). Optimist points at an older fm1-base submodule, `a6dbc22`. The tests use the independent stacks in fm1-base at `94bfb85`. Optimist provides a provenance reference.

## R1 · Independent radios

The cloud development record shows WZ-specific DMA buffers and an adapter around the open Wi-Fi MAC, crypto, WPA2 station, access point and IP code. It retains the vendor Bluetooth path. Recover the actual source and compare its patches, calibration and coexistence table against the pinned [Wi-Fi stack](https://github.com/charlesvestal/fm1-base/blob/94bfb85395073f8816bba439e72fd1acc48c9f52/docs/wifi/README.md) before attributing any measurements to WZ26-WIFI.

On WSL with GCC 14.2, the upstream Bluetooth suite passed 37 cases and the Wi-Fi suite passed 20. These include AVRCP, AVDTP, SBC, shared radio initialization, WPA2, access point, station and Link tests. The AP driver fixture passed 120 checks. An additional simulated headset application covered selection, loss, a second receiver, forgetting and reboot. Its audio device is a stand-in.

The following linked examples use the same fm1-base Link click app, Wi-Fi station and AP, Bluetooth MIDI and USB audio input. The only toggle is Bluetooth audio. The JieLi Linux toolchain bundle was `20260730.1`. Both builds passed upstream checks for open stacks and DMA placement below `0x01C20000`.

| Example | Image bytes | Static RAM bytes | Pool bytes |
| --- | ---: | ---: | ---: |
| Control | 157,380 | 32,392 | 70,896 |
| With A2DP | 192,816 | 53,340 | 80,496 |
| Added by A2DP | 35,436 | 20,948 | 9,600 |

These are example costs. A WZ port replaces existing code and buffers. Only a complete relink will establish the net cost. The example build also flagged 64-bit multiplies near loads in `uECC_vli_mult` and `SBC_FastIDCT8`. Inspect the generated instructions against the [CPU notes](https://github.com/hugelton/felucca-bsp/blob/7a9d4da25e966b7635b6282f6da87025a4568e7e/docs/CPU.md) before hardware testing.

**Retain the current headphone stack for now.** [The alternative requests a fixed volume of 90/127](https://github.com/charlesvestal/fm1-base/blob/94bfb85395073f8816bba439e72fd1acc48c9f52/bt/br/bt_acl.c) when its AVRCP channel opens. Preserve WZ's deliberate user control, separate requested and reported levels, Digital Only and each unit's bond. Reconcile storage and licensing before integrating. Test actual simultaneous Wi-Fi traffic, USB capture and two headsets with both roles and both headphone models. Host initialization cannot establish radio coexistence.

## R2 · Queue policy and audio

The [scheduler experiment](../../tools/wz_radio_sched.c) feeds the production WZ PCM ring, SBC encoder and packetizer a deterministic stereo ramp at 44.1 kHz in 256-frame halves. One simulated second includes 42 ms of unrelated foreground work, either contiguous or split into 2 ms slices. A simulated service opportunity can send one datagram and pull at most one 476-byte media packet per millisecond. The ten-second fixture queues 4,000 bulk messages, 1,000 edits and 100 clock messages. Priorities are clock, edits, then bulk. The positive control blocks radio progress for 150 ms.

| Policy | Clock max ms | Edit p95 / max ms | Peak queued PCM frames | Max SBC frames per service | Longest pull gap ms | PCM frames lost |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| FIFO, full drain | 82 | 41 / 83 | 2,048 | 16 | 54 | 0 |
| Priorities, full drain | 42 | 1 / 43 | 2,048 | 16 | 54 | 0 |
| Priorities, four-frame cap | 42 | 1 / 43 | 2,048 | 4 | 54 | 0 |
| Priorities, cap and sliced work | 2 | 1 / 5 | 256 | 2 | 14 | 0 |
| Same, 150 ms radio stall | 150 | 1 / 152 | 1,920 | 4 | 156 | 2,816 |

All four no-stall runs produced 409,836 identical SBC bytes, checked byte for byte. Prioritization alone reduced ordinary queue delay but left the long media-service gap. The batch cap limited catch-up work. Slicing the long task shortened the gap. A stopped sink still overflowed the input queue.

**Advance the scheduling candidate to integration.** The queue and service costs are synthetic. These figures do not measure live latency, available CPU, missed DAC deadlines or audible dropouts. Instrument the real driver during discovery, transfer and reconnect before choosing a cap. Compare the [Stage 1 measurements](../WZ-STAGE-1.md#measurement-targets), including worst-case delays, bulk starvation, listener reports and a quiet source.

## R3 · Ableton Link

The [interop fixture](../../tools/wz_radio_link.cpp) exchanges discovery datagrams in memory between Ableton's C++ wire codec and the fm1-base C peer. It starts in one session on an agreed clock. The two sides passed 120 → 150 → 100 BPM, start, stop, stale announcement and peer expiry checks. Across 2,001 points the timelines differed by zero microbeats. That comparison measures arithmetic agreement on the same clock. Separately, fm1-base's Link test passed 151 checks including jittered discovery and authority selection. Its simulated station and AP applications ran 146.18 s and 38.3 s of virtual time respectively.

The isolated pi32v2 Link C object at `-mcpu=r3 -Oz -fno-builtin -fno-common` used 6,646 bytes of code and read-only data, plus 2,268 bytes for one node. It requires `memcpy`. Host node size was 2,416 bytes. The measurement excludes network adapters, UI, buffers and stack. The [C port is GPL-3.0-only](https://github.com/charlesvestal/fm1-base/blob/94bfb85395073f8816bba439e72fd1acc48c9f52/LICENSING.md). Retain the applicable notices and review every linked component before distribution.

**Keep Link opt-in and restricted to Time Sync.** Give a single clock source control at a time. Never echo changes between two clock leaders or import project edits through Link. Test actual discovery with an independent peer over Wi-Fi, fractional and out-of-range tempos, peer loss, phase under load and session switching before offering it on the panel. Keep FM-Link Time Sync as the fallback.

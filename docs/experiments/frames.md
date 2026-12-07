# Measuring LCD traffic during playback

The Wi-Fi mixer, panel lists and sound browser now update smaller LCD windows. The strip renderer keeps peak decay, holds and automation marks, while master level changes leave the title alone. Sound browsing keeps the centre band in place and updates the visible text, engine, playing marker and hints. Entering a screen or forcing a repaint still renders the complete view. No SPI clock, input acceleration, interrupt priority or DSP setting changed.

## Repeat the desktop test

Generate the usual firmware tables in `build/gen`, then run these commands from the repository root.

```sh
cc -O2 -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src -Ifirmware/hal tests/wz_frames.c -lm -o build/wz_frames
build/wz_frames
build/wz_frames --check dim
```

[The test](../../tests/wz_frames.c) advances the simulated clock by 17 ms per UI iteration and exercises each action 128 times. It counts the real LCD windows and data sent to the host DMA adapter. It then rewinds consumed peak data, renders a forced full redraw and compares **every RGB565 pixel**. The timer excludes that comparison and the forced redraw. For an independent check, copy this test alone into a checkout of `6d531d8`, compile there with the same generated tables, and run with `--baseline` and `--baseline dim` to bypass the new byte limits. Compare the hashes in the second column of each run.

## Results on the isolated Wi-Fi build

All 1,792 incremental images matched their full redraws across Neon and the first two-colour theme at 50% dimming. Every image sequence hash matched the original firmware. The byte count includes two bytes per pixel and 11 command/address bytes per LCD window. Modelled time uses the default 12 MHz SPI rate in [lcd.c](../../firmware/src/lcd.c). It excludes encoder scanning, interrupt work, time waiting for the next UI frame and panel response.

| Warm interaction | Original p95 bytes | Updated p95 bytes | Updated p95 wire time | Updated worst bytes |
| --- | ---: | ---: | ---: | ---: |
| Eight moving VUs | 85,550 | 7,764 | 5.18 ms | 8,869 |
| Level and pan | 87,459 | 5,165 | 3.44 ms | 11,819 |
| Mixer track selection | 115,321 | 20,044 | 13.36 ms | 20,690 |
| Display menu cursor | 115,222 | 16,342 | 10.89 ms | 16,342 |
| PRESETS in the sound browser | 115,288 | 22,146 | 14.76 ms | 22,146 |
| K2 bank changes | 115,288 | 23,155 | 15.44 ms | 32,177 |
| Mixer knobs with eight voices, mutes and clipping | 115,321 | 12,033 | 8.02 ms | 40,443 |

All sampled p95 transfers fit within the 25,000 wire bytes available in 16.67 ms at this clock. A bank change or multiple clip, mute and hold transitions together can exceed that allowance. A complete page transition still needs approximately 77 ms of wire time. This is a transport budget, not a measurement of sustained 60 fps or physical knob latency.

The separate desktop DSP run retriggered a LAYER kick and seven K808s every 2,048 frames. All 128 stereo blocks of 256 frames gave the same aggregate PCM hash (`783a41ac`) on both versions. One dimmed run measured 23 µs median and 27 µs p95 process CPU per block on both builds. These numbers depend on the host. The busy mixer run interleaves 768 real synthesized frames with each set of encoder events and checks the resulting screen. The separate `python3 tests/wifi/pair.py --layer-bench` test passed two simulated endpoints, SBC playback, independent reconnect and WPA2 link recovery.

The pinned vendor build grew by 1,040 application bytes and 80 static RAM bytes to 570,820 and 90,820 respectively. Pool use stayed at 331,840 bytes. The 65 updater reference checks, simulated DMA overload, jitter and headphone recovery tests passed. The assembled test package ran for 6,729 simulated ms in Firmware Room, with 120 nonuniform screen samples and a pad demo peak of 0.18494 through its AudioWorklet.

## Physical verification still needed

On two physical FM-1s, capture encoder edge to last changed pixel, p95 and worst DMA service time, buffer underruns, clip holds and radio dropouts while turning PRESETS and mixer controls with eight active tracks and both headsets streaming. Confirm the configured SPI rate on the board before comparing measured times.

# Headphone delivery and recovery

**Keep one full SBC packet as the release startup threshold.** In the deterministic delay experiment, waiting for two more packets removed two missed service opportunities but delayed output by 23.22 ms. With a downstream outage it lost another 1,024 PCM frames. Simple startup padding cannot fix a blocked radio. These are software measurements. The headset, radio, DMA and physical sound have not been measured in this experiment.

`HP_EXTRA_START` ([`headphone_audio.h`](../../firmware/src/ble/headphone_audio.h)) puts that threshold in the firmware for a test build. The first pull of an encoder session waits for that many more whole packets, if the encoded ring can still take two frames then. Each packet adds its duration to the headphone latency for the whole session: 11.61 ms with four 119-byte frames. The release keeps 0. `WZ_HP_EXTRA=n` builds a package with n and runs the host queue test with it.

## Dropouts on hardware (hpfix, 2026-12-08)

Two diagnostics runs heard random dropouts. Without a Wi-Fi session the SDK pulled at most 90.7 packets/s in any second, where four 128-sample frames need 86.13. So after a pull gap the link could catch up by only about 5 %. The tap rejected PCM in bursts in 72 of 118 seconds, at about the rate of the packet deficit. Main-loop service gaps reached 133 ms, and one encoder batch took up to 98 ms under render load. In a busy Wi-Fi session the link moved about 52 packets/s, and pulls stopped for up to 3 s.

- **Units.** `drops` counts PCM frames the tap rejected, 32 at a time. Every rejected block is a splice, so a burst sounds like stutter. `full` counted encodes refused by a full SBC ring, one per main-loop pass. The pass itself is silent, but its PCM backs up into `drops`.
- **Capacity.** The old queues held 2,048 PCM frames (46 ms) and 2,048 SBC bytes (17 frames, 49 ms), so about 95 ms in total, against pull gaps of 90 to 145 ms.
- **Clocking.** The DAC clocks production and nothing slows it. The SDK pulls only when the controller has 1,001 bytes free (`lmp_private_get_tx_remain_buffer` in btstack.a a2dp_source.c `__source_send_media_packet`). So the radio's throughput, not the sink's clock, sets the drain. A free-running producer that drops on full splices audio at the deficit rate.
- **Transmit power.** Nothing in the firmware called `bt_max_pwr_set`. The controller's `rf` parameters (btctrler.a RF.c) are statically 0, and bredr_link.c clamps each link's power step to that ceiling. Headphone links, paging and inquiry therefore ran at level 0 of 11. The SDK's user_cfg.c applies 8 for links and 6 for paging and inquiry. `ble_port.c` now applies `HP_BT_TX_LEVEL` (8, or `WZ_HP_TXPWR=0..11`), 6 and 6. BLE stays at 0. The RSSI of -80 dBm and below near the unit is the headset's signal at our receiver, so it does not measure our power. If it stays that low at level 8, check the antenna match and the crystal and PA trims in `ble_port.c`, which are demo-board defaults.
- **Vendor sizing.** The SDK's emitter demos keep a 3 KiB SBC cbuf (`512 * 6`, about 25 such frames). demo_edr clears it completely on overflow. wifi_story_machine paces sends from a timer and fills underruns with mute frames. The story machine also switches the Wi-Fi coexistence table to 5 ("balanced, Bluetooth mostly sending") while the emitter runs. The open Wi-Fi MAC writes table 0's words (fm1_wifi_wlc.h). That is outside this change.

**The fix.** The SBC ring is 8 KiB: 68 frames, 197 ms at bitpool 53, with the PCM ring's 46 ms on top. The SDK's RTP timestamp is the sequence number times the frame count times 128, so a session keeps four frames per packet. Instead, the bitpool varies per packet. Every frame of a packet shares one bitpool, read back from byte 2 of each queued frame header. Every eight packets the encoder compares what the radio actually moved with what it produced. If the queue grows past 60 ms, or stays above 90 ms, it picks the largest bitpool whose packets fit that throughput, minus a share that drains the backlog in about a second. It falls at most a quarter per window and never below half the negotiated value. It rises one step per window below 30 ms, or after two windows below 60 ms without growth. A radio that pulls nothing gives no throughput estimate. After 150 ms it lowers the bitpool so the free bytes last to 250 ms. Out of bytes, the encoder first leaves PCM queued. Only beyond 250 ms, or with the PCM ring nearly full, does it drop the oldest whole packet: one 11.6 ms splice, counted as `shed`. One service encodes at most eight frames (about 2.6 ms) unless the PCM ring is over half full.

The link replay in [the queue test](../../tests/wz_audio_queue.c) decodes every delivered packet. It requires the decoded stream to stay aligned with the input in every 512-frame block. Over 30 s each:

| Replayed link | Throughput vs stream | Pull gaps | Rejected / discarded | Queue max | Lowest bitpool, frames lowered | Worst block SNR |
|---|---:|---|---:|---:|---|---:|
| good | 2 x | 150 ms every 1 s | 0 / 0 | 104 ms | 39, 9 % | 61.8 dB |
| marginal | 1.04 x | 150 ms every 1.5 s | 0 / 0 | 174 ms | 26, 83 % | 56.6 dB |
| starved | 0.65 x | 150 ms every 3 s | 0 / 0 | 232 ms | 26, 98 % | 56.4 dB |
| clean | 1.5 x | none | 0 / 0 | 11 ms | 53, 0 % | 62.7 dB |

RAM: the SBC ring adds 6,144 pool bytes and leaves 2,300 bytes of the pool spare. On 2026-12-08 the user lowered the build's pool reserve from 8 KiB to 2 KiB for 1.x to make room for it ([FIT.md](../ble/FIT.md)). `WZ_HP_SBC=2048` still builds the old ring, which cannot absorb such gaps. Latency is unchanged on a healthy link: one packet starts the stream, and the queue stays under 30 ms. During trouble the queue grows to at most 250 ms before a packet is dropped.

**Volume.** The K1 VOLUME row showed only the volume the headset last notified. An unanswered SetAbsoluteVolume was reverted after 1.8 s. With sinks that send no CHANGED after a command, the row stayed still and the next turn started from the stale value. The row now shows a request in flight, and an unanswered request becomes the volume. A later notification still replaces it. The SDK re-registers EVENT_VOLUME_CHANGED after each CHANGED: avrcp.c `avrcp_handle_event` sets pending bit 13, and avctp.c sends `avrcp_register_notification(conn, 13)` when `more_avctp_cmd_support` is 1. bt_profile_config.c sets it to 1 for `TCFG_BD_NUM` 1. The SetAbsoluteVolume response never reaches `emitter_rx_vol_change`.

## Clicks and whistles in a Wi-Fi session (hp-audio, 2026-12-09)

Unit B was a guest in a live session and streamed to Pixel Buds Pro at TX level 4. Its H record showed about 3 `drop_events` a second, all of them tap splices. `full` stayed at 0. The SBC queue held 2 to 17 ms, and about 136 polls a second found less than a packet queued. Encoder gaps reached 57 to 81 ms, the radio slice 58 ms, and the bitpool fell from the negotiated 37 to 23. Out of the session, with a lighter project, the same unit had no drops, a steady bitpool of 37/37, a 2 to 3 ms radio slice and a 42 ms encoder gap.

- **Clicks.** Each drop event is one 32-frame block that the DAC tap rejected because the 2,048-frame PCM ring was full. That is 0.73 ms missing from the stream, a step in the waveform at that point. The ring holds 46 ms, and the encoder runs only from the main loop, so any foreground gap longer than that rejects blocks. The headset was waiting for audio, not the other way round. A rejected block is now faded into the newest queued block over 32 frames with a raised cosine, so the ring ends exactly where the rejected block ended. The same frames are lost, but the step is gone.
- **Whistles.** A bitpool well below the negotiated value is the likely cause. The rate controller lowered the bitpool whenever the queue grew past 60 ms. It now lowers it only when no poll in the window found the queue short, because a short queue means the sink was waiting for the encoder and smaller packets would not help. A queue that is shrinking is a radio catching up after a gap, so the controller keeps the bitpool and accepts the delay. When the queue is under 30 ms and the sink has been waiting, the bitpool rises halfway back to the negotiated value in one window, instead of one step.
- **Encoder gaps.** The encoder now also runs after the headset's state machine, between the Wi-Fi link's received frames, and after the coexistence update. These are the main-loop pieces that ran between two encoder services inside `ble_service`. The radio slice is not affected. Its 1.5 ms budget is checked only between SDK task runs, so a single long task run still holds the encoder.

The link replay in the queue test now models a main loop that holds both the encoder and the SDK's pulls (`held`), and a BT slice that holds only the encoder while the SDK keeps pulling (`buds`, at bitpool 37). It counts clicks as decoded samples whose second difference exceeds 1,500. The two test tones stay under 175.

| Replayed link | Before: clicks, max second difference | After | Bitpool min, frames lowered (before, after) |
|---|---:|---:|---|
| held: 64 ms once a second | 29, 11,917 | 0, 1,301 | 53, 0 % (both) |
| held3: 64 ms three times a second | 86, 11,933 | 0, 1,291 | 53, 0 % (both) |
| buds: 58 ms slice 3/s, 270 ms pull gap per 10 s | 81, 13,407 | 0, 1,055 | 37, 0 % (both) |
| buds-slow: the same at 80 % link, 270 ms per 5 s | 81, 13,407 | 0, 1,055 | 30 at 8 %, 30 at 5 % |
| marginal: 104 %, 150 ms gaps | 0 | 0 | 26 at 83 %, 39 at 58 %; queue max 174 then 162 ms |
| good: 200 %, 150 ms gaps | 0 | 0 | 39 at 9 %, 39 at 2 % |

The starved and clean links are unchanged. All of these are host models, and no headset has heard the change.

## The encoder in a software interrupt (hp-swi, 2026-12-09)

A heavy 8-track project on unit A (Pixel Buds Pro, Wi-Fi off) rendered 6.2 ms per 5.8 ms half at 74 % load. Encoder gaps reached 98 to 110 ms against the 46 ms PCM ring, with thousands of tap splices and the bitpool down to 20. The crossfades above hid the clicks but not the cause: the encoder ran on the main loop, so it waited for every render and every SDK task run.

The encoder now runs in software interrupt SOFT7 (vector 127) at priority 1. That is below the BT controller's interrupts (2), the audio DMA (3) and TIMER5 (4), and above the main loop and the BT tasks. The interrupt is made pending by setting bit 7 of the latch at 0x1EEF1A0 and cleared through 0x1EEF1A4, as the AC79 SDK's own RTOS does for its context switch (system.a: `port.c` requests vector `127 - cnum` at priority 0 and pends with `ILAT_SET |= 1 << (7 - cnum)`; `port_asm.S` clears the latch in the handler). The wrapper and the pend are in `hal/fm1_ctx.S`, and `ble_start` attaches the vector. Four things pend the interrupt: the tap once an SBC frame's worth of PCM waits, every pull, TIMER5 when PCM waits and the encoder has not run for 2 ms, and the main loop's old service points. `HP_SWI=0` builds the main-loop encoder instead.

Every queue index has one writer. A whole packet shed at the cap moves the encoder's own position, and the consumer jumps past it at its next pull. A pull sets a flag, and an interrupt that finds the flag set returns at once; the pull pends it again when done. No BT-stack call is made from the interrupt. The main loop resumes the stack's run loop when a run has encoded something. The interrupt needs 1,928 B of the 7,936 B interrupt stack (`tools/stack_depth.py BUILD --roots isr_hp_swi`). The worst nesting is the interrupt, then a BT interrupt, then the render (2,348 B), then TIMER5 (256 B): about 5 KB.

The preemptive model in the queue test (`-DHP_SWI=1`) puts the render, the encoder interrupt and the main loop on one CPU in 50 us steps, with 300 us per SBC frame. It holds the main loop for 81 ms three times a second. With renders of 6.2 ms one half in four and 4.0 ms otherwise, there are 0 drop events and 0 sheds, encoder gaps are at most 13 ms, and the queue reaches 98 ms at bitpool 53 or 110 ms at 37 on a slower link. With every render at 4.8 ms, there are also 0 drop events, with gaps of 6 ms.

On unit A, the same heavy project over about 1.5 min:

| | Main-loop encoder (5205891) | Interrupt (1fd56dc) |
|---|---:|---:|
| tap splices | 13,356 | 0 |
| encoder gap max | 110 ms | 35–41 ms |
| packet sheds | 50 | 5 |
| bitpool min | 20 | 20 |

The interrupt ran about 75 times a second, and its longest run took 3.6 to 4.0 ms. The main-loop fallback never had to pend it, and 786 runs were put off by a pull. Pulls stopped for up to 255 ms and single radio slices took up to 179 ms. The remaining short dropouts are therefore on the send side.

## How to diagnose

On the Wi-Fi candidate, **Can you hear it?** and **No sound?** show BT Input separately from packet movement. OFF means the encoder is closed. SIGNAL means the input recently crossed the probe threshold. QUIET includes normal rests, zero volume, a muted guest and signals the small sampler missed. The probe inspects two rotating stereo positions per 32-frame render block for values outside −32…31 and holds activity for 500 ms. It samples the actual headset tap after monitor gain, including local auditions, even when a full PCM queue rejects the block. It never changes the sound. No device counter confirms that the user heard it.

Use `phones` on the serial console for media state, packets, volume, HCI reason, output route and alignment. `phones signal` queries the current ACL signal estimate when available. Sample `phones stats` sparingly from the foreground. Avoid timing-critical polling because the console shares USB time.

| Readings | Meaning |
|---|---|
| `hz`, `frame_b`, `source` | Encoder sample rate, bytes per SBC frame and the recent signal flag. |
| `pcm_f`, `sbc_b`, `pcm_max`, `sbc_max` | Current PCM frames and encoded bytes, then high-water marks in the same units. Capacity is 2,048 frames and 8,192 bytes. |
| `drops`, `full`, `early` | PCM frames rejected at the tap (the encoder fell 46 ms behind), encodes that found the queue at its cap, and SDK polls before a complete packet. Early polling alone does not establish a glitch. |
| `bitpool`, `bitpool_min`, `low_frames` | Current and lowest bitpool of the session, and SBC frames sent below the negotiated bitpool (rate match: lower quality, no splice). |
| `shed`, `shed_events`, `drop_events` | PCM frames discarded as whole queued packets, the number of such discards, and the number of rejected tap blocks. Each event is one audible splice. |
| `queue_ms`, `queue_max_ms` | Queued SBC audio now and at most, in ms. |
| `age_ms` | Input age of the oldest queued SBC frame, falling back to oldest queued PCM if no SBC frame is queued. Zero when empty. Past the 32-frame timestamp history it is the queued audio duration. |
| `pull_ms`, `pull_max_ms`, `gap_ms`, `encode_us` | Time since last payload pull or open, peak pull gap including current wait, maximum service interval, worst productive encoder batch wall time including interrupts. |
| `prev_drops`, `prev_full`, `prev_pull_ms` | Previous encoder session with drops, a full ring or a pull gap of at least three seconds. Preserved through reinitialization until another such session ends. |
| `radio_ms`, `starts` | Worst cooperative radio service slice while active and cumulative media start commands this boot. |
| `dma_late`, `dma_gap_us`, `mix_us` | Cumulative late halves, longest interrupt entry interval after the initial interrupt and worst render time excluding nested TIMER5 work. The 256-frame period at 44.1 kHz is 5.805 ms. A deliberate audio stop can also stretch the interval. |

Statistics use fixed storage. Only the DAC producer stamps accepted PCM blocks and maintains the source and lost-signal counters. Encoding, pull accounting, recovery and display run outside that interrupt. The 24 MHz TIMER4 deltas wrap after roughly 179 seconds and are intended for short service intervals. Queue ages use unsigned millisecond differences. Console snapshots can straddle a DAC interrupt.

## Bounded recovery

In the Wi-Fi candidate, three seconds without packet progress still shows **Audio paused**. A previously streaming link can attempt **one** media-only restart per connection after four seconds without a payload, with an active encoder, a queue at its cap since the last pull, at least 64 rejected signal-bearing mix blocks since the last pull and current signal evidence. This is a conservative stall detector. No automatic change to volume, pairing, transport or session state is required.

Remote media stop or incoming AVRCP controls during streaming veto automatic repair for that connection. Incoming AVRCP control during the recovery wait cancels the attempt. A manual restart also inhibits automatic repeats. The existing volume wait applies. After one start command, a failed attempt returns to **Audio paused** after eight seconds without escalating to repeated starts. Use **Restart audio**, **Reconnect** or **Disconnect** manually. A real loss of the connection retains the existing saved-peer retry behavior.

## Fixed and adaptive experiment

The [host test](../../tests/wz_audio_queue.c) drives the production PCM queue and SBC encoder at 44.1 kHz with eight 32-frame taps per DAC half and four 119-byte SBC frames per packet. It tries one extra whole packet on a later start following missed service with a timely sink, up to two extra packets. It leaves room to encode another half, freezes adaptation under downstream pressure and reduces the threshold after stable runs. Each run supplies 262,144 PCM frames. The first threshold is measured from the beginning of input, excluding radio startup and receiver delay.

| Simulated workload | Extra packets | First packet (ms) | Missed eligible pulls | Rejected PCM frames | Peak observed queue age (ms) |
|---|---:|---:|---:|---:|---:|
| Steady | 0 | 11.61 | 0 | 0 | 6 |
| Encoder delayed four halves periodically | 0 | 11.61 | 2 | 0 | 30 |
| Same delay | 1 | 23.22 | 1 | 0 | 30 |
| Same delay | 2 | 34.83 | 0 | 0 | 30 |
| Sink absent for 40 halves | 0 | 11.61 | 0 | 6,784 | 238 |
| Same outage | 2 | 34.83 | 0 | 7,808 | 262 |

The simulated sink makes no requests while absent. That explains zero missed eligible pulls during a 232 ms outage. The test compares all delivered SBC payload hashes for lossless runs. Other checks cover continuous zero input, one active channel, a long blocked sink, millisecond wrap, stale source evidence and the small-frame timestamp limit. [Radio tests](../../tests/wz_phones_radio.c) use the pinned SDK declarations with simulated events. [Panel tests](../../tests/wz_phones_panel.c) check that input changes invalidate the screen. No test infers acoustic output from a successful pull.

The isolated Wi-Fi build on `6d531d8` grew from 569,780 to 570,980 application bytes, from 90,740 to 91,224 static bytes, and stayed at 331,840 pool bytes. Classic compiled at 578,540 application bytes, 93,212 static and 335,676 pool. Both packaged variants passed all 65 update-reference checks and the boot and loader checks. These sizes precede the RC version rename. Target stack margin, worst DMA gaps, real restart behavior and audible delivery require hardware verification.

Run the queue test alone from the repository root or use the headphone build, which runs it automatically.

```sh
mkdir -p build
c=firmware/third_party/libsbc
cc -O2 -Wall -Wextra -fsanitize=undefined -fno-sanitize-recover=all -I"$c/include" \
  tests/wz_audio_queue.c "$c/src/sbc.c" "$c/src/bits.c" -o build/queue-test
build/queue-test
```

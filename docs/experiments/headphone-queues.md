# Headphone delivery and recovery

**Keep one full SBC packet as the release startup threshold.** In the deterministic delay experiment, waiting for two more packets removed two missed service opportunities but delayed output by 23.22 ms. With a downstream outage it lost another 1,024 PCM frames. Simple startup padding cannot fix a blocked radio. These are software measurements. The headset, radio, DMA and physical sound have not been measured in this experiment.

`HP_EXTRA_START` ([`headphone_audio.h`](../../firmware/src/ble/headphone_audio.h)) puts that threshold in the firmware for a test build. The first pull of an encoder session waits for that many more whole packets, if the encoded ring can still take two frames then. Each packet adds its duration to the headphone latency for the whole session: 11.61 ms with four 119-byte frames. The release keeps 0. `WZ_HP_EXTRA=n` builds a package with n and runs the host queue test with it.

## How to diagnose

On the Wi-Fi candidate, **Can you hear it?** and **No sound?** show BT Input separately from packet movement. OFF means the encoder is closed. SIGNAL means the input recently crossed the probe threshold. QUIET includes normal rests, zero volume, a muted guest and signals the small sampler missed. The probe inspects two rotating stereo positions per 32-frame render block for values outside −32…31 and holds activity for 500 ms. It samples the actual headset tap after monitor gain, including local auditions, even when a full PCM queue rejects the block. It never changes the sound. No device counter confirms that the user heard it.

Use `phones` on the serial console for media state, packets, volume, HCI reason, output route and alignment. `phones signal` queries the current ACL signal estimate when available. Sample `phones stats` sparingly from the foreground. Avoid timing-critical polling because the console shares USB time.

| Readings | Meaning |
|---|---|
| `hz`, `frame_b`, `source` | Encoder sample rate, bytes per SBC frame and the recent signal flag. |
| `pcm_f`, `sbc_b`, `pcm_max`, `sbc_max` | Current PCM frames and encoded bytes, then high-water marks in the same units. Capacity is 2,048 each. |
| `drops`, `full`, `early` | PCM frames rejected, encode attempts blocked by the SBC ring and SDK polls before a complete packet. Early polling alone does not establish a glitch. |
| `age_ms` | Input age of the oldest queued SBC frame, falling back to oldest queued PCM if no SBC frame is queued. Zero when empty. −1 when over 32 SBC frames are queued and the timestamp history cannot cover them. |
| `pull_ms`, `pull_max_ms`, `gap_ms`, `encode_us` | Time since last payload pull or open, peak pull gap including current wait, maximum service interval, worst productive encoder batch wall time including interrupts. |
| `prev_drops`, `prev_full`, `prev_pull_ms` | Previous encoder session with drops, a full ring or a pull gap of at least three seconds. Preserved through reinitialization until another such session ends. |
| `radio_ms`, `starts` | Worst cooperative radio service slice while active and cumulative media start commands this boot. |
| `dma_late`, `dma_gap_us`, `mix_us` | Cumulative late halves, longest interrupt entry interval after the initial interrupt and worst render time excluding nested TIMER5 work. The 256-frame period at 44.1 kHz is 5.805 ms. A deliberate audio stop can also stretch the interval. |

Statistics use fixed storage. Only the DAC producer stamps accepted PCM blocks and maintains the source and lost-signal counters. Encoding, pull accounting, recovery and display run outside that interrupt. The 24 MHz TIMER4 deltas wrap after roughly 179 seconds and are intended for short service intervals. Queue ages use unsigned millisecond differences. Console snapshots can straddle a DAC interrupt.

## Bounded recovery

In the Wi-Fi candidate, three seconds without packet progress still shows **Audio paused**. A previously streaming link can attempt **one** media-only restart per connection after four seconds without a payload, with an active encoder, a full encoded queue, at least 64 rejected signal-bearing mix blocks since the last pull and current signal evidence. This is a conservative stall detector. No automatic change to volume, pairing, transport or session state is required.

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

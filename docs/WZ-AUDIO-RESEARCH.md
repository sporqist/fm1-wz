# Stage 1 audio architecture

**Protect the local mix first.** A slow headset, Wi-Fi transfer or screen redraw must never hold up the next DAC half. Measure where audio stops before changing queue sizes or reconnecting. A good packet trace cannot establish that a listener hears music.

This is a research and test plan for the [Hortator upgrade](WZ-ROADMAP.md). The baseline is [WZ26](https://github.com/sporqist/fm1-wz/commit/14d2468). The proposals below still need qualification on a physical pair.

## 1. Find the first missed deadline

| WZ26 boundary | What to record during the same time window | First response to a fault |
| --- | --- | --- |
| [DAC interrupt](../firmware/src/audio.c) | Render time per 256 frames, late halves and voice shedding. At 44.1 kHz the deadline is 5.80 ms. The existing 85% threshold is about 4.93 ms. | Profile the worst block and time with interrupts disabled. Defer non-audio work. |
| [PCM and SBC queues](../firmware/src/ble/headphone_audio.c) | Input and encoded queue depth, oldest frame age, longest gap between encoder runs, dropped PCM frames, stalls and negotiated format. | A full PCM queue with space downstream points to late encoding. A full encoded queue with no pulls points downstream. |
| [Headset connection](../firmware/src/ble/headphone_radio.c) | Time since last payload pull, media start attempts, disconnect reason, signal strength when available, volume requests and reports. | Distinguish failed connection, failed media start, interrupted pulls and user pause. Preserve the bond. |
| Physical output | Compare USB reference, analogue click and acoustic headphone capture on one time base. Mark audible skips and silent starts. | Investigate routing, headset source selection and volume even when local counters look healthy. |

Collect counters in fixed storage. Read summaries outside the interrupt. Preserve the last failure before encoder initialization resets its counters. Start with the existing [console and listening checks](../WANDERZIRKUS.md#listen-on-bluetooth-headphones).

## 2. Schedule work around audio

- Keep rendering, the USB tap, PCM enqueue and analogue gain ramp bounded. Do SBC encoding outside the DAC interrupt. Preserve the single-producer, single-consumer handoff. Never wait for a radio lock, allocate memory or write a log in the render path. [Android's real-time audio guidance](https://source.android.com/docs/core/audio/avoiding_pi) explains the queue design.
- WZ26 already snapshots the PCM write position before encoding and retries a stalled full queue after 25 ms. Measure the cost of draining a backlog. Compare the current loop with short encoding batches interleaved with radio service, giving clock, transport and edits priority over assets. Preserve complete SBC packets and their timestamp progression.
- Keep Wi-Fi callbacks short. Queue mode changes and scans for foreground execution. [Jieli's AC79 Wi-Fi guide, sections 3.1.15 and 3.1.29](https://doc.zh-jieli.com/AC79/zh-cn/release_v1.0.3/module_example/wifi/wifi_instruction.html) warns about blocking driver callbacks and describes a build with Wi-Fi QoS disabled. Verify the actual Wi-Fi port before relying on SDK facilities. Test association, scanning, bulk transfer and idle links separately. [Espressif's coexistence design](https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-guides/coexist.html) illustrates why these states merit separate tests. Its radio scheduling policy does not establish the FM-1's behavior.

## 3. Try bounded buffering only where it helps

The existing PCM ring holds 2,048 stereo frames, or 46.4 ms at 44.1 kHz. That is capacity, not a latency target. The separate 2,048-byte SBC queue holds a variable duration. Calculate its fill time from the negotiated frame size, samples per frame and sample rate.

First compare fixed buffering against an adaptive **startup** threshold within existing memory. On repeated starvation with timely radio pulls, try one additional whole SBC packet at the next start. Cap the experiment at two extra packets and reserve room for an incoming DAC half. Reduce the threshold after stable runs. Measure added start latency and steady-state delay. Avoid changing packet length or dropping sound to chase a target. [Android's buffer tuning guide](https://developer.android.com/games/sdk/oboe/low-latency-audio) supports tuning against measured underruns. The proposed bounds are an FM-1 experiment.

Do not add buffering when the encoded queue is already full. Multi-second stalls require a recovery path. Extra queued audio would only make the monitor later.

## 4. Separate connection, volume and audibility

Give pairing and troubleshooting dedicated screens. Show the chosen device, connection progress, the next action and a way back. Distinguish **Connected**, **Starting audio**, **Sending audio** and **Audio paused**. Offer **Test sound** at a low level on request, **Restart audio** for an existing link and **Reconnect** for a lost link. Keep **Forget** separate and confirmed.

- Preserve WZ26's bounded wait for remote volume and its saved-device retry backoff. Stop retries during manual selection or deliberate disconnect. An automatic media restart should require evidence of sustained failed delivery while audio is expected. Try once, then cool down and offer manual recovery. Never reset the session or erase a bond to repair audio.
- Track requested, confirmed and unknown headset volume separately. Match responses to the active connection. Accept headset-side changes and renew notifications where supported. Keep MASTER local. Never restore a previously loud value automatically. [Bluetooth SIG AVRCP 1.6.3, section 6.13](https://files.bluetooth.com/wp-content/uploads/dlm_uploads/2024/10/AVRCP_v1.6.3.pdf#page=93) defines absolute volume and change notifications. Check which events the pinned SDK actually exposes.
- Silent music, a muted project and a guest awaiting the next bar are legitimate. Healthy packet pulls plus nonzero decoded samples establish source activity only. [Sony documents a competing silent multipoint source](https://helpguide.sony.net/mdr/wh1000xm5/v1/en/contents/TP1000534512.html). That is one diagnostic possibility, not a diagnosis of every silent XM5. Never raise volume or repeatedly disconnect on this evidence.

## 5. Align monitoring without moving the beat

Retain [WZ26's click calibration](../WANDERZIRKUS.md#align-the-speaker-or-wired-output-with-bluetooth). Store the offset locally per bonded device and negotiated format. For a peer's headset, exchange only the selected timing offset and validity for this session. Recheck after a codec, buffering or route change. [Bluetooth SIG A2DP 1.4.1, sections 2.3 and 5.1.1.2](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/a2dp_v1-4-1_1752513648/A2DP_v1.4.1/out/en/index-en.html) makes source-side delay reporting support optional. If exposed, use the report as an initial estimate and still verify acoustically.

Keep the sequencer and USB timing unchanged. Ramp analogue gain down before changing delay storage, prime the new path, then ramp up only if routing allows. Preserve **Digital Only** through every failure. The present 0–300 ms analogue delay borrows echo memory and switching it clears the echo tail. A fade can reduce clicks but cannot recover the lost tail. Two independently buffered headsets may still differ.

## Release evidence

Run the same eight-track project on BLE and direct Wi-Fi. Swap roles and headsets independently. Include no headset, one and two, walking and turning, a cold join, a save, a rejoin, rapid edits and busy scope redraws. Inject encoder starvation and stopped radio pulls separately in [audio](../tests/headphone_audio_cases.h) and [connection](../tests/headphone_radio_test.c) tests. Verify intentional silence never triggers recovery.

Target 30 minutes of uninterrupted playback with both listeners reporting no unplanned silence or skips. Report start failures and recovery times separately. Publish the tested conditions, actual counter deltas, longest scheduling gaps and measured output offsets. A simulator pass alone cannot establish RF reliability or audible output.

# A playable metal-contact voice for the FM-1

> Historical cloud research from 7 December 2026. Measurements and proposals refer to the cloud working tree. These notes do not describe a verified release or authorize Stage 2.

A half-open hi-hat can keep rattling after the stick has gone. Closing the pedal during that tail changes both the rattle and the ring. That is a useful target for a synthesis-only instrument: one held voice can respond to a live gesture, and neither FM-1 needs a recording of it. **Prototype one sparse contact exciter feeding two short-lived, inharmonic resonances.** Keep WZ's 808-style metallic oscillator as the comparison. The first target listening test is whether a player can distinguish a loose hat, a tightening hat and a foot closure at matched loudness.

## Three technically different starting points

| Primary source | What the source demonstrates | Transfer to the FM-1 and audible tradeoff |
| --- | --- | --- |
| Sekiguchi & Samejima, *Physical modeling and sound synthesis of the hi-hat* (2023) | Two vibrating cymbals and edge contacts are modeled with finite differences. The authors compare calculated and measured spectrograms, vary inter-cymbal gap and strike position, and report a brighter simulated tone when struck toward the edge. Their gap experiment also produces an unrealistically persistent late tail. | Use the result as an articulation reference. Give tightness control over energy loss **and** the interval between contacts. Let edge position rebalance bright resonances. The distributed plate solver, including contact handling, has no demonstrated WZ real-time budget. [Paper, §§4.2–4.4](https://doi.org/10.1250/ast.44.352) |
| Takamitsu Endo, *DoubleLoopCymbal* | Its sample loop mixes an impact exciter, half-closed noise and a separate closing exciter into cascaded all-pass loops. Half-closed excitation multiplies a short decay by high-passed shaped noise. Closure instead excites the high-pass from signed, decaying pulses. | Borrow the distinction between *ongoing contact* and *the act of closing*. Keep a compact state per ringing voice. The desktop implementation uses double arithmetic, variable delay buffers, random distributions and optional 2× processing. A tiny fixed-point voice needs its own budget and alias checks. [Signal flow](https://github.com/ryukau/VSTPlugins/blob/1de53ed65ba217cd5691baccb4435811be020f83/DoubleLoopCymbal/source/dsp/dspcore.cpp#L238-L312) · [Exciters](https://github.com/ryukau/VSTPlugins/blob/1de53ed65ba217cd5691baccb4435811be020f83/DoubleLoopCymbal/source/dsp/delay.hpp#L388-L476) |
| Fagerström, Schlecht & Välimäki, *Non-Exponential Reverberation Modeling Using Dark Velvet Noise* (2024) | Each sparse pulse goes to one filter from a dictionary, with time-varying selection probabilities. Offline fitting controls spectral evolution independently of broadband decay. Their evaluated targets are room impulse responses. | A second experiment could send early impulses mostly to a bright metal band and late impulses mostly to a darker band. A handful of per-stage probability and level parameters could give a crash a changing color through its tail. Sparse impulses can sound like ticks in an exposed tail. The paper's accuracy and complexity figures apply to its reverberator. [Author manuscript](https://arxiv.org/abs/2403.20090) · [Journal publication](https://doi.org/10.17743/jaes.2022.0138) |

Stochastic shaker synthesis is established. STK's Shakers source decays shake energy, draws collision events according to object count, excites resonances, and has a distinct ratchet path. The proposed change for WZ is deterministic, performable contact articulation within its existing audio budget. The current metal engine already generates the six-square 808 metal source and filters it for hats. LAYER already mixes pitched body, click and noise. A new kit of presets for either can be auditioned alongside the contact voice. [STK reference implementation](https://github.com/thestk/stk/blob/6aacd357d76250bb7da2b1ddf675651828784bbc/include/Shakers.h) · [WZ metal voice](../../firmware/src/dm_metal.c) · [WZ LAYER voice](../../firmware/src/dm_layer.c)

## Target-compiled contact probe

An isolated arithmetic probe advances a voice-local xorshift32 once per sample. A fixed probability selects a signed impulse and two damped second-order sections ring at approximately 3.1 and 6.85 kHz at 44.1 kHz. There is a fixed upper bound of one collision and two filter updates per sample. No event list, audio recording, dynamic allocation or random-distribution library is required.

| Quantity | Observed result |
| --- | ---: |
| Compiler and options | JieLi pi32v2, 20260730.1 package, `-Oz -fno-builtin -ffunction-sections -fdata-sections` |
| Object code | 154 B total: 116 B contact step and 38 B pole helper |
| State | 12 B per voice verified by the target compiler |
| Probability thresholds out of 65,536 | 40 / 160 / 640 |
| Contacts in first 8,820 samples with seed 0x12345678 | 1 / 13 / 77 |
| Maximum absolute output for the three test cases | 1,371 / 1,516 / 2,436 |
| Output hashes at host GCC `-O0`, `-O2` and `-O3` | 1,473,379,048 / 630,379,458 / 1,137,690,000 at all three optimization levels |

**Add a guaranteed stick attack.** At the lowest tested density the random process produced just one collision during 200 ms. That is useful for the dying rattle and poor for a step that needs an immediate downbeat. Give the player *Strike*, *Gap*, *Metal* and *Decay*. Strike should trigger the direct attack at the event sample. Gap should change both contact density and loss; a downward pedal crossing can trigger a softer closing burst. Smooth coefficient/control changes between blocks. Test the tight and loose extremes against a plain envelope on the current metal source.

These are isolated object and host arithmetic measurements. The 12 B excludes patch data, routing, strike/closure envelopes and radio events. The 154 B excludes that integration, sign/level mapping, any new stereo processing and linker changes. The test did not measure execution time on a pi32v2, validate subjective quality, or demonstrate simultaneous radio performance.

<details>
<summary>Probe and reproduction details</summary>

Save as `contact.c`. The external energy argument for this probe is restricted to 0 through 1024 and the PRNG seed must be nonzero. Pole state is bounded to ±8191 so the signed products and difference fit in 32 bits.

```c
```

Compile with `"$JIELI_TOOLCHAIN/pi32v2/bin/clang" -target pi32v2 -Oz -fno-builtin -ffunction-sections -fdata-sections -c contact.c -o contact.o`, then inspect with `"$JIELI_TOOLCHAIN/common/bin/objdump" -h contact.o`. The two text sections were 0x74 and 0x26 bytes. For each host density, zero-initialize the four filter words, set the RNG seed and call the step 22,050 times. At zero-based sample i below 8,820, pass integer energy `1024 * (8820 - i) / 8820`; thereafter pass zero. Count threshold crossings only during the first 8,820 samples. Fold the signed integer output with `hash = (hash ^ (unsigned)output) * 16777619u`, starting from 2166136261u. All four filter words ended at zero in all three cases.

</details>

## Integration gates

1. **Replay a performance.** The current drum pool seeds noise from a global voice-age counter. The existing waveform preview already uses separate scratch. Derive a nonzero contact seed from the committed occurrence, track and a versioned random stream. Keep that stream stable across a rename or gain edit, and isolate future private auditions. Exercise a sustained hat with a mid-tail closure and duplicate/reordered control messages. Check both rendered PCM and PRNG progression across differing render-block boundaries. A running join needs a documented tail policy or a checkpoint of the resonator state. [WZ voice initialization](../../firmware/src/drum_core.c) · [Session replication harness](../../tests/session_replica_test.py)
2. **Listen to controlled contrasts.** Render isolated edge/bow strikes, a pedal sweep, open–closed sixteenths, and eight tracks under load. Loudness-match the examples; the uncontrolled probe peak rises with density. Record transient latency, time-varying energy above/below 1 kHz, peak level, clip count, and tail energy after closure. Listen for thin repeated pitches, periodic ticking, and the click from changing parameters abruptly. The two fixed resonances deliberately expose the risk of a narrow, bell-like timbre. [Existing audio metrics](../../tests/drum_metrics.h)
3. **Measure on the real build path.** Start by reusing existing track/voice scratch and fixed-point coefficients. Record the signed change in flash, BSS and buffer pool from candidate and baseline link maps. Compare maximum render work at minimum and maximum collision density and during repeated closures. Keep the headphone tap active in the stressed case and verify the simulator emits PCM and encoded audio throughout. Exact comparison of a second stage with sparse filter routing needs the same patterns and control sweeps. [Audio ISR](../../firmware/src/audio.c) · [WZ performance workloads](../../tests/wz_perf_test.c) · [Headphone cases](../../tests/headphone_audio_cases.h)

# Synthesis engines and shared patches on the FM-1

> Historical cloud research from 7 December 2026. Measurements and proposals refer to the cloud working tree. These notes do not describe a verified release or authorize Stage 2.

Research update, 7 December 2026. These are candidates for the synthesis-only edition. WZ26-WIFI still runs the existing engines and save format. Its application has 44,896 bytes of flash, 4,524 bytes of static RAM and 4,304 bytes of pool RAM available after reserves. Removing sample assets or changing the track layout requires a new link before counting any additional space. [Current build and evidence](../PROJECT_STATUS.md)

## What should two players be able to do?

One player can design a snare that changes character from a ghost note to an accent. The other can play a held bass, set a timbre change on a single step and record a sweep. Either player can save the project, reopen it on the other FM-1 and recover the same patches, locks and automation. Each unit keeps its own headset and local panel focus. The engine revision and parameter meanings have to survive transfer along with the numbers.

| Investigation | Decision it informs |
| --- | --- |
| [Percussion synthesis](percussion-synthesis-frontiers.md) | How to get more distinct articulations from a bounded render budget. |
| [Melodic synthesis](melodic-synthesis-frontiers.md) | Which oscillator can give bass, lead or vocal timbres a useful performance control across the keyboard. |
| [Shared patch format](shared-patch-format-frontiers.md) | How a parameter keeps its identity when its label, patch, firmware or instrument changes. |
| [Patch compilation](patch-compilation-frontiers.md) | Which work belongs in the build tools, at patch load, at note-on or inside the audio callback. |

## An inexpensive way to give a strike its own identity

Today `dv_init` increments a global voice age and uses it to seed noise. It is useful for stealing the oldest voice. The same snare can consequently start with a different excitation if a previous note took a different allocation path. For a new engine revision, give an occurrence a stable identity, derive its strike seed once at note-on and let a cheap voice-local generator produce the noise. Keep allocator age as a separate field. A ringing body retains its state on a re-strike. The new contact gets its own excitation. [Voice allocation](../../firmware/src/drum_core.c) · [Current membrane re-strike](../../firmware/src/dm_memb.c)

Salmon et al.’s Random123 family permits direct access to a random result by counter and key. I tested the established Philox2x32-10 variant because its round uses the high and low halves of one unsigned 32-bit multiplication. The FM-1’s compiler emits that operation directly. The algorithm is old enough to have independent, published reference vectors. Its relevance here is random access to a musical event at very small target code size. [Original paper, §4](https://www.thesalmons.org/john/random123/papers/random123sc11.pdf) · [Reference constants](https://github.com/DEShawResearch/random123/blob/v1.14.0/include/Random123/philox.h) · [Known-answer vectors](https://github.com/DEShawResearch/random123/blob/v1.14.0/tests/kat_vectors)

| Experiment | Observation |
| --- | --- |
| Host known-answer test | Both output words matched all three published ten-round vectors. |
| Reorder and revisit | For 64 occurrences, 32 excitation words per hit matched exactly when revisited in a different order with another stream interleaved. The probe tests the excitation in isolation. |
| Compiled for PI32v2 R3 at `-Oz` | `event_seed` was **42 bytes of function text** in the standalone object. The object contained no data table or external helper reference. The loop performs ten unsigned wide multiplies per call. Call-site code, stack use, integrated firmware size and device cycles remain to be measured. |

**Define the inputs before standardizing that result.** The probe uses a 32-bit occurrence, a 32-bit stream selector and a 32-bit project seed. For sequenced notes, assign occurrences from the score’s pattern, loop, step and ratchet semantics, including skipped probability steps. For live notes, record a stable ID with the take. Specify how the fields fit, their wrap behavior and distinct stream IDs for probability, timing and noise. A repeated packet for one ID must still be deduplicated by the scheduler. Truncating a generator result to one noise seed permits collisions. The event identity remains the scheduler’s identifier.

For comparison, a host can also publish the four-byte excitation seed with each accepted live note. That costs bandwidth and recorded-take bytes but gives an exact seed even when the generating policy changes. Locally deriving sequenced seeds avoids a message per drum hit. In either design, a cold join during a sustained note still needs a DSP checkpoint, deterministic preroll or a defined fade-in policy. Recreating the first random value cannot reconstruct an existing envelope or delay line.

### Reproduce the seed measurements

Run from the repository root with a POSIX host compiler and the bootstrapped target toolchain.

```sh
seed_dir=$(mktemp -d)
cc -std=c99 -O2 -Wall -Wextra -Werror -DFM1_SEED_HOST \
    docs/research/event_seed_probe.c -o "$seed_dir/check"
"$seed_dir/check"
seed_cc=build/wz-deps/jieli-linux-toolchains-20260730.1/pi32v2/bin/clang
"$seed_cc" -target pi32v2 -mcpu=r3 -Oz -std=c99 -ffunction-sections \
    -c docs/research/event_seed_probe.c -o "$seed_dir/seed.o"
readelf -sW "$seed_dir/seed.o"
```

## One gesture can be transmitted as a curve

For a sweep with a known shape, commit a target parameter, start and end values, curve type, and effective musical times. Both synths can evaluate it from the same score. A player-recorded freehand gesture can use bounded segments with more breakpoints where the motion changes direction. A lock remains an exact step override. The Web Audio Recommendation gives a clear reference for linear interpolation between scheduled endpoints and holding the final value. Define the FM-1 integer rounding, tempo-map behavior, curve revision, and tie-breaking order explicitly. [Web Audio automation](https://www.w3.org/TR/2021/REC-webaudio-20210617/#dom-audioparam-linearramptovalueattime)

For example, begin a bass brightness sweep at beat two and set a brighter override on the following hit. The held-step lock must apply at that hit, and the sweep must resume from the value dictated by its timeline. A reconnect halfway through should recover the current curve segment and its original start time. A receiver can then compute its present value immediately. The raw panel positions between the endpoints need no transfer for an authored linear ramp. If freehand recording is simplified, preserve note/lock boundaries and compare the replay against the original points before choosing a tolerance.

An engine may also smooth an individual coefficient for stability. Give that smoothing a fixed musical or sample-time definition. Existing ACID coefficients ramp inside the render block, and its glide has a fixed per-control-block update. Test the new shared control evaluator independently of packet batching, then run each versioned engine at its declared control interval. Audio comparisons need equal engine revision, initial DSP state and scheduled events, with local overload counted separately. [ACID coefficient updates](../../firmware/src/dm_acid.c) · [Replay and join contract](session-state-opportunities.md#determinism-and-audio)

# Sounds and private auditions

The Wi-Fi session build replaces the transient preset popup and long-EDIT
list with a dedicated screen. Classic keeps its original controls.

| Control | Action |
| --- | --- |
| PRESETS | Open Live on the first detent. The playing marker and highlighted candidate are independent. |
| PRESETS or K1 | Browse sounds. Live turns submit changes. Preview turns play one local dry hit. |
| K2 | Change banks. Live skips empty slots and unavailable ACID voices. |
| K3 | Restrict turns to the highlighted engine, or clear the filter. |
| K4 on a sampler | Browse samples alone. K2 changes collection and K1 changes slot. |
| Hold EDIT from a track | Open Preview without changing the shared patch. |
| EDIT in Live | Begin a private preview from the accepted sound. |
| OCT+ in Preview | Apply. A changed source requires confirmation. A conflicting grant returns to Preview. |
| OCT− in Preview or HOME | Leave. The latest accepted sound remains in the project. |
| SAVE on the host or solo | Enter USER management. Choose a slot with K1. SAVE stores and OCT− deletes. Repeat to confirm overwrites or deletions. |

PLAY remains available. A track key selects an owned track and closes the
view. The browser leaves the underlying page and focus in place. Sample-only
turns preserve the rest of the patch. The built-in PERC labels follow the
GM zone map in `tools/gen_samples.py`. Uploaded kits provide collection and
slot numbers without individual sample names.

## Privacy and capacity

The engine graph's existing scratch instrument plays a single dry voice
for up to half a second. A new audition stops the previous one. The
headphone tap adds the voice to a separate 32-frame stereo block after
USB capture. It follows MASTER including zero. The speaker, wired DAC,
USB stems, project and session never receive this block. Stopping a
preview discards its remaining voice. Effective headset latency still
includes audio already queued in the encoder or receiver.

Preview needs a headset media route. It declines or stops if the current
voice budget is full or reported CPU load reaches 166/256. A sample must
already be available locally. A project excerpt uses the same private
path while stopped. The dry hit omits track effects, LFOs and layers.

With CPU below 144/256 and room under the voice cap, a model switch
captures at most one block from the outgoing voice. A short filtered
fade overlaps the new attack, which retains its full gain. The existing
de-click tail covers high load, unavailable overlap capacity and other
voices. Only one overlap buffer exists. The model-specific fade is
experimental pending target timing and listening checks.

## Session integrity

The guest reads the host's current preset, edited flag, USER engine list
and selected USER record. The catalogue uses the session epoch, track
and a request serial. Older peers cannot return a valid catalogue.
The guest reports that both devices need updating and leaves the
host unchanged. The guarded TURN query (PRESET section) checks the patch
fingerprint and USER record. The host stages the stable preset key and
any USER data in a bounded Wi-Fi reply, waits for acknowledgement,
then schedules a shared musical event. Retries carry the same stage
serial. A changed assignment discards unaccepted work on the affected
track. The guest's own USER slots remain untouched.

## Reproduction

Run `python3 -B tests/wz_sound.py` with the [paired test](bulk.md)
prerequisites. It writes sample, live, preview and remote USER screens
under `build/sounds-*.ppm`. Run `python3 -B tests/wz_bulk.py` and
`python3 -B tests/wz_handover_test.py` for mixed versions, the WPA2
emulator, ownership races and playback. The project browser's own
PCM check is in `tests/wz_projects_audio.c`.

In the two-role simulation, reading the first catalogue took 17.41 ms.
A guest USER selection with the first stage and its first acknowledgement
deliberately dropped took 137.09 ms. A subsequent burst settled on the
last choice in 90.67 ms. A host turn took about 46 ms. The checks cover
different USER banks, a partner change between preview and Apply,
unchanged local bank and source mix, MASTER zero, CPU and voice limits,
two independent SBC sinks and an explicit stop on exit.

The transition replay switches from a drum, a sustained ACID note and a
sample to a snare 256 times each with and without capacity. All 1536
new attacks remained active. The first sample boundary changed by 4725
PCM units in either mode. The maximum in-block edge stayed at 4725 for
the sustained and sampled cases. The drum case rose from 5013 to 5361
with overlap. These measurements do not establish a reduction in
audible clicks. The script reports host process CPU mean and worst
nanoseconds per switch for each run. Hardware deadlines, RF behavior,
headset isolation and listening quality still require physical checks.

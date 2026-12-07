# Wanderzirkus 1.0 · Stage 1 delivery plan

The goal is to play one existing Hortator set on two FM-1s with the freedom to edit, listen and save from either panel. An interruption on one instrument should leave the other playing. This plan expands the [two-stage roadmap](WZ-ROADMAP.md). The controls in the [WZ26 guide](../WANDERZIRKUS.md) remain current until a new release ships.

## Order of work

| Priority | Deliverable | Evidence before moving on |
| --- | --- | --- |
| Foundation | Recover the cloud Wi-Fi snapshot, tests, build instructions, emulator and research. Reproduce WZ26 and WZ26-WIFI from identified revisions. | Two clean builds, linked memory maps, loader checks, a restorable backup and a repeatable paired test set. Record the BLE baseline before changing the protocol. |
| P0 | One shared project, direct Wi-Fi sessions and reliable local audio. | Both role orders pass the state, outage, save and listening checks below. Keep the BLE release usable during qualification. |
| P1 | Redesign Session, Bluetooth and Audio Output. Add a dedicated sound browser and compact peer tempo feedback. Improve input, screen and LED timing. Reclaim memory. | Both players can browse, pair, diagnose and reconnect from the panel while playing. Record actual frame times, audio deadlines and memory use. |
| P2 | Extend sound design, performance controls, visual feedback, testing tools and release automation. | Compare old projects and new sounds. Repeat the paired workload with every new feature enabled. |

Build the measurement tools alongside the first change. Use the emulator for repeatable panel and audio tests. Keep physical radio timing, headset listening and LCD measurements in the hardware checklist.

## One project on two instruments

WZ26 already synchronizes projects, live edits, saves and transport. Stage 1 makes their rules consistent across the whole instrument. The same musical change must survive a live edit, a save and reload, and a guest joining later.

| State | Who owns it | On join or reload |
| --- | --- | --- |
| Project | Both panels edit. The host orders accepted changes. | Restore all eight tracks, patch values, sample identities, patterns, variations, song rows, locks, motion, tempo, mix and effects. Map sample content to available local storage safely. |
| Running performance | Host supplies a timed position. Both units render locally. | Restore run identity, play state, musical time, row and repeat, per-track phase, random state and any pending timed changes. A saved project opens stopped. |
| Session | The host publishes the layout and valid track assignments. Each player remembers the partner and local role. | Recheck identity and ownership before accepting input. Show the partner's active track as a hint. Never move the local cursor. |
| Personal settings | Each FM-1 | Keep page, selection, preview, personal project, headphone bond, volume, output route, calibration and USB preferences local. |
| Time Sync | Shared tempo, clock and play/stop only | Keep both projects independent. A clock connection alone must never import a project. |

### Edit, commit and hear

1. Give the project a revision and each playback run an identity. Identify a musical target by stable track, pattern, step, engine and parameter IDs as applicable. Local preset numbers and physical sample slots can differ between players.
2. Distinguish a track patch edit, a lock on step 9 and a recorded sweep of the same parameter. Make private preview reversible. Only committing a preview changes the shared sound. A partner's incoming edit must survive cancellation of a local preview.
3. Assign each request an identity. The host checks ownership and the affected revision, orders changes and returns the accepted value, revision and effective musical time. Apply a change once even if its acknowledgement is lost. Both players control tempo and transport. Express Play and Stop explicitly so a retry cannot invert the state.
4. Accept independent edits together. For conflicting edits to one target, show which value was accepted and refresh the stale panel. Reject delayed edits from an earlier run, project or Split assignment. Coalesce intermediate knob values only when doing so preserves recorded motion, final values and event order.
5. Use the same rules for panel, MIDI and editor changes to shared music. Document any routing exceptions. When an edit cannot reach both engines in time, make the reschedule or rejection visible and reconcile the resulting state.

### Join, disconnect and save

- Send a consistent project revision, validate missing assets and replay accepted changes since that revision. Recheck the latest revision before entering. If the change history has expired, request a fresh copy. Prioritize clock, transport and edits above bulk transfer. Pause or throttle bulk work under audio pressure.
- Recover a running guest silently on the first available four-beat bar after the project, clock and playback position agree. A stopped host stays stopped. Keep host playback uninterrupted. Test a host stop, tempo change, cue and Split swap during transfer. Define what a late join can reconstruct for sustained voices, held pads and effect tails, and never replay an old live hit as a new one.
- Distinguish transient loss, deliberate Leave and Forget. Preserve the guest's own working copy. Never silently merge offline edits, replace a dirty project or accept a different host. Show the reason and a recovery action when storage is full, a sample is missing or the peer is incompatible.
- Save a complete accepted revision from either panel to A–D on either unit. Show the destination, slot and overwrite confirmation. Keep automatic recovery separate. Reopen on a unit with different personal banks and check musical equivalence. Exercise lost replies, partial writes, near-full storage and rollback. Preserve WZ26's safe stopped-write behaviour until live writes pass timing and power-loss tests.

**Regression fixture.** One player changes snare decay while the other edits a bass pattern. Lock a single hit, record a sweep, audition and cancel a preset, drop the link during a variation change, then return. Compare the accepted project, sample content, row, step counters, probability sequence and the next rendered events. Save in both directions and cold-reload. Repeat with deliberately conflicting edits and both role orders.

## Audio and connectivity

Read the [audio research and experiments](WZ-AUDIO-RESEARCH.md) before choosing buffer sizes or retry policies.

- Use direct WPA2 Host / Join for session traffic and Bluetooth Classic for each local headset. Test coexistence under transfers and sustained knob activity. Keep session recovery independent of headset retries.
- Measure DMA service, mixing, SBC encoding, queue occupancy, packet progress and radio waits separately. Compare fixed buffering with bounded adaptation. Report added latency as well as lost frames. Keep scanning and display work out of audio deadlines.
- Track headset connection, media state, transmitted audio and listener confirmation separately. Detect stalled progress with a known active source. Silence in a pattern is valid. Try bounded media recovery before full reconnect. Keep pairing intact and give the player a clear way to cancel.
- Test per-headset compatibility settings against reproducible failures. Remember measured monitor compensation by headset identity. Never restore a high remote volume automatically. Fade route changes and preserve Digital Only through every failure. Recheck echo capacity when compensation uses delay memory.

## Panel, sound and performance

Open the [sound browser](WZ-PANEL-FLOWS.md#sound-browser) from the first PRESETS turn on either device. Show surrounding sounds, bank, active track and the difference between the playing and highlighted sounds. Keep private preview explicit. Give [peer tempo changes](WZ-PANEL-FLOWS.md#peer-tempo-feedback) a small window next to BPM so a partner's tempo sweep never interrupts browsing. Keep the large tempo display for local changes.

The [panel flow specification](WZ-PANEL-FLOWS.md) covers discovery, pairing, errors and recovery. Keep track colours consistent across panels. Distinguish partner activity, local focus, pending edits and locks with shapes as well as colour. Use the WZ glyph at small sizes and the seal where it remains readable. Synchronize LEDs and playheads to musical time. Skip decorative frames before delaying an input or audio block.

Preserve sampler, slicer and current kits. Qualify LAYER and its presets first. Audition velocity-sensitive attacks, richer modulation, per-track filtering or EQ, saturation, dynamics and quicker performance gestures with level-matched comparisons. Use neutral defaults for old projects. Test preview responsiveness while the other musician keeps editing. Independent delay and reverb engines per track belong to Stage 2.

Profile fixed-point DSP, table and asset compression, incremental drawing, link-time optimization and shared scratch space. Document buffer ownership and prove lifetimes do not overlap across interrupts, transfers and saves. Compare flash, static RAM, pool, stack margin and worst render time for every candidate. Verify factory sample bytes and update safety on every release.

## Measurement targets

These are engineering goals to validate on hardware. Publish failures and measured limits alongside successes. Use the same project, tempo and routing on both builds. Keep an idle reference and a busy eight-track set with effects, moving scopes and two active headsets.

| Goal | How to measure |
| --- | --- |
| Typical live edit under 20 ms | Measure median from physical input to peer acceptance for unscheduled edits, separately by direction. Also log audible application time, p95, worst case, misses and deliberate quantization. |
| Playback skew under 2 ms | Compare corresponding transients captured on a common timebase from both local outputs with calibration off. Track drift across the run. Measure headset delay separately. |
| Warm rejoin under 1 s before bar wait | Time from restored session connectivity to validated project, clock and position with cached assets. Report discovery, association, wait for downbeat and first audible hit separately. |
| Initial transfer under 2 s with all assets present | Time the first project request through verified project readiness. Report project size, retries and sample transfer time separately. |
| 60 visible updates/s on active views | Measure displayed frames, long frames, knob-to-screen response and LED alignment on both players. A static view should avoid redundant draws. |
| Zero audible dropouts in a 30-minute stress run | Listen on both headsets, including while walking, turning and transferring edits. Record source activity, queue gaps, late blocks, forced reconnects and listener reports. Count planned outage tests separately. |

Swap roles independently of headsets. Include the WH-1000XM5 and Pixel Buds Pro, one headset, no headsets, speaker, wired and USB paths. Compare the same fixture on BLE and Wi-Fi. Keep logs and backups private. Publish reproducible test conditions and aggregate results in the release notes.

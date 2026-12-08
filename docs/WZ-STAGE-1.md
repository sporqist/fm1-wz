# Wanderzirkus 1.0 · Stage 1 delivery plan

The goal is to play one existing Hortator set on two FM-1s with the freedom to edit, listen and save from either panel. An interruption on one instrument should leave the other playing. This plan expands the [roadmap](WZ-ROADMAP.md) and uses the [Stage 0 engineering results](WZ-STAGE-0.md#handoff-to-stage-1). The controls in the [WZ26 guide](../WANDERZIRKUS.md) remain current until a new release ships.

## Order of work

| Priority | Deliverable | Evidence before moving on |
| --- | --- | --- |
| Entry | Reproduce the selected Stage 0 configuration and retain WZ26 as a fallback. | Compare package identity, memory limits, regression results and paired baseline with the recorded handoff. |
| P0 | One shared project, direct Wi-Fi sessions and reliable local audio. | Both role orders pass the state, outage, save and listening checks below. Keep the BLE release usable during qualification. |
| P1 | Redesign Session, Bluetooth and Audio Output. Add a dedicated sound browser and compact peer tempo feedback. Improve input, screen and LED timing. Reclaim memory. | Both players can browse, pair, diagnose and reconnect from the panel while playing. Record actual frame times, audio deadlines and memory use. |
| P1 | Add the session overview, single-track handover, mixer, project browser and recovery. | Both panels agree on ownership, project and levels. Cold boots preserve personal settings and recover the last valid work. |
| P2 | Qualify sound transitions, display preferences, visual feedback and release automation. Implement Wi-Fi installation if the Stage 0 storage and recovery investigation supports it. | Compare old projects and new sounds. Repeat the paired workload and interrupt updates in controlled tests. |

Extend the Stage 0 measurement tools alongside each feature. Use the emulator for repeatable panel and audio tests. Keep physical radio timing, headset listening and LCD measurements in the hardware checklist.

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

### Partner presence and track handover

Send lightweight, expiring hints for the partner's active track and parameter. Coalesce them behind musical traffic. Presence never locks a parameter, changes the sound or enters a save. A stale indicator clears on timeout.

In Split, start with four tracks each. Either player can offer a track they own or request one from the other player. The other player must accept. The host publishes one new ownership revision with an effective time. Allow a 5+3 split without changing the other seven tracks. Keep the original group layout available for **Return track**. A temporary handover lasts until returned, the layout changes or the session ends. Shared retains access for both players.

Keep the current owner until agreement. Resolve already accepted edits in order, then reject stale ownership requests and duplicate transfers. Cancel pending offers on loss or timeout. On rejoin fetch the host's current assignment before enabling edits. Test a lost acceptance, simultaneous requests, a late knob turn, an owner browsing presets and a peer leaving midway. Neither timing nor audio should change just because ownership changed.

**Regression fixture.** One player changes snare decay while the other edits a bass pattern. Lock a single hit, record a sweep, audition and cancel a preset, drop the link during a variation change, then return. Compare the accepted project, sample content, row, step counters, probability sequence and the next rendered events. Save in both directions and cold-reload. Repeat with deliberately conflicting edits and both role orders.

### Unexpected shutdown and local resume

Extend the existing stopped host recovery copy to cover solo work and unexpected power loss. Keep named slots and the guest's personal project intact. Track dirty revisions, coalesce writes, verify a new checkpoint before retiring the previous one and measure flash wear. Investigate a bounded edit journal for changes made during playback. If flash writes disrupt audio, retain safe write points and report how much work can be lost. Do not promise recovery of an edit still held only in RAM.

After an interrupted write, select the newest complete verified revision automatically. Offer **Resume recovered project** with its saved position and **Keep named version** without overwriting either. A returning guest must still follow the current host. Never start standalone playback on boot. Test power loss throughout checkpoint rotation, a full store, corrupt records, a guest takeover of one track and a subsequent cold rejoin. Restore only valid local navigation after resolving the project.

## Audio and connectivity

Read the [audio research and experiments](WZ-AUDIO-RESEARCH.md) before choosing buffer sizes or retry policies.

- Use direct WPA2 Host / Join for session traffic and Bluetooth Classic for each local headset. Test coexistence under transfers and sustained knob activity. Keep session recovery independent of headset retries.
- Measure DMA service, mixing, SBC encoding, queue occupancy, packet progress and radio waits separately. Compare fixed buffering with bounded adaptation. Report added latency as well as lost frames. Keep scanning and display work out of audio deadlines.
- Track headset connection, media state, transmitted audio and listener confirmation separately. Detect stalled progress with a known active source. Silence in a pattern is valid. Try bounded media recovery before full reconnect. Keep pairing intact and give the player a clear way to cancel.
- Test per-headset compatibility settings against reproducible failures. Remember measured monitor compensation by headset identity. Never restore a high remote volume automatically. Fade route changes and preserve Digital Only through every failure. Recheck echo capacity when compensation uses delay memory.

## Panel, sound and performance

Open the [sound browser](WZ-PANEL-FLOWS.md#sound-browser) from the first PRESETS turn on either device. Show surrounding sounds, bank, active track and the difference between the playing and highlighted sounds. Keep private preview explicit. Give [peer tempo changes](WZ-PANEL-FLOWS.md#peer-tempo-feedback) a small window next to BPM so a partner's tempo sweep never interrupts browsing. Keep the large tempo display for local changes.

The [panel flow specification](WZ-PANEL-FLOWS.md) covers discovery, pairing, errors and recovery. Keep track colours consistent across panels. Distinguish partner activity, local focus, pending edits and locks with shapes as well as colour. Use the WZ glyph at small sizes and the seal where it remains readable. Synchronize LEDs and playheads to musical time. Skip decorative frames before delaying an input or audio block.

Keep the sampler, slicer and current kits as features. Their implementation and exact sound may change, for example a smaller delay line or a slicer that replays saved voice state instead of a recording. Projects must open without data loss but need not render identically (owner decision, 8 December 2026). Qualify LAYER and its presets first. Keep the previously planned sound-engine experiments separate from the new panel work. Independent delay and reverb engines per track belong to Stage 2.

### Musical improvements (approved 7 December 2026)

The following were approved for Stage 1 but are not yet scheduled. When unused, each should leave renders unchanged so regressions stay visible. Each has to fit the measured flash, RAM and worst-block budget of both editions. Prove that on the busy eight-track set before shipping. They wait for the [memory reclamation](#memory-reclamation) below. If a change still does not fit, record it as deferred rather than removing another feature.

- **Velocity response.** Give each engine a deliberate velocity-to-level and velocity-to-timbre curve. Compare ghost notes to accents on the same pattern. Old projects keep their current response unless the player opts in.
- **More expressive modulation.** Widen motion and LFO destinations where the engine already exposes the parameter. Keep recorded sweeps and step locks identical through the multiplayer model.
- **Per-track filter or EQ.** Measure a fixed-point tilt or shelf against the existing filters for cost per block. Use it only where it fits the worst-case audio deadline with two headsets.
- **Saturation and dynamics.** Improve per-track drive and the master dynamics on top of the existing peak limiter. Keep the Classic render bit-exact when disabled.
- **Immediate performance controls.** Shorten the path to the most-used live controls without adding modes. The workflow list (undo, snapshots, macros, quantized changes) was declined. Do not reintroduce it here.

### Visual language

Bring in the Wanderzirkus look without a Stage 2 redesign:
- neon track identities that are consistent on both panels and in the Neon palette
- animated meters and scopes that stay within the partial-redraw budget
- LEDs and animations synchronized to musical time
- contextual branding: the WZ glyph at small sizes, and the large logo as a dark, light or colour accent behind suitable screens

Every animation respects the animation-intensity setting. A decorative frame never delays input or audio.

- **Master protection.** [WZ26 already links the stereo channels through a peak limiter before soft clipping](../firmware/src/fx.c). Check transient overshoot, release, pumping and stereo image with full kits. Meter gain reduction and actual overload separately. Test overdriven tracks, summed peaks and clean material. Do not count intentional distortion or every limiter action as clipping.
- **Sound changes.** Compare short, bounded crossfades against the current transition on sustained notes, drums and sampler patches. Preserve the new attack and the shared switch time. Limit overlapping voices under rapid browsing. When CPU or voices run short, use a brief de-click ramp without a second full voice. Neither side may miss a sequencer event. Compare worst block time, unwanted transients and audible gaps.
- **Monitoring.** Add a guided latency assistant and battery indication for headsets that provide a reliable report. Check the pinned SDK and test both headset models. Hide unsupported or stale readings. Never estimate battery from signal strength.

Profile fixed-point DSP, table and asset compression, incremental drawing, link-time optimization and shared scratch space. Document buffer ownership and prove lifetimes do not overlap across interrupts, transfers and saves. Compare flash, static RAM, pool, stack margin and worst render time for every candidate. Verify factory sample bytes and update safety on every release.

### Memory reclamation

Both editions are full. At `2aa2996`, with the vendor compiler, the headroom after stack and buffer reserves is:

| Region | Size | Wi-Fi WZ1.0-RC1 | Classic WZ26 |
| --- | ---: | ---: | ---: |
| Application flash | 581,564 B | 468 B | 2,336 B |
| Static RAM | 98,304 B | 2,760 B | 948 B |
| Buffer pool | 344,064 B | 3,384 B | 196 B |
| RAM code | 24,576 B | 132 B | 132 B |
| No-init | 15,696 B | 32 B | 32 B |

Flash binds the Wi-Fi edition and the pool binds Classic. The 1 MiB chip has no free sector, so space can only come from inside the application. Add no Wi-Fi feature larger than a fix until flash is reclaimed. Measure each lever in both editions and count only what survives packaging:

- **Open compiler** (Stage 0 C1). Now the release build. It saves 7,312 B of flash on WZ26 and 7,396 B on Wi-Fi (the figures in the table above are the JieLi build). It leaves 20 B of RAM code, so check that region as well (`tools/wz_regions.py`).
- **Vendor libraries** (Stage 0 V-series). The JieLi block takes 130,765 B of the Wi-Fi image and pulls in TWS, LE Audio, HFP, HID, iAP, OBEX, PAN and ANCS code. Trim what is unused, and compare against a relink with the open Bluetooth stack. In Wi-Fi builds, also check the 19,456 B Bluetooth heap and 2,104 B BR/EDR profile pool.
- **Raw 802.11 session link.** Replace WPA2 and IP between the two instruments with encrypted frames keyed by guided pairing. The dropped layers measure 11,096 B; the new hello, encryption and discovery code are expected to cost 3–4 KB. Keep IP as a build option for Ableton Link.
- **Delay line.** Store the master delay at half rate, as PING-PONG already does. That halves its 128 KiB pool buffer with the same 1.49 s maximum. Optionally store 8-bit companded samples for a further halving, if CPU and listening tests allow. Keep the headphone alignment FIFO that borrows half the line.
- **Double-precision soft-float.** 2,578 B is linked for a few `double` uses. Find and replace them with fixed point.

Implementations and exact sound may change; features may not be silently removed (owner decision, 8 December 2026).

**After the 8 December merges** (`c35cf7a`, vendor compiler): the raw link freed 8,848 bytes and the trim 1,112 bytes in the Wi-Fi app, which now has 10,428 bytes free. Classic has 3,452 bytes of flash, 1,124 bytes of static RAM and 196 bytes of pool. The trim saved little because LTO had already dropped most unused vendor code. Replacing the stacks measured 78,076 bytes and moves to Stage 2. Under the feature freeze, this headroom is reserved for hardware fixes.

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

## Wi-Fi firmware updates

**Goal.** With playback stopped, let a player send a release from a phone or computer over a direct local Wi-Fi connection, review the device name and version on the FM-1, confirm installation and see the verified result after restart. A router and internet connection should be unnecessary once the release is downloaded. Update one unit at a time. Show compatibility before updating a pair and explain how to update the second unit if session protocols differ.

**First prove the write path.** The [current installer](../tools/fm1_install.py) serves package reads over USB-MIDI both to the running app and to a separate loader. The app's Wi-Fi connection cannot be assumed to survive that handoff. [Jieli's update guide](https://doc.zh-jieli.com/AC79/zh-cn/master/module_example/system/update.html) describes SDK-specific storage and loader arrangements. Verify the FM-1's actual flash map, boot support, pinned SDK and package format before choosing one. Application headroom alone proves nothing about staging capacity.

1. Map protected boot, firmware, settings, project, recovery and sample regions on a fully populated device. Prove space for a complete verified candidate and a recoverable installation path. Compare an inactive image bank with a protected staging area and resumable loader. Never borrow a user's supposedly empty slot. Retain the existing USB installer, boot checks and [rescue path](RECOVERY.md).
2. Use an explicit, time-limited update mode with local authorization. Verify a signed release manifest against a trusted key on the device, including model, image size, version, compatibility and content hash. Reject incomplete, tampered, wrong-target and unauthorized downgrade packages. Authenticate the image again before activation. Keep credentials and signing keys out of the repository.
3. Check power, saved work, transfer integrity and available space before starting. Allow cancellation during transfer. Once writing starts, show progress and recovery instructions. Require a healthy first boot and version check. Prove rollback or resumable recovery before enabling wireless installation.
4. Exercise disconnects, low power, bad signatures, duplicate chunks, interrupted erase or write, failed boot and incompatible peers in simulation before controlled hardware tests. Verify that a known-good system can boot or recover and all user data remains intact. Compare project and sample hashes before and after.

If a recoverable wireless write cannot fit, keep USB installation available and document the blocker. A Wi-Fi upload followed by a required USB flash does not meet the OTA goal.

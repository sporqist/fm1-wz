# FM-1 WZ roadmap

**Stage 0** makes the firmware reproducible and evaluates open alternatives to the vendor stack. **Wanderzirkus 1.0** finishes the eight-track Hortator edition, including the complete multiplayer state model. **Wanderzirkus 2.0** builds a synthesis-only instrument on that foundation. WZ26 remains the public firmware baseline.

See the [Stage 1 delivery plan](WZ-STAGE-1.md), [panel and pairing flows](WZ-PANEL-FLOWS.md) and [audio architecture research](WZ-AUDIO-RESEARCH.md). These describe planned work. The [WZ26 guide](../WANDERZIRKUS.md) describes the controls available today.

## Starting point • 7 December 2026

| Work | Evidence | What remains open |
| --- | --- | --- |
| [WZ26](https://github.com/sporqist/fm1-wz/commit/14d2468) on [Hortator](https://github.com/DeadActive/Hortator/commit/44c9ad4) | Packaged locally. Paired simulations cover next-bar re-entry in both role orders, including damaged transfers and a stop during catch-up. | The last confirmed physical pair ran WZ23. Establish a WZ26 hardware baseline for comparison. |
| WZ26-WIFI | [Recovered and reproduced](experiments/cloud.md) with panel pairing, independent headphone encoders, recovery, save tests and the LAYER percussion voice. | Measure radio coexistence on two units. |
| Firmware Room | The cloud emulator ran five firmware packages with LCD and audio. | Preserve the emulator and its build instructions. A single virtual panel cannot demonstrate two radios working together. |
| Design studies | Six visual directions, 36 browser screens, playable snare and bass experiments, and research on patches and DSP. | Measure redraw and synthesis costs on the FM-1 before selecting a design. |

Both instrument releases keep the same basic promise. Two musicians can browse independently, play together, save from either panel and recover a session. Each unit renders its own 44.1 kHz stereo mix. Only the project and timed musical decisions travel between units. Headphones, output routing, monitor delay, audition and navigation stay local.

## Stage 0 · Engineering foundation

Follow the [Stage 0 plan and experiment register](WZ-STAGE-0.md) before changing the instrument. Preserve the WZ26 vendor build, recover WZ26-WIFI and Firmware Room, and establish repeatable builds, automated comparisons and paired hardware measurements.

**Reduce vendor dependencies as an explicit objective.** Move the release build to the open pi32v2 LLVM toolchain on native Windows and Linux. Replace vendor libraries with measured open equivalents wherever they hold up: radio stacks, crypto, SBC, compiler runtime and BSP. Keep the vendor build as the reference until each replacement passes the physical pair. Evaluate the open pi32v2 LLVM compiler, newer SDK, independent Bluetooth and Wi-Fi stacks, radio scheduling, packed RAM, alternative flash layouts and OTA feasibility. Run the optimization, tooling and Ableton Link experiments in the register. Record what each change costs and what it improves. Carry proven choices into Stage 1 with a documented fallback for each unresolved risk.

## Stage 1 · Take Hortator as far as it can go

**Feature freeze (8 December 2026).** WZ 1.0-RC1 is feature-complete. The remaining Stage 1 work is the two hardware rounds, one instrument and then the pair, and fixes for what they find. RC1 stays the playable version until the Stage 2 firmware passes the same tests. The memory-reclamation items below apply only where a hardware fix needs room.

**The test is an existing set.** Open an eight-track project with user samples, variations, probability steps, motion and a looping song. Play it together over direct Wi-Fi with a headset on each player. Walk away, reconnect on the next available bar and save the performance from either panel. Reopen it on the other instrument.

### 1. Start from the qualified build

Use the [Stage 0 handoff](WZ-STAGE-0.md#handoff-to-stage-1) to select the release toolchain, memory map and radio implementation. Keep the reproducible WZ26 build available while qualifying player-facing changes.

### 2. Establish one shared musical state

Stage 1 owns the [multiplayer rules](WZ-STAGE-1.md#one-project-on-two-instruments) for saves, editing, recovery and joining a running set. The host orders accepted changes and assigns musical time. Define stable identities for tracks, sounds, samples, steps, locks, motion and song rows. Both engines must converge on the same revision and position, including probability decisions. Preserve Hortator projects through compatible readers and writers. Keep private auditions and panel navigation local. In Time Sync only clock and transport are shared.

### 3. Change the link while keeping the instrument familiar

Use a private WPA2 network created by the host. Join directly without a router, phone or internet connection. Pair new partners with the [guided flow](WZ-PANEL-FLOWS.md): both players approve the same six-digit number, and remembered partners rejoin without a prompt. Avoid the earlier build with a credential baked into the image. Keep Bluetooth Classic for local headphones. Retain the BLE edition as a separate fallback during qualification. Both players use the same session transport.

Keep eight tracks, Split 4+4, Shared, Time Sync, independent menus, guest sound browsing, tempo and transport from either panel, local rendering and next-bar recovery. Keep factory and user samples, the slicer, performance effects, USB audio, editor, backups, slots A–D and automatic recovery. Sound compatibility is no longer required (owner decision, 8 December 2026): effects and voices may be reimplemented or change character when that frees memory or improves the instrument. Older projects must still open without data loss, but need not sound identical. Removing a feature outright remains the owner's decision. Check older projects in both directions using copies. Validate the new LAYER voice and its three presets separately, including how an older unit handles an unknown model.

Separate **Session**, **Bluetooth** and **Audio Output** in the device menu. Give discovery, device selection, progress, failure and listening checks dedicated screens. Keep Host and Join independent of headset pairing. Show partner activity on the track grid without moving the other player's cursor.

### 4. Spend the extra capacity on responsiveness

| Remaining after reserves, `2aa2996` | WZ26 | WZ1.0-RC1 (Wi-Fi) |
| --- | ---: | ---: |
| Application flash | 2,336 B | 468 B |
| Static RAM | 948 B | 2,760 B |
| Buffer pool | 196 B | 3,384 B |

The Wi-Fi panels, sessions and guided pairing used up the extra flash the cloud build had. Both editions need reclaimed memory before the restored sound items can land. The levers are the open compiler, a smaller vendor stack, a raw 802.11 session link and a half-rate delay line. The [Stage 1 plan](WZ-STAGE-1.md#memory-reclamation) lists them with measured sizes. Track flash, static RAM and pool separately. Extra flash cannot hold a live delay line.

1. Bound radio waits and prioritize clock, transport, hits and edits over bulk transfers. Measure the longest wait during a save or join. Keep audio service and knob scanning responsive.
2. Pack ordinary project replies and check the decoded bytes. The cloud arrangement probe reduced 293 replies to 24 and 4,631 application bytes to 2,821. That is a fixture result. Measure elapsed join time separately with missing samples and packet loss.
3. Recheck the Stage 0 optimization results on the complete instrument. The cloud Wi-Fi link-time optimization experiment saved 1,664 bytes of flash and 32 bytes of static RAM in an isolated relink. Count those savings only after packaging and device checks.
4. Profile TRACKS, the scope, menu scrolling, LEDs, encoder response and worst audio blocks on both roles. Aim for 60 visible updates per second on active views. Measure actual display updates and long frames separately from main-loop iterations. Preserve partial redraws and give audio deadlines priority.

### 5. Finish the instrument

Add an eight-track session overview, partner presence and single-track handover alongside a full-screen mixer. Make subdivisions, bar position and the source of each edit clear. Give each player local display settings, a remembered workspace and a readable device name. Add a project browser with preview and recovery after unexpected shutdown. See the [panel designs](WZ-PANEL-FLOWS.md#playing-together).

Improve audio scheduling, stream recovery, volume feedback, headphone battery reporting where supported, guided latency calibration and sound transitions. Verify the existing master limiter and show clipping separately from gain reduction. Preserve existing kit sounds. Benchmark each addition against the full paired workload.

Plan [Wi-Fi firmware updates](WZ-STAGE-1.md#wi-fi-firmware-updates) as a separate Stage 1 milestone. A working wireless session proves connectivity. A safe installer also needs authenticated packages, a viable flash layout and an interruption-tested recovery path.

### 6. Decide whether Wi-Fi is ready to ship

Run the same project on WZ26 and the Wi-Fi candidate. Swap host and guest, then swap headsets separately. Compare no headset, one headset and two. Test at the desk and while walking or turning. Record build IDs, project, tempo, roles, routing and duration for every result.

| Exercise | Evidence to keep |
| --- | --- |
| Cold pairing, declined or mismatched number, either boot order, link loss and deliberate leave | Correct peer only, no unwanted reconnect after Leave, no host restart, guest silent until aligned, stopped host stays stopped. |
| Simultaneous notes, knob bursts, pattern changes, tempo and live saves | Median, 95th percentile and worst edit latency, lost edits, clock drift, time to audible rejoin and matching step and probability state across all tracks. |
| Both headsets, speaker, wired and USB monitoring | Listen on both headsets. Log silent starts, dropouts, late audio blocks and reconnects. Verify Digital Only remains silent on analogue outputs after link loss. Check monitor alignment independently of sequencer sync. |
| Full kit, busy effects, scope and rapid navigation | Worst audio load, voice shedding, visible frame times, dropped LED updates and knob-to-screen delay for each role. |
| Save from either unit to either destination, interrupted writes, recovery and rollback | Reload the same music, preserve unrelated slots and samples, and verify a backup restore. Copy recovery takes to a named slot before downgrading. |

**Stage 1 is complete** when the release is reproducible, the physical pair passes the musical and data checks, and measured tradeoffs against BLE are published. Keep a known-good installer and recovery procedure available. If Wi-Fi degrades headphone playback or clock stability, keep it experimental while addressing the regression.

## Stage 2 · Build the Wanderzirkus instrument

**Approved 8 December 2026.** Stage 2 is a new firmware, developed in a separate repository on a slim open platform: felucca-bsp for the chip, the open Bluetooth and Wi-Fi stacks from fm1-base, its own platform layer and the open pi32v2 LLVM toolchain. It links no vendor radio libraries. A host relink of the Wi-Fi edition on the open stacks measured 78,076 bytes less flash and 43,280 bytes less pool ([vendor libraries](experiments/vendor-libs.md)). It evaluates m-bootloader with a new flash layout, so that a second image can make wireless updates recoverable. The guided pairing and raw 802.11 link designs from Stage 1 carry over. Carry forward the verified transport, timing, audio drivers, output controls, recovery, emulator and tests. Give the new instrument a distinct project version and release line. Keep the Stage 1 player available for sample-based sets. Import compatible material into a new copy and identify unsupported sounds or effects before saving. Never silently substitute a synth for a sample.

### Musical design

- **Any synth on any track.** Aim for eight interchangeable tracks with four per player in Split. Let several tracks run different patches of the same engine. Measure the full eight-track mix with independent effects, Wi-Fi and two headsets before considering a four-track limit.
- **Synthesis only.** Generate attacks, bodies, noise and pitched voices in real time. Drop sample playback and the recording slicer. Keep rhythmic retriggering through Repeat Step. Rebuild STUT from the synthesis itself: save the voice state at an open step and restore it at each repeat. Deterministic voices then replay the step without the 8 KiB recording per track. GATE needs no buffer. The slicer's 64 KiB buffer also holds the PERFORM capture effects (REPEAT, REVERSE, TAPE STOP, FREEZE, OCT UP/DN), which need real audio of the master mix. Give them a smaller dedicated buffer or share the delay line. Count the memory as free only after that.
- **Independent effects.** A bass and a snare must be able to use different delay times, feedback and reverb decays. Existing sends into a shared processor cannot do that alone. Evaluate a note-echo mode: the sequencer replays a track's notes at the echo time, quieter and darker each time. It needs no tail memory and stays identical on both instruments, but costs a voice per audible echo and cannot echo a filter sweep as it was played. Keep a buffered delay for that. Compare processing costs and tail memory with several simultaneous voices.
- **Extend the Stage 1 project model.** Register new synth engines, parameter units, voice behaviour and independent effect settings in the existing multiplayer model. Specify how each new engine reconstructs held notes and tails. Keep the same ordering, save and rejoin rules.
- **Every musical parameter leaves a visible trace.** Cover the number and turn the knob. The player should see what changed. Step locks, automation and partner edits must drive the same drawing. Keep the playhead, track ownership and pending edits readable throughout.

### First playable duet

One musician plays a snare from ghost notes to accents. A second strike excites a head that is still ringing. The other musician holds a bass note, records a filter sweep and overrides one step. Give each sound a different echo. Exchange roles, reconnect mid-song, save on either unit and reopen. Listen for the same musical decisions and check that the display explains them.

Use the browser studies to test distinct jobs. Try Tidal Glass for overlapping strikes, Undertow for the history of a bass sweep, Neon Midway for the downbeat and Raster Fold for locks. Compare Circuit Orchid, Flux Well and Moth Atlas on the real panel before settling on an identity. Measure frame cost alongside sound quality. A visual experiment can inform a screen without committing the whole instrument to one theme.

**Decisions to defer to measurements** include the final track count, independent effect algorithms, patch encoding, capture effects and visual style. The Wi-Fi transport, project safety and two-player workflow should already be proven by the time these choices shape a release.

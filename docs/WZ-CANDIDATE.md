# Wanderzirkus 1.0 RC1 · Player guide

**Test build.** Use the same verified installer on both FM-1s. The [build procedure](experiments/report.md) produces a local USB installer. Physical qualification is still open. Keep separate, verified backups of each instrument, including your pre-upgrade projects, samples and personal settings. Keep the [original installer and USB rescue procedure](experiments/cloud.md) available. Before upgrading, save any needed recovery copy to a named slot using the current firmware. An [older sampler lock](experiments/sample-dependencies.md) can reference a bank omitted from its recorded checksum, in which case RC1 will reject that recovery copy. Older firmware cannot play LAYER projects correctly. [Wireless installation remains disabled](experiments/ota.md).

| Session | Live sound browser | Eight-track mixer |
| --- | --- | --- |
| ![Session menu with Host highlighted and a 4+4 layout](experiments/panel/session.png) | ![Track 1 sound list with Hardsnap playing](experiments/panel/sounds.png) | ![Eight track levels with track 1 selected and stereo master meters](experiments/panel/mixer.png) |

These are [emulator captures](experiments/emulator.md) of the packaged firmware with an empty project. For this palette, open **MENU → COLOR** and turn K1 to **NEON**. The original colour preference stays local.

## Set up a pair

1. Lower MASTER on both units. For a silent room open **MENU → AUDIO OUTPUT → ROUTE**, choose **DIGITAL ONLY** and confirm **Apply Route** on each. This also silences the wired jack. Bluetooth and USB remain available. **Mute with BT** allows the speaker to return when the headset disconnects.
2. Stop playback. On the unit holding the project, open **MENU → SESSION → HOST**. On its partner choose **SESSION → JOIN**, turn SELECT to the host's name and press OCT+. Both panels then show a six-digit number. If the numbers match, press OCT+ on each unit. If they differ, press OCT− and try again. OCT− cancels at every step. Nobody types a code, and the number need not stay private. The instruments connect directly over Wi-Fi. A remembered partner reconnects without the number.
3. Wait for **READY**. Both players see eight tracks and can navigate independently. Both panels then work as on a single FM-1: FX, sounds, mixer, mute and solo, PERFORM, steps, locks and the song. The guest's changes go through the host, which plays them on both units together. A few whole-project jobs stay on the host panel and the guest says so ([details](../WANDERZIRKUS.md#edit-from-either-unit)). Each FM-1 renders the project locally. The pair exchanges project state, missing assets and performance events. Each unit has its own Bluetooth connection.
4. Use **LAYOUT** on the host to choose Shared (the default for new settings) or either Split allocation. Use **OVERVIEW** to see both names and owners. Select a track, press OCT+ to review an offer or request and confirm to send. The other player reviews and accepts or declines. A handover can give one player five tracks.
5. To use two different projects, leave the session and choose **TIME SYNC**, then Host or Join. This shares tempo and transport. In either mode, use PLAY on either unit. Turn SELECT on TRACKS to change tempo. A small PEER indication distinguishes an incoming change.

**JOIN AT BOOT** controls startup. Turning it off allows standalone work with the pair remembered. An active session still recovers from a transient outage. The guest waits for a verified project, position and clock before entering a running session at a bar boundary. **LEAVE** cancels the current attempt. **RECONNECT** uses the saved pair. **FORGET PARTNER** requires confirmation and leaves headset bonds alone.

## Play and preview

| Task | Controls |
| --- | --- |
| Browse live | Turn PRESETS on a track. K1 moves, K2 changes bank, K3 filters by engine. K4 on a sampler opens sample selection. Live turns affect the project. |
| Listen privately | Hold EDIT from the track or press EDIT in Live. With a working headset, browse a private dry hit. OCT+ applies, OCT− cancels. Review any partner change before replacing it. |
| Mix | Open MIXER. SELECT moves between eight strips. K1 adjusts level and K2 adjusts pan on your tracks. Clip indicators and limiter activity have distinct meanings. Choose Classic or Peak Guard under AUDIO OUTPUT. |
| Personalize | Open SESSION → MY NAME. Turn K1 for a suggestion or OCT+ to type. DISPLAY controls dimming, motion and resume view. These settings stay local. |
| Browse saved work | PROJECTS shows local slots and recovery. SELECT moves, K1 chooses the action, OCT+ confirms and OCT− cancels. The stopped preview is a short headphone sketch. |
| Save the shared take | Stop both players. Open **SESSION → SHARING** (OCT+) to choose the destination FM-1 and slot A–D. Check the name and destination before confirming an overwrite. |

The [recovery copy](experiments/stopped-recovery.md) is separate from A–D. Stop and wait for a stable checkpoint before switching off. There is a 30-second write throttle after a checkpoint. Changes made during playback or before the next completed write can be lost. For a take you need to keep, explicitly save it. A recovered personal project opens stopped.

## Listen and align

**MENU → HEADPHONES** offers Scan or Connect. For a new headset, enter its pairing mode, choose the receiver by name and suffix and confirm. Keep MASTER low. If **Can you hear it?** shows packets but you hear nothing, inspect BT Input and volume. **No sound?** offers a media restart. See [headset controls](experiments/headsets.md) and [queue diagnostics](experiments/headphone-queues.md). Battery is unavailable when the receiver and SDK supply no reliable reading.

**AUDIO OUTPUT → MONITOR ALIGNMENT** delays the local speaker and wired jack. It cannot make Bluetooth arrive earlier or force two wireless receivers to use identical delays. Start with low MASTER on the earlier analogue path. Choose Manual or Auto. Auto applies the saved delay when a headset media link is present locally or on the partner. Use **Coarse** for a starting offset in 25 ms steps. During playback, deliberately enable a local click or agree with the other player before starting a shared click. If both paths are audible, choose **Analogue Early** or **BT Early** and press OCT+ once per 5 ms correction. Bluetooth cannot be delayed past the point where analogue delay reaches zero. **Compare** alternates between the original and new timing. Select **Stop Click**, then confirm **Save for Headset** or cancel with OCT−. Leaving stops the test click. Analogue delay shares memory with echo and reduces the maximum echo time.

## External controllers and qualification

Connect [MIDI input](experiments/session-midi.md) to the host. Both panels remain usable. The guest USB editor is read-only during a shared session. On the host, knob writes follow the live event queue and Split ownership. Stop before editing multi-field patterns, locks or presets through the editor. Leave before restoring a backup or replacing a sample bank. Use the sound browser or stop to synchronize new USER sample data before activating it.

See [the checklist](WZ-PROGRESS.md) for measured results and gaps. Timing in those tests comes from software peers. Audible output, wireless range, real-time screen cadence and physical recovery still require the pair.

# Wanderzirkus for two M-VAVE FM-1s

Two players can work on one eight-track Hortator project. The leader can program a kick pattern on track 1 while the follower changes a snare’s decay on track 4. Each panel keeps its own page, track and editing position. Both units synthesize the shared project. Either player can save it to either instrument. FM-Link also supports playing an independent project on each unit in time.

## Install on each unit

Install the **same Wi-Fi edition file on both FM-1s** (`Wanderzirkus-FM1-WZ1.0-RC1.fwsc`; see [Wi-Fi Host / Join](#wi-fi-host--join-with-classic-headphones) for the pairing). Choose **SESSION → HOST** on the unit with the project and **SESSION → JOIN** on the other. The host shows a code, the joining unit enters it, and the units link over a WPA2 Wi-Fi network the host provides. Each unit remembers its own role and headset.

Back up projects, presets and user samples, stop playback, and connect one unit at a time by USB data cable. Run the same command for each unit.

```sh
python tools/fm1_install.py --info
python tools/fm1_install.py build/headphone-session-wz1.0-rc1-llvm/Wanderzirkus-FM1-WZ1.0-RC1.fwsc
```

Every unit appears on USB as **WZ FM-1** (the MIDI ports and the audio device carry that name) with a serial number of its own: the Bluetooth address the stock M-VAVE firmware stored in the unit, as twelve hexadecimal digits. It stays the same across restarts and updates, so two connected units are two different devices to the computer. A unit that never held that record has no serial number. The USB vendor and product ID are unchanged (1209:0001), and the installer finds a unit by the name WZ FM-1 or by an older name (Hortator, Felucca, the stock firmware's).

The Wi-Fi edition supports eight tracks, one FM-1 peer, one local A2DP headset, the USB editor, backups, stereo USB audio and the serial console. Bluetooth MIDI controller support and the on-device developer benchmark are available in the regular firmware.

> **Older text in this guide.** Several sections below were written for the Bluetooth-session edition (WZ26), which is no longer built or offered: Wanderzirkus 1.0 links the two units over Wi-Fi, and **SESSION** holds the roles, the mode, sharing, layout and recovery. Where a section speaks of pairing or advertising "over Bluetooth", read the Wi-Fi code pairing instead; the panel behaviour of a linked pair (edits, saving, recovery, FM-Link timing) is the same. The current controls are in the [player guide](docs/WZ-CANDIDATE.md).

## Read the colour display

The full 96-pixel Wanderzirkus seal appears at startup and beside the animated ABOUT meter. HOME, PROJECTS, MENU, the empty Bluetooth scan and the session editor use it as a background. It is drawn in violet. Waveforms and selection bars draw over the seal. The small Bluetooth and session headers use two Palapa Linear glyphs for **WZ**. The Bluetooth header gives long messages the full width, and the step grid keeps its space for the pads. [View the firmware screens](docs/wanderzirkus-preview.png)

NEON is the only colour scheme, so there is no COLOR row in the menu. A unit that saved another scheme with an earlier firmware (RED, RED INV, BLUE, BLUE INV, GREEN, GREEN INV or WANDERZIRKUS) starts in NEON after the update, with its other settings unchanged.

**NEON** gives the boot seal a hot-pink offset, puts a cyan waveform on a violet grid and lights the ABOUT meter in eight track colours. On the local step strip, a lime frame follows playback and a yellow underline identifies parameter locks. Both FM-1s use the same track colours across the session.

The track number, mixer level and active steps share a colour for each of the eight tracks. The same track has the same colour on the other player’s panel. On the follower, filled numbered pads are on, outlined pads are off, and a dash marks a step past the track length. An amber underline marks a key press awaiting the leader. The pad changes fill when the leader replies. An amber prompt asks for confirmation, a green **APPLIED** acknowledges an action, and a coral or red message identifies a conflict or lost link.

## Pair and play in sync

1. For the **first FM-1 to join the second unit’s slot A**, stop both transports. On the second FM-1, load slot **A** from Projects if needed. If it is already loaded, leave it open to share the current working pattern.
2. On each FM-1, hold **HOME**, open **BLUETOOTH** and turn Bluetooth on. On the second unit set **ROLE → HOST** with **K1** left. On the first set **ROLE → JOIN** with **K1** right. **OCT+** on ROLE also toggles the choice. Choosing a role sets the local clock and saves the choice on that unit.
3. For first-time pairing, use **+ ADD A DEVICE** on the **first** FM-1, pick the second unit (`Felucca FM-1`) and press **OCT+**. A saved peer can reconnect automatically. Keep the units powered as you move the USB cable.
4. Open **SESSION** on the second FM-1. The first accepts the offer and opens the **TRACKS** view. On either unit, the shared editor shows **LOCAL MIX** when local rendering is ready. Press **PLAY** on the host’s normal HOME view to start. With SESSION off, the same FM-Link connection can synchronize two separate projects.
5. To exchange roles, stop playback, turn **K1** left on the active Bluetooth **SESSION** row to leave, then do the same on the host if it is still sharing. Change both **ROLE** rows. On its first turn as Join, use **+ ADD A DEVICE** to save the new host. Open **SESSION** on the new host and guest. Each headset stays paired to its own FM-1.

## Recover after an FM-Link timeout

Leave both units on with the saved roles. **REFRESHING** means the panel is reading a field again. A delayed reply to a knob turn can be retried for up to 1.8 seconds with its original request ID. If **CHECK TRACKS VALUE** appears, check the current value before turning again. A missing reply can mean the host already applied the turn.

**RELINKING** means a remembered session is waiting for its peer. Neither player needs to rescan or re-pair. The guest returns to its personal project on a full disconnect. The pair checks the saved peer identity, measures the clock again and reloads the shared tracks. Explicitly leaving a session still cancels automatic rejoin. Headset pairings stay separate.

If FM-Link stops delivering packets for 3.5 seconds while Bluetooth still reports a connection, the firmware closes the stalled FM-Link connection. Initial service discovery gets 12 seconds. After an established link drops, **RECONNECT → AUTO** and **FAST** allow the first retry after 0.5 seconds and a fresh advertisement. Failed connection attempts still back off. **SLOW** retains the longer pause. These are retry intervals, not a guarantee of time to playable audio.

Leave the host playing. On both **Split** and **Shared**, the guest checks the project, samples and clock, then shows **NEXT BAR** while it catches up silently. It joins on the first four-beat bar boundary it can meet. A slow transfer or a retry can take several bars. No one needs to press PLAY. If the host stops, the guest stays stopped.

The guest receives the host’s position, song row, repeats and per-track probability state. It renders locally, so a long note or an effect tail that started before the position update may sound different. Headphone latency still depends on each headset.

## Play separate projects in time

With **ROLE** set to **HOST** on one unit and **JOIN** on the other, stop playback and choose **MENU → BLUETOOTH → MODE → TIME SYNC** on either FM-1. Turn **K1** right or press **OCT+**. The other panel shows **PEER SYNC** if only its partner requested this mode. **SESSION** shows **CLOCK ONLY**. If the pair was sharing a project, the guest returns to its personal working copy.

Each player can now edit all eight tracks of their own project. On either unit, turn **SELECT** on **TRACKS** to change tempo and press **PLAY** to start or stop both projects. The host schedules both players against one clock. An external clock retains control of tempo. FM-Link carries timing without copying tracks, samples or edits. Each player keeps their own audio routing and headset. The top bar pulses when linked, once the guest has measured the clock offset.

The setting persists on the instrument that requested it. To return to project sharing, stop playback and turn **K1** left on each unit that shows **TIME SYNC**. Previously paired sessions can resume automatically. If necessary open **SESSION** on the host and then the guest.

## Choose who controls each track

Open **MENU → BLUETOOTH → LAYOUT** on the **host**. Turn **K1** to change the assignment, even during playback. The host stores the choice after playback stops. Each screen shows its own group. The selection travels with regular FM-Link clock messages.

| Host layout | Host controls | Guest controls |
| --- | --- | --- |
| SHARED (default) | 1–8 | 1–8 |
| SPLIT 1-4 | 1–4 | 5–8 |
| SPLIT 5-8 | 5–8 | 1–4 |

New settings start in SHARED. An FM-1 whose Bluetooth settings were saved before the LAYOUT row existed keeps SPLIT 1-4 until LAYOUT → SHARED is chosen once on the host.

In Split, **TRACKS** shows four taller rows with the original track numbers and colours. On either unit, hold **OCT+** on **LAYOUT** to peek at the other group. Release to return to your own rows. Wait for the new group to appear before making edits after a swap. Pending panel edits can be cancelled when ownership changes.

These assignments apply to track controls on the two panels. Project changes, tempo, global effects and transport still affect the whole session. External MIDI and the USB editor retain their original routing. For **SOLO**, turn **K1** left on the active **SESSION** row to leave. Clock-only FM-Link can still be active.

The Bluetooth symbol on the normal top bar pulses about once per second when a session is linked and ready or Time Sync is active with a live clock link. A separate, steady **headphones icon** between USB and the battery appears when this FM-1 has a Bluetooth media connection. It clears on disconnect. The icon cannot confirm audible sound at the headset. Install WZ26 on both devices for two-way transport and guest PRESETS turns.

## Open a session

1. On the host, open **MENU → BLUETOOTH → SESSION** with **OCT+** to share the working project. The joined FM-1 opens the normal **HOME → TRACKS** view. Both units render all eight tracks locally when the transfer finishes.
2. On either FM-1, tap **HOME** in the shared editor to return to **TRACKS**. Tap **HOME** again to switch between TRACKS and the waveform. Each player can select a different track and bank. On TRACKS, turn **K1** to select a row, **K2** for level, **K3** for pattern length, and **K4** for pan. Turn **SELECT** for BPM or press **PLAY** to start or stop both units. Turn **PRESETS** to load sounds on the selected row. Each turn uses the host’s bank in a shared project. The guest displays the sound name after the host accepts the change. For individual samples within a sampler sound, use **EDIT → SOUND** and adjust the set and sample slot.
3. Hold **HOME** for the usual device menu. Once the guest shows the host's tracks, both panels work the same way: every page, as on a single FM-1 (see **Edit from either unit**). Before that, the guest shows the shared editor; choose **BLUETOOTH → SESSION** and press **OCT+** to open it while connected.
4. To save from either panel, stop playback. On the guest, tap **SAVE** for the shared project page; on the host, open the shared editor and press **SAVE**. Turn **SELECT** to **SAVE HOST** or **SAVE GUEST**, and choose **A–D** with **K2**. Check the destination and press **OCT+** twice. Wait for **SAVED** before leaving. **OCT−** cancels the confirmation.

### Edit from either unit

The guest uses the normal pages on its copy of the shared project: FX, SOUND, LFO, the mixer, the MUTE screen (mute and solo), FILL, PERFORM, the STEP grid and step details, parameter locks, MOTION and the SONG rows. REC arms the selected track, so knob turns record motion, and step record works while stopped. Each change goes to the host, which checks it and plays it on both units at the same moment, as it does with its own edits. The guest's page shows the new value at once. A step or song row changes on the guest's screen immediately; the host confirms it. During playback both units start playing a changed step at the same moment. A host with older firmware does not take these changes: the guest then keeps the shared editor.

If both players turn the same knob at once, both units end with the value the host received last. If both change the same step or song row, the later change is refused with **CHANGED ON HOST**, and the guest's grid shows the host's step. In SPLIT, each player edits their own tracks; the shared settings (tempo, global effects, the song) stay open to both.

Some functions remain on the host panel, and the guest shows why:

| Guest message | Meaning |
| --- | --- |
| **KEYS PLAY ON HOST** | The guest's keyboard notes stay silent in a session. PERFORM keys and step keys work. |
| **TOOLS ON HOST UNIT** | Copy, paste and the other step tools change many steps at once. |
| **HOST UNIT ONLY** | CLEAR ALL, INIT ALL, INIT SOUND, COPY and PASTE of projects. |
| **PROJECTS: SAVE BUTTON** / **CUE: SAVE BUTTON** | Load, save and cue the shared project from the guest's SAVE page. |
| **RENAME ON HOST UNIT** | The host stores the project names. |
| **PARTNER TRACK** | SPLIT: the track belongs to the other player. |
| **SESSION BUSY** / **STOP FOR SAMPLE** | The host is stopping, or the sound needs a sample transfer first. |
| **CHANGED ON HOST** | The host changed the same step, song row or track assignment first. |
| **NO REPLY** / **SYNCING** | The link is too slow or the guest is still catching up. The guest takes the host's value again. |
| **TOO MANY EDITS** | More than 16 unconfirmed changes at once, such as a long pattern cleared in one go. Nothing was changed. |

Menu settings, MIDI routing, the clock source, METRO, THRU, QUANT and the headphones stay local to each unit.

### Recover a session

The host automatically saves a recovery copy after shared edits settle with playback stopped. After editing during a take, stop and leave the host on for a few seconds before switching it off. This fifth slot keeps the project, all eight tracks, parameter locks and variations. Slots A–D stay available for your own saves.

To keep a recovered version, choose **RECOVER** on the shared **SAVE** page, select a host slot with **K2**, and confirm twice. With the peer away, open **MENU → BLUETOOTH → RECOVERY** on the instrument that hosted, choose a local destination, and confirm twice. Choose an empty slot to compare the recovered take with an earlier one.

Projects reference the instrument’s sample and preset libraries. When saving to the guest, ordinary sample selections and stored parameter locks can follow an identical bank into a different user slot. Some projects need matching library positions, including sample-set modulation, sampled user presets and references to other song slots. If a dependency differs, the panel asks you to check the samples, song or presets. The previous destination stays available.

### Reconnect a saved session

The first time you share, wait for **LOCAL MIX** on both units with playback stopped. Each FM-1 saves its role and the identity of the other instrument. After a normal power-on, they start Bluetooth and restore the host’s current project as soon as the saved peer is available. You can switch them on in either order. The guest reloads its own working project if the link goes away and fetches the shared project when it returns. Each unit keeps its own headset and speaker setting.

Rejoining a running host does not restart the song. To leave deliberately, turn **K1** left on the Bluetooth **SESSION** row, even if the other unit is away. Leaving takes effect immediately. Stop playback to save the change before switching off. A safe-start or crash-recovery boot keeps the existing radio-start safeguards.

## Set up a session over USB

On a stopped FM-1, the USB serial console accepts `session host` to share its current working project when a peer arrives. This request survives a power cycle while waiting for the cable swap. On the other unit, use `session browse`, then `session peers`. Copy the desired FM-1’s 12-digit ID into `session join PEER_ID`. The list includes the already-connected FM-1 and recent FM-1 advertisements. The panel’s Bluetooth and Role controls can cancel a pending request.

`session info` shows the radio state, local address and pending request. In `status`, `session 1` identifies the host, `session 2` identifies the guest, and `session_ready 1` confirms that the local session is ready. Use `session play` on the ready host for a shared start and `session stop` to stop. Both units report the track 1 step and a running step count in `session info`.

## Align the speaker or wired output with Bluetooth

A headset buffers audio after it leaves the FM-1. On the unit whose speaker or wired output sounds early, open **MENU → BLUETOOTH → AUDIO SYNC**. Each FM-1 remembers its own setting. Leave the headphone-only unit on **OFF**.

| Mode | When the local speaker and wired jack are delayed |
| --- | --- |
| OFF (default) | Never. The saved delay is retained. |
| MANUAL | Whenever the analogue output is enabled. |
| AUTO | When this unit or its FM-Link peer has a Bluetooth media connection. **AUTO ON** indicates a nonzero delay is applied. |

1. Keep MASTER low. Play a shared pattern with a clear beat. To hear both outputs on a single FM-1, use **SPEAKER → PLAY WITH BT**. **DIGITAL ONLY** always keeps the speaker and jack muted.
2. On the earlier unit choose **AUTO**, then select **DELAY MS**. Press **OCT+** to add a quiet quarter-note click on both linked players during playback. The display shows **CLICK** beside the delay. Allow a moment for the other player to pick up the change.
3. Turn **K1** in 5 ms steps from 0 to 300 ms. Increase the delay if the speaker leads, decrease it if the headphones lead. Listen for a single click. Press **OCT+** again or leave the row to end the click. Stop playback once to persist the settings.

Auto detects a media connection and applies the value you calibrated. It cannot measure when a headset plays a sample. Recheck after changing headsets or reconnecting. The delay applies to all local analogue sound, including live pad hits. Bluetooth, USB and the sequencer receive no added delay. This does not align two different Bluetooth headsets with each other.

While a nonzero delay is active, half the echo memory holds stereo output. The longest echo drops from about 1.49 s to 0.74 s. Switching the buffer in or out clears the echo tail. Shorter echo times keep their timing. The USB console reports `sync_mode`, `delay_ms`, `dac_frames` and `peer_media` under `phones`. Use `phones sync 2 150` for Auto with a 150 ms example offset, or substitute mode 0 for Off or 1 for Manual.

## Listen on Bluetooth headphones

Each FM-1 pairs with its own headphones. Each unit generates its own 44.1 kHz stereo mix of the shared session and sends it to the headset or speaker paired with that unit. With SESSION off, each headset plays its own FM-1’s local project.

On each FM-1, open **MENU → BLUETOOTH → SPEAKER**. Turn **K1** to choose a route or press **OCT+** to cycle through them.

| Speaker setting | What you hear |
| --- | --- |
| **DIGITAL ONLY** | Bluetooth headphones and stereo USB audio. The built-in speaker and wired jack stay silent, including during pairing, after a headset disconnects and when you turn up MASTER. |
| **MUTE WITH BT** (default) | The speaker fades out when the headset media connection opens and returns at the current MASTER level after a disconnect. Plugging in wired headphones enables the jack. |
| **PLAY WITH BT** | Bluetooth and the local analogue output play together. Plugging in wired headphones sends the local audio to the jack. |

The choice is local to each FM-1 and takes effect immediately. Stop playback once to save it for the next power-on. **MASTER** controls the digital mix.

During **START AUDIO**, the FM-1 waits 0.7 to 1.5 seconds for the headset to report its volume. Audio can still start if the headset never reports a level. If **STREAMING** is silent, keep MASTER low. The USB console command `phones reconnect` now suspends and restarts the active media stream without clearing the pairing or sending a volume command. This leaves FM-Link running. When disconnected, the same command retries the saved headset.

For the headset's own volume, choose **MENU → BLUETOOTH → BT VOL** while streaming. Turn **K1** on that FM-1. This sends an AVRCP absolute volume request only to its local headset. Each turn changes the request by four on a 0–127 scale. Start low. **K1 SET** means the headset hasn't reported a level, so the first clockwise turn requests 4. **N/A** means no active remote control channel. The displayed value is the latest request or headset report. Some headsets ignore absolute volume even with the channel open. Reconnecting never reapplies an old level automatically.

1. Before opening the shared session, turn on **HOME → BLUETOOTH** on each unit. Put the first headset in pairing mode. On its FM-1, select **HEADPHONES → SCAN** and press **OCT+**. Turn **K1** to choose its name or Bluetooth address, then press **OCT+** to connect.
2. Repeat on the other FM-1 with the second headset. Each **HEADPHONES** row shows **START AUDIO** while opening the stream and **STREAMING** once the radio has requested consecutive SBC audio packets. If packets pause on an established connection, **AUDIO PAUSED** appears. The connection stays available to resume. Each unit’s **MASTER** controls its headset level. Pairing one at a time helps identify two sets of the same model.
3. Stop both units. Choose **ROLE → HOST** on the project owner and **ROLE → JOIN** on the other unit. Link the FM-1s and open **SESSION** on the leader. The linked follower accepts the offer. Wait for **LOCAL MIX** and press **PLAY** on either unit. **SYNCING** covers the initial project and sample transfer. **SYNCING CLOCK** means the follower is measuring its clock offset. To test automatic re-entry, leave the host playing and power-cycle the guest. After **NEXT BAR**, check that playback resumes on the guest while the host continues.
4. Either player can listen alone. To return from the shared editor to the eight tracks, tap **HOME**. To disconnect a headset, press **OCT+** on that unit’s **HEADPHONES** row. With Bluetooth on, each FM-1 automatically retries its own last successfully streaming headset after startup or a lost connection. Attempts start after two seconds and back off to 32 seconds. Enable **BLUETOOTH → AUTOSTART** to start the radio at power-on. Choosing Disconnect or Scan pauses automatic retries. Choose **RECONNECT** or cycle Bluetooth off and on to enable them again. Pairing changes save when playback stops. After upgrading from a build that shared one Classic Bluetooth address across units, put the previously paired headset in pairing mode and choose **RE-PAIR LAST**. The FM-1 refreshes the selected bond when it finds that headset.

FM-Link carries track parameters, steps, locks, motion, song row sources, queued pattern data, missing user samples and performance messages. Both wired outputs and local Bluetooth encoders use the FM-1’s stereo engine at 44.1 kHz. Each headset negotiates its own SBC format and adds its own buffering delay. Ordinary live hits, steps and knob changes use a 48 ms scheduling window. PLAY and busy event queues keep 80 ms of lead time. The guest previews a step as soon as you tap it, then reconciles the grid with the host. A missing edit reply triggers a retry after 45 ms. Stopped step taps and track knob changes also use the live link. The background project check still repairs missed updates and transfers complete presets and samples.

In the two-device simulator with 8 ms of added transit time each way, a live step took about 51 ms from the host or 60 ms from the guest to match on both engines. A guest level turn took 76 ms and a guest step with its first request dropped took 106 ms. These measurements exclude physical panel scanning and headset buffering.

The follower requests the user banks that the kit, its automation, song rows and queued patterns can play. A synth-only kit can join with all three follower slots occupied. The follower reuses identical banks and imports missing banks into free slots after checking their contents. An imported bank stays in that unit’s sample library. **NEED FREE SAMPLE SLOT** means a required bank needs space. Stop playback on both units when importing a new bank. **SAVE LOCAL SLOT EDITS** means the follower needs clean project cache slots to stage the song rows. Leave the session, preserve the affected data, then rejoin. The follower restores its own working sounds and steps on exit.

At each shared PLAY, both units start their free-running LFOs at the same phase. They then run freely for the take. Fast knob turns keep their final values. During a burst, later edits may take an additional scheduling window to sound. The leader shows **SESSION LINK BUSY** if ordered events exhaust the queue, and the follower shows **BUSY** for a refused edit.

With the regular firmware on both units, the following monitoring options are available.

- **Away from a computer**, plug a stereo Bluetooth audio transmitter into the leader’s 3.5 mm headphone output. If the transmitter has a TX/RX switch, choose **TX**. Put the headphones in pairing mode and pair them with the transmitter. Start the pattern and adjust **MASTER** on the leader.
- **At a computer**, connect the leader by USB and pair the headphones with the computer. In an audio app that supports separate input and output devices, select **Hortator** channels 1–2 as a stereo input and the headphones as the output. Enable input monitoring on that track. [USB audio guide](docs/manual/11-usb-audio.md)

Wireless playback adds a delay that depends on the headphones and transmitter. FM-Link continues to synchronize the two sequencers independently of what you hear.

## Shared editor controls

| Control | In a session |
|---|---|
| K3 | Browse all 16 pages, from Step Grid through Transport. |
| ALGO | Choose track 1–8. |
| SELECT | Browse fields within the current page. |
| K1 | Turn the selected value. On the grid, choose a track. |
| K2 | Choose a step, bank, preset, variation, project slot or song row, depending on the page. |
| White keys | Toggle steps on the grid. In Step Detail and Parameter Lock, select a step within the current bank. |
| EDIT / FX / LFO | Jump to Sound, Effects or LFO. Sound includes the model, layer and sample envelope. LFO includes both oscillators and their destination routing. |
| ARP / GLO | Tap to open Grids or Master FX. Select Mix with **K3**. Master FX includes tempo and swing. |
| SEQ / SAVE | Jump to Step Grid or Projects. |
| PLAY | Start or stop both units without leaving the page. For Play Song, turn **K3** to Transport and confirm the action. |
| OCT+ | Press once to arm the displayed action, then again to confirm. OCT− cancels the prompt. |
| OCT− | Return to the grid. From the grid, return to the Bluetooth page. |
| HOME | Tap for the eight-track HOME view. Hold for the device menu. Both keep the session active. |

Pattern changes track length, division, swing and source. Step Detail changes gates, accents, notes, ratchets, conditions, microtiming, slides and ties. Parameter Lock edits a single parameter on a single step. Presets recalls a factory or user sound and stores user sounds on the leader. Song edits arrangement rows, repeats and looping. Motion enables automation playback or clears a track’s recorded motion.

Use Variations to cue one of eight variations or Projects to cue a slot. During playback the follower shows **QUEUED** for a pending variation and **CURRENT** once it takes over. The switch normally happens at the end of the longest track’s pattern. Stopped, it happens immediately.

The leader resolves edits against the value the follower saw. If that field changes first, the follower displays **CHANGED** and fetches its new value. Turn the knob again to edit from there. Generated Grids steps, protected song operations and a leader confirmation can display **READ ONLY**. Loading a project on the follower can discard edits on the leader. The follower asks for confirmation on its own screen.

To end sharing or leave as a guest, turn **K1** left on the active Bluetooth **SESSION** row. USB sample uploads, firmware installation and hardware calibration use each unit’s local controls. The leader owns project storage. The firmware renders audio independently on both devices.

## Verification

### Hardware playback and sync

WZ18 keeps the negotiated SBC rate and bitpool. For frames over 100 bytes the FM-1 limits the audio payload to 498 bytes, leaving room for up to 14 bytes of media headers within 512 bytes. With the WH-1000XM5's 119-byte frames, the packetizer waits for four complete frames (512 stereo samples). A native test decodes 256 of these packets. STREAMING indicates that the stack is consuming packets. Only a listening test verifies sound at the headset.

In a 30-second WZ18 run on slot A at 140 BPM, TRACKS averaged 49.3 UI loops/s on the streaming host and 56.9 on the guest. Each logged three late audio halves and 52 voice-shedding requests. The host handed off 2,585 packets with no additional dropped PCM frames during that window. Its drop counter had already recorded 2,048 frames earlier. A local capture decoded as nonzero 44.1 kHz joint stereo, but the listener heard silence on the WH-1000XM5.

If the WH-1000XM5 stays silent while STREAMING, keep MASTER low. In this test the headphones reported 127/127 both before and after sound returned. After a headset power cycle and failed automatic retries, the listener confirmed music after putting the headphones into pairing mode and selecting WH-1000XM5 from a fresh scan on the FM-1. The test did not isolate the cause of the initial silence.

On a WZ17 pair playing slot A at 142 BPM, the host streamed to a headset and the guest had no headset connected. The eight tracks and musical settings matched. Both advanced 95 steps in about ten seconds. UI loops averaged 42 Hz on the host and 57 Hz on the guest. The host recorded one late audio half in this interval. These are short observations, not guarantees of frame rate or headphone latency.

WZ17 uses the shared beat for the PLAY light and takes one snapshot of all eight TRACKS cursors before painting. Routine clock corrections change a 32-frame block's sequencer advance by at most one sample. A late start or a gap of at least 192 presentation frames can trigger faster catch-up. The paired simulator checks the limit under alternating interrupt delays and verifies recovery after a 70 ms guest stall.

Both FM-1s booted the same WZ16 image and retained their project and sample inventories. All eight tracks and the shared settings matched on slot A at 140 BPM. Both step counters advanced by 57 steps over the same six seconds. Both analogue buffers were silent in Digital Only mode. The host’s first recovery record matched the saved musical data. Two alignment bytes were zeroed and the record checksum was recalculated. Its 3,208-byte lock bank matched byte for byte.

On WZ15, we switched the guest off while the slot A host remained powered. The host observed the link loss. On power-up the guest rejoined automatically, and both units reported ready about 14 seconds into the guest’s boot. All eight tracks and their shared settings matched after rejoin. Both units retained **DIGITAL ONLY** and played at 140 BPM. The two-device simulator also covers the reverse boot order, a different peer nearby and deliberately leaving a saved session.

Both FM-1s booted the same WZ13 image. The guest joined the host’s slot A in 9.3 seconds. Both USB editors returned matching sounds, steps, timing and parameter locks across all eight tracks. At 140 BPM, their sequencers were within 0.14 ms of each other during an eight-second timing check (median 0.07 ms). Headsets add their own playback delay.

The host sent 8,882 Bluetooth audio packets to Pixel Buds in 180.2 seconds with zero source frames lost. It recovered from 16 full encoder-queue checks. In a separate minute with USB idle, all 2,667,008 new stereo frames reached the packetizer. WZ12 had dropped 1,664 source frames in 89.2 seconds on the same project. WZ13’s controller payload decoded to nonzero 44.1 kHz stereo audio, and all 512 frames sampled from the host’s muted speaker output were silent. The guest used its local speaker route. These runs verified the transmitter. Simultaneous playback into two physical headsets and acoustic latency remain unmeasured.

A later WZ13 walk test produced audible dropouts. The transmitter discarded about 32 seconds of source audio over 120 seconds while its encoded queue stayed full during stalls. A separate 40-second run after reconnecting at arm’s reach lost about 9 seconds. Both units kept playing the shared project during these observations.

On WZ14, the same Pixel Buds and host played slot A at 140 BPM in two 48-second tests. The host discarded 1,322,496 Bluetooth source frames (30.0 seconds) with FM-Link disconnected and 1,273,856 frames (28.9 seconds) in the shared session. Stereo USB carried music in both tests. Both analogue buffers sampled silent. The shared sequencers advanced the same number of steps. A separate 12-second test with no digital receiver confirmed a running mix and silent analogue buffers.

### Display and audio-render costs

WZ18 alternates two 240-pixel transfer buffers so the CPU can prepare the next chunk during LCD DMA. The HOME test waveform averaged 4,146 pixels per update versus 6,231 on WZ17. In the eight-track test, switching banks with identical visible content moved 192 pixels instead of 26,880. The scheduler rotates through pending Bluetooth work and uses a 1.5 ms target while streaming. A single SDK callback can still exceed that target.

In a 15.9-second WZ13 sample during shared playback, the guest averaged 56 UI frames/s. The median sampled audio-render load was 69% of the buffer deadline. Three of 2,748 audio buffers crossed a DMA boundary during rendering, and the overload protection requested voice shedding 29 times. A separate 2,048-buffer profile put the longest render at 5.625 ms against a 5.805 ms budget. In that project, track 5 and track 1 inserts had the highest average cost among the measured stages.

The display regression compares partial updates with a full repaint pixel by pixel. A K909 knob turn on the first SOUND page now transfers an average of 3,630 pixels per frame, down from 32,192. An update of the TRACKS playhead averages 118 pixels, or 261 with all eight meters moving. WZ14 could transfer 28,496 pixels in one HOME frame. WZ15 considers a new scope trace every available UI frame and redraws only the strips that changed. In a moving-wave regression, the scope itself transferred an average of 6,231 pixels per update and a maximum of 10,816, compared with 26,880 for a full scope repaint. A stationary trace transferred zero pixels. Each incremental frame matched a full redraw in the NEON and Wanderzirkus themes.

### Regression tests

The WZ16 two-device simulator exercises both panels saving to both devices across A–D, lost replies, interrupted transfers, sample relocation, conflicting dependencies and cold reload. Simulated flash failures cover interrupted recovery writes and moving the checkpoint during a normal save. Recovery uses inactive sectors from the existing pairs of project, lock and variation banks. WZ16 protects the current named copies and the last committed checkpoint during replacement. Older firmware can reuse these sectors when saving, so copy a recovery take to A–D before downgrading.

The two-device simulator covers independent menus, concurrent and stale edits, session recovery, synced starts, probability steps, song rows and missing samples. With a fixed link delay, the eight-track slot A transfer fell from 11.24 to 7.00 seconds and from 252 to 149 data replies. A local-render test compares 262,144 stereo frames across both engines. The headphone regression verifies separate bonds, reconnects and high-frequency stereo content on both devices.

WZ13 doubles the Bluetooth input buffer to 2,048 stereo frames and services the encoder before Bluetooth tasks and timer callbacks. All 129,024 input frames in the scheduling regression produced identical encoded audio with steady service and with consecutive 42 ms gaps. The production build compares factory sample bytes, checks the RAM and flash limits, and verifies the Bluetooth boot and update paths. The upstream host suite’s last source guard depends on the maintainer’s local `frozen-base-11` tag. The public release used for the update-path comparison is `drum-v1.0.1`.

## Build from source

Wanderzirkus 1.0 is based on Hortator commit `44c9ad4`. The build compares the update code with tag `drum-v1.0.1`.

On native x86-64 Linux, use a full checkout with tags. Install GNU Make, a C compiler, Python 3 with Pillow, Git, curl, xz, and flock. From the repository root, run:

```sh
make -j2 release
```

This downloads a checksum-pinned JieLi compiler and two commit-pinned SDKs into `build/wz-deps`, runs the host audio and two-instrument simulations, builds the loader and startup objects, and links and checks the Wi-Fi firmware with the open pi32v2 LLVM. The installer is `build/headphone-session-wz1.0-rc1-llvm/Wanderzirkus-FM1-WZ1.0-RC1.fwsc`. Set `WZ_DEPS` to an absolute path to reuse the vendor downloads across checkouts. For a clean comparison build twice in separate working directories and verify the installer hashes.

| Command | Result |
| --- | --- |
| `make -j2 check` | Tests the audio ISR, codec, sample packing, two panels, two headsets, replication, and split sessions using a host C compiler. |
| `make sanitize` | Runs the native audio and packing checks under AddressSanitizer. |
| `make compare` | Compiles the host DSP at O2, Os, and O3, verifies identical PCM across profiles, and writes median host CPU time per frame for each workload to `build/wz-compare/report.json`. |
| `make bootstrap` then `make wifi` | Builds the production installer with the open pi32v2 LLVM and the pinned loader, with the RAM, flash, Bluetooth boot, and update checks. `make wifi-vendor` builds it with the JieLi compiler (the fallback) and writes the link map. |

For incremental target compilation, install ccache. Make detects it automatically and keys compiler identity by content. The shipping SBC setting is Oz. Host timings apply to the selected host compiler and CPU. Set `CC` to choose another host compiler. The upstream Felucca build remains documented in [BUILDING.md](BUILDING.md).

The stereo encoder uses Google’s Apache-2.0 SBC implementation at commit `6e505650145c9973d08a0bdd5e5f5e1914305e40`. The local encoder scales signed subband sums by multiplication to avoid undefined shifts. Its source and licence are included under `firmware/third_party/libsbc`. [Google SBC](https://github.com/google/libsbc)

The sequencer and FM-Link are from DEADACTIVE’s Hortator, derived from Hügelton Instruments’ Felucca. The seal comes from Wanderzirkus’s published 192-pixel artwork. The 32 × 18 pixel WZ mark uses the W and Z from the official Palapa Linear specimen, identified with Wanderzirkus’s alphabet key. The firmware embeds both marks as bitmaps. [Hortator](https://github.com/DeadActive/Hortator) · [Original seal](https://assets.wanderzirkus.net/a/2026-12-02_Signatur/wanderzirkus-logo-192px.png) · [Palapa Linear specimen](https://shop.wanderzirkus.net/wp-content/uploads/sites/2/2020/03/palapalinear_01-684x684.jpg) · [Palapa alphabet](https://wanderzirkus.net/portfolio/palapa-fusion/)

### Wi-Fi Host / Join with Classic headphones

Install the Wi-Fi (WZ1.0-RC1) panel-pairing edition on each instrument (build with `make bootstrap` and `make wifi`; `make wifi-vendor` is the JieLi-compiler fallback). Independently built copies work together. Turn Bluetooth on (**MENU → HEADPHONES → BLUETOOTH**: that one switch carries the headphones and the session link; **AUTOSTART** below it turns it on after power-up). Choose **SESSION → HOST** on one unit and **SESSION → JOIN** on the other. Session mode, sharing, layout and recovery are SESSION rows too; The headphone volume and routes are under HEADPHONES and AUDIO OUTPUT; there is no separate WIRELESS page. The host displays four groups of four hexadecimal digits. On Join, turn K1 for each digit and press OCT+ to advance. OCT− moves back one digit, or cancels from the first digit. If the code was entered incorrectly, select Join again.

The host provides a channel 6 WPA2 network. The code selects the host and derives the network credential. Keep the displayed code private. A successful link saves it on each instrument alongside its own headphone settings. The pair can reconnect after a restart. Selecting Host again generates a fresh code. Each instrument handles its own Classic headphones. Radio coexistence and playback timing on physical instruments still need validation.

### LAYER percussion

Select LAYER with the MODEL knob, or load LYRKICK, LYRTOM, or LYRSNARE from the CLASSIC factory bank. BODY sets the pitched sine level, CLICK adds a short 1.8 kHz attack, and NOISE adds a bright noise tail. DECAY and NDEC set independent body and noise decays. DROP raises the start of the body pitch before it settles to TUNE.

In the WZ26-WIFI build the model and three patches added 448 bytes to the application, bringing it to 536,668 bytes. The engine reuses the drum voice pool. Linked static RAM and pool usage stayed at 89,636 and 331,568 bytes respectively.

Run `python3 tests/wifi/pair.py --layer-bench` after generating the build headers to repeat the host timing comparison. The simulator exchanges FM-Link session packets and encodes and decodes each unit’s local 44.1 kHz stereo output. The timer covers the mixer alone. In one run the median per 256 frames was 5.39 µs idle, 8.55 µs for K808, and 8.10–8.11 µs for the three LAYER patches. The comparison covers the first 2,048 frames after each single-track hit. On-device mixer timing and physical radio coexistence require an FM-1 measurement.

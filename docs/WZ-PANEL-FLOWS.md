# Stage 1 panel design · Browsing sounds, tempo and connections

This is a proposed 240 × 240 panel flow for [Wanderzirkus 1.0](WZ-STAGE-1.md). [WZ26](../WANDERZIRKUS.md) currently places 13 settings above the device list in a nine-row Bluetooth view. Give each task its own screen and keep the relevant action visible.

## Hold HOME

| Choose | First screen | Further controls |
| --- | --- | --- |
| **Session** | Host, Join, Time Sync or the current session | Partner, layout, assignment, auto-rejoin, recovery, Leave |
| **Headphones** | Current or last headset, Connect, Pair new | Headset volume, Restart audio, Disconnect, Forget, automatic reconnect and startup |
| **Audio Output** | Speaker and jack policy, USB, monitor alignment | Speaker EQ, USB level, calibration click and saved delay |

The Wi-Fi edition can host a session with Bluetooth headphones off. Connecting headphones works without a session. In the BLE fallback, explain when switching off Bluetooth would also close the session and ask before doing so. Keep peer identity and headset identity separate.

**Controls.** Turn SELECT to move, press OCT+ to open or confirm, press OCT− to go back, and turn K1 to edit an explicit value. Show the actual actions in the footer. Distinguish Back, Cancel and Disconnect. HOME returns to the instrument without ending playback. Never start a new connection just because selection moved.

Use a stable title, a short status, a large central task area and a fixed footer. Limit a decision screen to a few choices. Use two lines for a long name, then show a short distinguishing suffix for duplicate names. Keep the highlight on the selected device as discovery results arrive. Use a mark and text alongside colour. The examples below illustrate content hierarchy. Validate exact glyph widths in the renderer.

## Headphones · first pairing

Opening Headphones with a remembered headset gives **Connect** first. An active headset opens its control page. Otherwise offer **Pair new** immediately.

| Screen | What the player sees | What happens next |
| --- | --- | --- |
| 1 · Prepare | “Put headphones in pairing mode.” Show the current output route and a low MASTER reminder. | **Scan** enables the headset radio if needed. **Back** leaves settings unchanged. |
| 2 · Searching | A moving indicator, elapsed time, count and a growing list of names. | Let the player choose a result immediately. Stop scanning cleanly before connecting. **Cancel** ends discovery. |
| 3 · Choose | A stable list with the saved device identified. A detail view resolves ambiguous names. | **Connect** targets the selected receiver. **Scan again** remains available. Pause automatic retries to the previous receiver during this flow. |
| 4 · Connect | Selected name in large type. Distinct steps for connecting, pairing when required, opening audio and checking volume. | Mark completed steps. Show only progress the radio can report. A missing volume report must not block audio indefinitely. |
| 5 · Listen | Device name, source activity, media progress, local route and reported headset volume if available. Ask “Can you hear it?” | Use current music or offer an explicit quiet local test. **Done** returns to the headset page. **No sound** opens troubleshooting. Never raise volume automatically. |

Example discovery and progress screens

```text
PAIR HEADPHONES             WH-1000XM5
Searching   2 found         Opening audio

> WH-1000XM5                [x] Connected
  Pixel Buds Pro            [x] Paired
                            [>] Open audio
  Scan again                [ ] Check volume

OCT- Cancel  OCT+ Connect   OCT- Cancel
```

The local test must respect Digital Only, leave the partner untouched and stop when dismissed. If a headset-only test path is unavailable, offer guidance using the current mix instead. Never play a surprise test sound through a speaker.

## Headphones · everyday use

```text
HEADPHONES                  NO SOUND?
WH-1000XM5                  WH-1000XM5
Audio sending               Music at source
                            Packets moving
> Headset volume  51/127
  Restart audio             > Restart audio
  Disconnect                  Reconnect
  Pair new                    Check output
  Settings                    Pair again

OCT- Back    OCT+ Open      OCT- Back    OCT+ Open
```

- Show **Connected**, **Opening audio**, **Audio sending**, **Paused** and **Retrying** according to observed state. The headphone icon signifies a media connection. Packet progress cannot prove the headset is audible.
- Show a reported level separately from a pending volume request. If remote volume is unavailable, say so and explain that MASTER changes the local mix. Keep the previous level on a failed request. Never infer that an unknown level is zero.
- **Restart audio** restarts the media stream while retaining the bond. **Reconnect** retries that receiver. **Disconnect** suspends automatic retries until a deliberate connection or the displayed resume condition. **Forget** requires a separate confirmation naming the headset. A failed attempt at another device preserves the previous working pairing.
- On **No sound**, distinguish a quiet source, a stalled stream and apparently healthy transmission. Guide the player through MASTER, the headset's own level and competing sources. Offer media restart before re-pairing. Keep the session running.
- Give each failure a stable page with the failed step and a useful action. For example, “No devices found” offers **Scan again**, “Headphones out of reach” offers **Retry** when supported by the error, and “Audio did not open” offers **Restart audio**. Use “Connection timed out” when the cause is unknown. Dismissal must never require waiting on a permanent “Stopping” screen.

## Session · two players

```text
SESSION                     SESSION    IN SYNC
Choose how to play          Guest alongside WZ-02

> Host a project            Split      Tracks 5–8
  Join a project            Project    A
  Time Sync                 Link       Wi-Fi
  Recovery                  Auto-join  On

                            > Open tracks
                              Session options
OCT- Back    OCT+ Open      OCT- Back    OCT+ Open
```

1. **Host a project** shows the current working project, unsaved changes and a choice of Shared or Split. Opening a session shares the working copy. Never silently load a slot. Show the partner name once connected. Pair a new partner on dedicated pages. The host waits under its own name, then shows the guest's name and a six-digit number. OCT+ approves a matching number and OCT− declines.
2. **Join a project** offers the remembered partner first, then discovery. For a new partner list nearby hosts by name with a short address suffix, and keep the highlight on the chosen host as results change. OCT+ joins it. Both panels then show the same six-digit number. Each player presses OCT+ only if the numbers match. OCT− cancels at every step and goes back one page. Nobody types a code. Save identity only after a successful authenticated join. See [guided pairing](experiments/guided-pairing.md).
3. **Joining** shows the actual phase, such as project transfer, missing samples, clock alignment or **NEXT BAR**. Show progress only when totals are known. Explain what is blocking entry. Preserve the guest's working copy. Once aligned, return to TRACKS on first entry. During recovery preserve the current page whenever possible.
4. **In session** shows partner, role, local track group and link health. Put layout and group swap on the host. Let both players reach the shared editor, save destination, recovery and auto-rejoin settings. Keep diagnostics such as measured latency one level deeper. Display an unavailable reading honestly.
5. **Time Sync** offers Host and Join with “Separate projects, shared tempo and transport” before connecting. Hide shared-project controls here.
6. **Link lost** starts background recovery with a small indicator. Never take over the host's screen. Offer Retry, Leave and partner details. Explain when the guest will resume. An explicit Leave cancels auto-rejoin. Forget partner requires a separate confirmation and never erases a headset.

## Playing together

**Session overview** answers “Who is here and who can edit each track?” Show both device names and roles, link state, layout and all eight tracks. A compact two-column grid leaves room for owner marks, sound names and a small activity indicator. Keep the player legend visible even after a handover. For example, after lending track 5 to the host,

```text
SESSION   SPLIT    SYNCED
A  Luna   Host     1–5
B  Orbit  Guest    6–8

1 A Kick     5 A Bass
2 A Snare    6 B Hats
3 A Clap     7 B Keys
4 A Tom      8 B Noise

Orbit   T6  Decay
OCT- Back   OCT+ Track
```

Select a track for **Offer**, **Request** or **Return** as appropriate. Show the track, sound and both names before acceptance. Notify the other player discreetly without stealing their controls. They open the offer to accept or decline. Show **Pending** until both sides have the confirmed assignment. Handle arbitrary track groups with explicit track numbers. In Shared, show joint access. In Time Sync, show each player's transport status without implying ownership of the other project.

**Partner presence.** Keep the owner badge separate from the partner's current activity. Mark local focus with a solid outline, partner activity with a labelled corner and automation with a moving dotted trace. Let marks coexist on the same control. A small legend explains the shapes. A moving automated parameter must not look like the partner grabbing a knob. Clear stale presence when the link drops.

**Full-screen mixer.** Give all eight channels a visible strip with a numbered track colour, level, peak hold, mute state and overload flag. Keep a separate stereo master meter with its own clip hold and limiter gain reduction. SELECT chooses a strip, K1 controls level and K2 pan. Show the selected sound and exact values in a fixed detail area. In Split the other player's levels remain visible and read-only. Keep shared master behaviour consistent with the project. Check that loud drums, intentional distortion and master limiting give distinguishable readings.

**Sequencer.** Show bar and beat alongside the current subdivision, for example **BAR 12 · 3/4 · 1/16** for beat three of four at sixteenth-note resolution. Emphasize beat boundaries and the downbeat on the grid. Derive the global bar from transport time. Show the selected track's own division, length and cursor independently so a three-step loop does not reset the bar display. Test swing, triplets, tempo changes, song repeats and a next-bar rejoin.

## Project browser

Show A–D with project names, BPM and used-track counts. Add an eight-position strip for the selected project, with separate marks for programmed and muted tracks. Count tracks containing musical events, including variations or generator parts, even when muted. Label empty slots, missing dependencies and the recovery copy explicitly.

**Preview** plays a short local excerpt only on request. Keep the loaded project, unsaved edits, session clock and partner's mix intact. Stop the excerpt on exit. If playback cannot safely coexist with the live mix, offer preview while stopped and explain why. **Load** is a separate confirmed action that identifies the destination and protects unsaved work. Validate that preview from either panel never changes A–D or the recovery checkpoint.

## Personal preferences

- **Device name.** Let each player give their FM-1 a readable name shown in discovery, the session overview, handovers, remote saves and update confirmation. Use the existing name editor. Keep the authenticated identity stable across renames. Disambiguate duplicate names with a short suffix.
- **Resume view.** Remember the last stable workspace and selected track on each device. After recovering a project or rejoining, validate that track against the new assignment. Fall back to TRACKS when unavailable. Never reopen a confirmation, pairing attempt, test signal, preview or updater on boot.
- **Motion.** Offer Off, Reduced and Full for decorative animation. Preserve timing cues, meters, state changes and warnings at every setting. Store the choice locally.
- **Screen brightness.** Keep LCD brightness separate from [BACKLIGHT](../firmware/src/panel.c), which adjusts key LEDs. Verify the panel's physical dimming range and flicker. If only colour scaling is possible, call it display dimming and test dark details, contrast and legibility. Prevent a setting from making the menu unreadable.

## Sound browser

**Turn PRESETS on a track to open a dedicated sound view immediately.** Reuse the bank navigation and list renderer behind the existing EDIT hold. Bring that context to the first turn on both panels, including the guest. A single name disappearing over TRACKS gives too little information to choose the next sound.

Example with illustrative names

```text
▶ 122       T3    LIVE
SOUNDS      CLASSIC  7/24

  05  Tight Rim
  06  Soft Wire
> 07  Bright Snare
  08  Brush
  09  Deep Clap

  SNARE    Track 3
  Playing  Soft Wire
  Applying Bright Snare

PRESETS Sound   K2 Bank
EDIT Preview    HOME Back
```

- **Keep your place.** Use the track colour and number, bank, position within the bank, sound name and engine. Keep neighbouring choices visible with a steady highlight. Mark the loaded sound independently of the cursor. Make an edited patch visible. Restore the prior page, track, scroll position and step focus on exit.
- **Live browsing.** Preserve the first detent and direction. Every turn requests a live change as it does today. Update the cursor immediately. Show the accepted sound until the host confirms the new choice. During fast turns, keep the final selection and ignore late acknowledgements for older requests. Keep the view open until dismissed. HOME returns without undoing an accepted live change. PLAY and the track keys remain usable.
- **Private browsing.** Hold EDIT from the track to open directly in Preview without first changing the shared sound. From Live, use EDIT to preview further choices from the last accepted sound. Explain the difference with a persistent **LIVE** or **PREVIEW** label. Show **OCT+ Apply** and **OCT− Cancel** in Preview. Keep deletion in a separate, confirmed user-bank action. Preserve the existing step-record and MIDI Learn shortcuts.
- **Find sounds quickly.** PRESETS or K1 moves through sounds. K2 changes banks across MACHINEDRUM, MODERN, CLASSIC and USER. Offer a sound-type filter for long lists. Skip empty or unavailable entries during live turns. Show the reason for disabled entries in the full list. Keep user preset save and management accessible separately.
- **Samples get the same treatment.** When browsing a sampler's SET or SLOT, show the collection, neighbouring sample names and selected slot. Make it clear when only the sample changes and the rest of the patch stays intact.
- **Keep the session honest.** Use the host's catalogue and identities even if USER banks differ. Show missing content and transfer progress. If track ownership changes, stop issuing edits, discard local preview and show the new assignment. Browsing on one panel never opens the browser on the other.

### Try a sound privately

A player can try a different snare against the running beat in their own headphones. Their partner keeps hearing the original snare. Show the current and candidate names together with **Apply** and **Cancel**. Mark preview clearly until it ends.

Keep the preview out of the shared patch, automatic saves, USB mix and speaker. If the selected route cannot isolate a headphone preview, explain why and leave the shared mix untouched. **Apply** submits the sound as a normal timed edit. **Cancel** returns to the latest accepted sound, including any partner edits made during preview. If the partner changed that patch, ask before replacing it. Test the extra voice and mix cost under full load before shipping this feature.

## Peer tempo feedback

Keep the existing large TEMPO window for the musician turning SELECT. On the other FM-1, update the normal BPM digits and briefly open a small window immediately beside them. A change from 120 to 124 would look like this on the receiving panel.

```text
▶ 124 [PEER +4]    T3  …
```

The normal digits show the accepted tempo. The compact window identifies the other player and shows the signed change since the beginning of the gesture. Use a bright outline and a plus or minus sign that also reads in monochrome. Reserve room for transport, FX, song row, track, link, headphones, USB and battery. If the top bar is full, anchor the window just below the BPM digits. Never cover the selected sound or take input focus.

- Apply the same rule to Host and Join in Shared, Split and Time Sync. Track who initiated the accepted change. A guest's own request returning through the host remains local feedback on the guest.
- Update one window in place during a sweep. As a starting point, close it 1.2 seconds after the last actual change. Redraw only the affected area and restore the page beneath it. Never queue a stack of popups.
- Ignore duplicate packets, normal clock corrections, initial sync, project loads, reconnect snapshots and turns blocked at a tempo limit. Suppress the window on screens without a BPM indicator. Never replay missed notifications later.
- For simultaneous turns, keep the local editor in front and the accepted BPM accurate. Count only peer deltas in the small window. Never let a remote update extend the local popup timer.

## Audio Output

Show the active route in words. **Digital Only** keeps speaker and jack silent, including after disconnection. **Mute with BT** explains the speaker's return at the current MASTER level. **Play with BT** permits simultaneous analogue and Bluetooth playback. Warn before a change that can make the speaker audible. Preserve wired-jack behaviour and keep USB independent.

Put **Monitor alignment** on its own page with Off, Manual and Auto. Display whose headset the offset belongs to, the applied analogue delay, the calibration click's destination and any echo-memory tradeoff. Starting a click is always deliberate. Exiting stops it. Distinguish a personal listening test from a shared calibration click.

**Calibration assistant.** Choose the outputs to compare, check the route and MASTER, then start a quiet repeating click on request. Ask which arrives first. Offer coarse and fine adjustment, instant comparison with the original offset, then **Save for this headset** or **Cancel**. If the earlier path cannot be delayed, explain the limit. Never silently enable the speaker. Show when a different headset or format needs a new check.

**Headphone battery.** Show a current reported level beside the headphone icon when space permits and in the device details. Label the headset separately from the FM-1 battery. Preserve the receiver's actual precision. Clear the reading on disconnection or expiry. A missing report must never appear as an empty battery.

**System → Wi-Fi update.** Show the device name, installed and proposed versions, compatibility, power and recovery instructions. Separate receiving, verifying, confirming, installing and post-boot verification. A partner cannot initiate an unattended update. Follow the [OTA qualification plan](WZ-STAGE-1.md#wi-fi-firmware-updates) before exposing this action.

## Panel acceptance tests

- Verify all eight strips and owner marks in 4+4, 5+3 and Shared. Simultaneously move a local control, a remote control and an automated lane. Check that they remain distinguishable in monochrome and Reduced motion. Test a name collision, a missing battery report, a cold boot after handover and a failed project preview.

- From both panels, turn PRESETS once in either direction, reverse quickly, cross a bank boundary and browse samples with different local slot mappings. Verify the first turn is counted once, focus survives exit, and the host's final accepted sound matches both labels. Compare Live with Preview, including a rejected edit and a concurrent partner change.
- Test 99 → 100 BPM and back, rapid sweeps, simultaneous turns, duplicate replies and reconnects in both directions. Keep the sound browser open during a peer tempo sweep. Verify the large popup appears only on the initiating unit and the compact window leaves no stale pixels or displaced icons.

- Render every page at 240 × 240 with long and duplicate names, no devices, a full list, unsupported volume, delayed events in NEON, the only theme. Compare incremental updates with a full redraw. Keep the footer, selected value and focus visible.
- Test first pairing, reconnect, cancel at each step, stale scan results, failed media start, mismatched pairing numbers and a headset disappearing during playback. Pressing Back must have one predictable effect. Late callbacks must not select another device.
- Test the two workflows concurrently. Pair a headset while the partner edits. Rejoin a project while the headset reconnects. Neither flow may erase the other's bond, interrupt host playback, change the other panel's view or bypass Digital Only.
- Exercise both physical panels with the phone and computer out of the loop. Check name readability, encoder response, frame pacing, recovery without USB, and audible output on each headset.

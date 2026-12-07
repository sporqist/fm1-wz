# Stage 1 panel design · Session, Bluetooth and Audio Output

This is a proposed 240 × 240 panel flow for [Wanderzirkus 1.0](WZ-STAGE-1.md). [WZ26](../WANDERZIRKUS.md) currently places 13 settings above the device list in a nine-row Bluetooth view. Give each task its own screen and keep the relevant action visible.

## Hold HOME

| Choose | First screen | Further controls |
| --- | --- | --- |
| **Session** | Host, Join, Time Sync or the current session | Partner, layout, assignment, auto-rejoin, recovery, Leave |
| **Bluetooth** | Current or last headset, Connect, Pair new | Headset volume, Restart audio, Disconnect, Forget, automatic reconnect and startup |
| **Audio Output** | Speaker and jack policy, USB, monitor alignment | Speaker EQ, USB level, calibration click and saved delay |

The Wi-Fi edition can host a session with Bluetooth headphones off. Connecting headphones works without a session. In the BLE fallback, explain when switching off Bluetooth would also close the session and ask before doing so. Keep peer identity and headset identity separate.

**Controls.** Turn SELECT to move, press OCT+ to open or confirm, press OCT− to go back, and turn K1 to edit an explicit value. Show the actual actions in the footer. Distinguish Back, Cancel and Disconnect. HOME returns to the instrument without ending playback. Never start a new connection just because selection moved.

Use a stable title, a short status, a large central task area and a fixed footer. Limit a decision screen to a few choices. Use two lines for a long name, then show a short distinguishing suffix for duplicate names. Keep the highlight on the selected device as discovery results arrive. Use a mark and text alongside colour. The examples below illustrate content hierarchy. Validate exact glyph widths in the renderer.

## Bluetooth · first pairing

Opening Bluetooth with a remembered headset gives **Connect** first. An active headset opens its control page. Otherwise offer **Pair new** immediately.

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

## Bluetooth · everyday use

```text
BLUETOOTH                   NO SOUND?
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

1. **Host a project** shows the current working project, unsaved changes and a choice of Shared or Split. Opening a session shares the working copy. Never silently load a slot. Show the partner name once connected. Keep a new pairing code on a dedicated page, grouped into four blocks of four hexadecimal digits.
2. **Join a project** offers the remembered partner first, then discovery. For a new partner show the same four groups, a large active digit and progress. K1 changes the digit, OCT+ advances and OCT− corrects the previous digit. Provide a clear Cancel action. Keep the entered code editable on rejection. Save identity only after a successful authenticated join.
3. **Joining** shows the actual phase, such as project transfer, missing samples, clock alignment or **NEXT BAR**. Show progress only when totals are known. Explain what is blocking entry. Preserve the guest's working copy. Once aligned, return to TRACKS on first entry. During recovery preserve the current page whenever possible.
4. **In session** shows partner, role, local track group and link health. Put layout and group swap on the host. Let both players reach the shared editor, save destination, recovery and auto-rejoin settings. Keep diagnostics such as measured latency one level deeper. Display an unavailable reading honestly.
5. **Time Sync** offers Host and Join with “Separate projects, shared tempo and transport” before connecting. Hide shared-project controls here.
6. **Link lost** starts background recovery with a small indicator. Never take over the host's screen. Offer Retry, Leave and partner details. Explain when the guest will resume. An explicit Leave cancels auto-rejoin. Forget partner requires a separate confirmation and never erases a headset.

## Try a sound privately

On TRACKS, keep ordinary PRESETS turns live. Offer **Preview** as a separate choice in the sound browser. A player can try a different snare against the running beat in their own headphones. Their partner keeps hearing the original snare. Show the current and candidate names together with **Apply** and **Cancel**. Mark preview clearly until it ends.

Keep the preview out of the shared patch, automatic saves, USB mix and speaker. If the selected route cannot isolate a headphone preview, explain why and leave the shared mix untouched. **Apply** submits the sound as a normal timed edit. **Cancel** returns to the latest accepted sound, including any partner edits made during preview. If the partner changed that patch, ask before replacing it. Test the extra voice and mix cost under full load before shipping this feature.

## Audio Output

Show the active route in words. **Digital Only** keeps speaker and jack silent, including after disconnection. **Mute with BT** explains the speaker's return at the current MASTER level. **Play with BT** permits simultaneous analogue and Bluetooth playback. Warn before a change that can make the speaker audible. Preserve wired-jack behaviour and keep USB independent.

Put **Monitor alignment** on its own page with Off, Manual and Auto. Display whose headset the offset belongs to, the applied analogue delay, the calibration click's destination and any echo-memory tradeoff. Starting a click is always deliberate. Exiting stops it. Distinguish a personal listening test from a shared calibration click.

## Panel acceptance tests

- Render every page at 240 × 240 with long and duplicate names, no devices, a full list, unsupported volume, delayed events and all themes. Compare incremental updates with a full redraw. Keep the footer, selected value and focus visible.
- Test first pairing, reconnect, cancel at each step, stale scan results, failed media start, wrong session code and a headset disappearing during playback. Pressing Back must have one predictable effect. Late callbacks must not select another device.
- Test the two workflows concurrently. Pair a headset while the partner edits. Rejoin a project while the headset reconnects. Neither flow may erase the other's bond, interrupt host playback, change the other panel's view or bypass Digital Only.
- Exercise both physical panels with the phone and computer out of the loop. Check name readability, encoder response, frame pacing, recovery without USB, and audible output on each headset.

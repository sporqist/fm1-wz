# Remote panel (WZ_LINK_DIAG=1 builds)

Two units on a desk, nobody at the panels: a diagnostics build ([`raw-link.md`](raw-link.md)) takes keys and knob turns over USB-MIDI and answers with the screen as text. [`tools/fm1_remote.py`](../../tools/fm1_remote.py) uses it to run the pairing and the headphone tests.

```sh
WZ_LINK_DIAG=1 make wifi        # the same build as the link diagnostics; nothing else changes
```

Until the first command arrives nothing runs: the scan hook, the page hooks and the main-loop timer all return at once. A power cycle ends it.

## Command 0x13

The update protocol's framing, next to 0x12: `F0 pack7(00 59 13 len24 op args chk) F7`, `chk` the inverted low byte of the body's sum. [`editor.c`](../../firmware/src/editor.c) takes it before update traffic, so the editor stays awake. Every command is answered with the screen text, whatever the op.

| op | args | does |
|---|---|---|
| 0 SCREEN | | nothing but the answer; the first command of any op also redraws every page |
| 1 DOWN | id | closes the contact |
| 2 UP | id | opens it |
| 3 TAP | id, ms16 LE (0: 120) | DOWN, held, UP; the main loop ends it |
| 4 TURN | knob, s8 | that many detents, + clockwise, 1 to 100; `busy` while the last turn runs |
| 5 ALLUP | | releases every key and tap |

**Key ids** are the firmware's own: 0..13 the buttons by label, as [`panel.c`](../../firmware/src/panel.c) names them (FX SCL ENV LFO EDIT GLO HOME SAVE ARP SEQ PLAY REC OCT- OCT+; a recalibrated panel still answers by label), 14..40 the note keys (14 = F3 .. 40 = G5, the HAL's ids). **Knob ids** are EN_*: 0 SELECT, 1 ALGORITHM, 2 PRESETS, 3..6 K1..K4. MENU is HOME held 0.7 s, so the script taps HOME for 900 ms. OK is OCT+, BACK is OCT-. An id out of range is answered `ack=badid`.

## Input

[`remote_input.c`](../../firmware/src/remote_input.c) runs once a scan frame from `enc_frame()`, after the frame is complete. A key follows the HAL's own debounce: a press counts after `FM1_DEB_PRESS` frames, a release after `FM1_DEB_RELEASE`, and `fm1_in.buttons`, `.notes` and the edges change exactly as `fm1__key` changes them, so no page can tell it from a finger. A turn drives the encoder's two contacts in `fm1_in.raw` through the quadrature cycle, four states a detent, four frames each (17 ms a detent), for `enc.c`'s decoder. The HAL is untouched. A person's hand on the same key or knob still works.

## Screen text

The reply is ASCII lines. The state line first: `RP1 t=<ms> cmds=<n> ack=<ok|busy|badid|badarg|badop>`, then `menu`, `home`, `page`, `play` (the transport as heard: the sequencer runs and the output is not held silent, so a guest that syncs or waits for the next bar reports 0), `seq` (the sequencer alone), `lead` (a follower's view of the leader's transport, -1 when not following), `busy`, `route=<n>(<name>)`, `fresh`, the held keys and turning knobs, `toast` (the top-bar message), `btmsg` (the radio page's status message), the pairing state (`guide`, `fail`, `sas_state`, `sas` the six digits as the panel shows them, the partner's `name`, `mode` 1 guest 0 host), `linked`, `fml`, the headphone label, `media`, `stream`. Then the list the page drew last:

```
K=LIST|MENU   T=<title>   S=<status line>   H=<hint>   N=<rows> TOP=<first row shown> SEL=<selected row, -1 none>
R<i> > <label> | <value>      ">" marks the selected row
```

The text is what the pages hand their draw functions: `wz_list()` (every Wi-Fi panel page: SESSION, the pairing page, HEADPHONES, AUDIO OUTPUT, ...) and `draw_menu()` (the MENU). `fresh=0` means the page on screen has not drawn since the last route change; ask again. Pages that are not lists (the main screens, the session project page, ABOUT) answer the state lines only, with `K=NONE`.

## Script

[`tools/fm1_remote.py`](../../tools/fm1_remote.py) reads row labels from the screen and never counts rows: it turns SELECT until the row named is the highlighted one, then presses OK.

```
python tools/fm1_remote.py list
python tools/fm1_remote.py screen "Hortator 0"
python tools/fm1_remote.py tap "Hortator 0" HOME --hold 900
python tools/fm1_remote.py turn "Hortator 0" SELECT -2
python tools/fm1_remote.py nav "Hortator 0" SESSION JOIN        # from the MENU, every row by label
python tools/fm1_remote.py pairtest --a "Hortator 0" --b "2 - Hortator 1" -n 3 --log pair.jsonl
python tools/fm1_remote.py phonestest "Hortator 0" --seconds 180 --log phones.jsonl
```

`pairtest` runs `-n` pairings with A hosting, then `-n` with B hosting (`--no-swap` skips them): both units leave any session, A starts HOST and B JOIN, B waits for A's name in its list and picks it, both digits are compared and approved (declined if they differ), then it waits for both units to report linked or one to report NOT PAIRED with its reason. Every 0.5 s both units' diagnostics counters go to the log (`kind=diag`), every page change of either screen (`kind=screen`, with the text), every phase with its time (`kind=mark`) and the outcome of each run (`kind=result`: linked, a failure reason such as TIMED OUT, HOST NOT LISTED, NO RESULT).

`phonestest` starts playback with PLAY unless it runs, opens MENU > HEADPHONES, presses CONNECT for the saved headset (a unit without one reports `needs pairing` and exits 2), presses DONE at "can you hear it", and logs the headphone section every second for `--seconds`. The summary: drops, full, early, DMA late, packets and DAC halves a second, pull gaps, encoder gap, render time and load, queue depths, signal.

## Guest full control on the desk

A diagnostics build on both units. A hosts, B joins; every step is a script command and a `screen` of both units. The simulated equivalents are in [`tests/wz_fullctl_test.py`](../../tests/wz_fullctl_test.py) and [`live.md`](live.md#guest-edits-full-control).

1. Pair: on A `nav SESSION HOST`, on B `nav SESSION JOIN` and pick A's name, compare the digits and `tap OK` on both (as `pairtest` does), until B's screen shows TRACKS. Expect: B shows the normal pages (SYNCING until the probe answer arrives), within a second of READY (the probe answer, 250 ms repeat).
2. Layout: on A `nav SESSION`, turn SELECT to LAYOUT. Expect SHARED on new settings, SPLIT 1-4 on a unit whose settings predate LAYOUT (turn K1 to SHARED once).
3. FX, stopped: B `tap FX` (FX opens its family on FILTER 1/2: K1 TYPE, a list of 5 names, K2 CUT), `turn K2 5` away from CUT's nearer end. Expect the value on B at once and on A's FILTER page of the same track; `screen` both. (Turned past its end, TYPE stays where it is: no change to compare.)
4. FX, playing: A `tap PLAY`; repeat 3 the other way (`turn K2 -5`) and listen: both outputs change together.
5. Mute and solo: on B, the MUTE screen as on one unit; mute a track, then solo another. Expect both units to mute the same tracks.
6. Steps, stopped then playing: B `tap SEQ`, `tap F3` (step 1; the white keys F3 .. G5 are the 16 steps). Expect the step on both grids; while playing, both units play the new step on the same pass.
7. Same step on both: both `tap A3` within a second. Expect B to show CHANGED ON HOST once and both grids to agree.
8. Same knob on both: on FILTER 1/2 both `turn K2 4` and `turn K2 -2` at once. Expect equal values on both screens (the track's knobs; the globals hold device settings, e.g. CLOCK is LINK on B).
9. A parameter lock and its clear on B: `tap ENV` (STEPS), on FILTER 1/2 hold a step and `turn K2` (on a SEQ page a held step's K1 is its PROB, not a lock); clear with OCT- while the step is held; `tap ENV` again. Expect the lock mark on both grids, then gone on both.
10. SONG on B: add a row and set its slot. Expect A's SONG page to show the same rows.
11. PERFORM on B: hold FX, press a black key (an effect). Expect the effect on both outputs.
12. Refusals on B: TOOLS, rename, CLEAR ALL. Expect TOOLS ON HOST UNIT, RENAME ON HOST UNIT, HOST UNIT ONLY.
13. SPLIT 1-4 on A (step 2). Expect B to select only tracks 5-8, and an FX turn on track 5 to reach A.
14. Handover with B's edits in flight: B `turn K1 20` on track 5 while A requests track 5 (OVERVIEW). Expect no lost or doubled value; B's grid and A's agree.
15. Link loss: carry B out of range (or shield it) for 3 s while turning K1. Expect, after recovery, both units to agree and no value left pending on B.
16. Project load on A while B turns a knob: Expect B's pending value dropped and B showing A's loaded project.

## Limits

- The emulator runs the firmware but has no radio and no saved project: [`tests/remote_emu.py`](../../tests/remote_emu.py) checks the input and the text on the MENU, SESSION and HEADPHONES pages, and that HOST and JOIN are refused with their message. The pairing page's own text is checked against the simulated radios in [`tests/wifi/guided.py`](../../tests/wifi/guided.py); the host side of the script in [`tests/wifi/remote_test.py`](../../tests/wifi/remote_test.py).
- A headset must be in pairing mode, and someone must listen, for anything that needs a first pairing or a judgement of the sound.
- Ports on Windows are exclusive: close the editor, the installer and `linkdiag.py` first. The script opens each port once.

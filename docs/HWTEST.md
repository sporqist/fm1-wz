# Unattended hardware tests (tools/hwtest)

The release checklist on two FM-1s with nobody at the panels. The scripts drive the units through the remote panel
([`remote-panel.md`](experiments/remote-panel.md), command 0x13) and read results back through the editor protocol
([`web/EDITOR_PROTOCOL.md`](../web/EDITOR_PROTOCOL.md)) and the link diagnostics (0x12). Nothing here was run against a unit
when it was written: the offline tests (below) check the logic against fakes and recorded replies, the first real run is the
first test of the gestures.

## What it needs

- Both units on a `WZ_LINK_DIAG=1` Wi-Fi build, **the same build** (RP_VERSION 4 since the arp merge). Remote panel and
  diagnostics exist only in that build.
- Python 3.9+ with `python-rtmidi` (or Windows' winmm, as `linkdiag.py` falls back to). Close the web editor, the installer,
  `linkdiag.py` and `fm1_remote.py`: MIDI ports are exclusive on Windows.
- Optional, for `sync` and the sound part of `arp`: `pip install sounddevice`, and both units' USB audio inputs visible to
  the computer. Without it those checks are skipped (logged as skipped, not failed).
- A saved headset on the unit for `phones` only.
- The scratch slot (`--scratch-slot A|B|C|D`, REQUIRED by every test that writes a project slot and by `seed-c`; there is no default, and
  the run is refused before any port is opened without it) holds a project you do not mind. Every test backs it up first (sha256 and CRCs
  logged) and restores it afterwards. The other three slots are never written: their record/lock/variation CRC-32s are read before the
  first write and again at the end, and a difference fails the run. If the scratch slot is empty, `run.py seed-c --scratch-slot X --from Y`
  copies A's project into it (only into an empty C).

```
python tools/hwtest/run.py discover          # who is who; edit tools/hwtest/roles.json if it says it cannot assign
python tools/hwtest/run.py preflight
python tools/hwtest/run.py overnight --log-dir D:\hwlogs\night1
python tools/hwtest/run.py soak --dry-run    # any command: print the plan, touch no MIDI port
python tools/hwtest/test_hwtest.py           # the offline tests
```

## Which unit is which

On Windows both units are "WZ FM-1", the inputs are "WZ FM-1 0/1" and the outputs "WZ FM-1 1/2" (the GS Wavetable synth takes
a slot), so a name or an index says nothing. `units.py` (used by every script):

1. **Pairs ports by measurement.** For each FM-1-looking input and output it opens the pair (exclusively, closing it again),
   sends the update handshake (the message every build answers, the installer's) on the output and keeps the pair whose input
   answers. The paired port then gets an editor INFO, which must say Hortator. Other gear (the GS synth, loopMIDI, a port named
   "Update") gets no byte. This is `tools/fm1_ident.py`, the module `tools/fm1_install.py` uses too.
2. **Identifies the unit** from the handshake reply: the product and, from the `ident` build on (release and diagnostics builds
   alike), the flash JEDEC id (A 0x856014, B 0xB36014) and the unit serial (the stock Bluetooth address of the USB serial
   number); from the INFO answer (firmware, protocol minor, capability bits, knob and model counts); and from the diagnostics
   record's radio address, the unit's Bluetooth address (A `f2:0e:cc:24:21:d4`, B `ee:bb:25:b1:31:d2` in
   `roles.example.json`, as the logs of 2026-12-09 show). The address reads 00:00:00:00:00:00 while the radio is down; then, only
   if nothing else says which unit it is (an older firmware without the id), the unit's SESSION > HOST page is opened for a moment
   (what pairing does anyway) and cancelled. An older firmware also keeps the editor silent for 10 s after the handshake, which
   discovery waits out.
3. **Maps A and B** from `tools/hwtest/roles.json` (else `roles.example.json`; `--a-mac`, `--b-mac`, `--a-flash-id`,
   `--b-flash-id` override). A unit has the role whose entry agrees with its ids (flash id, serial, radio address) in every field
   they share. A unit that matches neither or both, or whose ids disagree with the file, is an error, never a guess: the
   leftover role is not given to the leftover unit.

`discover` prints the table: role, input and output port, address, firmware, knob count. `--expect-firmware 1.4.0` and
`--expect-pcount N` pin what the units must report. Both units must agree on every INFO field and on the diagnostics layout
(RP_VERSION itself is not on a wire; equal INFO and a session that reaches `fml=1` is the evidence). A mismatch aborts every
test that needs a session and is reported by `preflight` and `discover`.

## Hands off

The owner may be playing on the units. **The suite never acts on a unit somebody is using.** Before anything is written, tapped,
joined, installed or played, every command that opens the units (all tests, `discover`, `seed-c`) runs a read-only gate
(`handsoff.py`): per unit a few reads of the remote panel's screen about a second apart, the editor INFO and the diagnostics
record. The whole run is refused, having changed nothing, when a unit

- **is playing** (screen `seq` / `play`, INFO `state.playing`),
- **is in a session or a pairing** this run did not create (`linked`, `fml`, `guide`),
- **has a headset streaming or opening audio** (`stream`, `media`, diagnostics `phones.active`),
- **shows panel activity**: a menu is open, a key is held or a knob turns, or the page, transport or link changed while it
  was watched, or
- **cannot be read** (a unit that cannot be shown free is not touched).

There is no last-input time in the diagnostics or the remote panel: `input=`, `notes=` and `turning=` report only what remote
commands injected, not the scan's real keys. A person who touched the panel a minute ago and left a main screen is not seen;
the gate is a floor, not proof. `--units-free` is how the owner confirms the units are free: it lets the run leave a stale
session (and ignore a menu left open). It never overrides a unit that is playing or streaming to a headset.

The run also tracks what it started (`Ownership`): it only stops playback it started itself (PLAY pressed on a stopped unit, or
a guest following a host it started) and only leaves a session it created (`link()`). fullctl step 0 no longer leaves a session
it finds, unless `--units-free`. The cleanup and the silence guard leave anything else exactly as found and log
`left_running_not_ours`. `run.py stop` is the explicit command that stops whatever plays; `overnight` runs it only after a test
was killed on its timeout.

## Silence

Before any PLAY, note key, chord or anything that can render sound, every test runs the guard (`silence.py`) on every unit and
aborts, having played nothing, unless:

- **MENU > AUDIO OUTPUT > ROUTE reads DIGITAL ONLY** and the status line says **ANALOGUE OFF** (speaker and jack muted;
  `wz_panel.c`). `--fix-route` sets it (K1 on the ROUTE row): the only setting the tool ever changes.
- **A connected headset is at volume 0.** The headset volume is **MENU > HEADPHONES > K1 VOLUME** (shown n/127; present only
  while a headset is connected). The guard turns K1 down and reads it back; a headset showing N/A or UNKNOWN (the master sets
  the local mix) cannot be silenced from here and aborts. With no headset there is nothing to lower: DIGITAL ONLY leaves USB
  audio, which goes to the computer.
- Playback this run started is stopped first (stopping what the owner started is not this tool's to do; the hands-off gate
  has refused a playing unit before this point).

The guard runs again after any restart: `Unit.audible_tap()` / `audible_down()`, the only way the tests send PLAY or a note,
refuse unless the guard passed for that unit and its uptime has not gone backwards since. The soak and `phones` re-run it
(`phones` after connecting, before PLAY, since a new connection brings the headset's remembered volume).

## What every test promises

- A pass/fail per check, with the measured values and the limit, as JSON lines in `--log-dir` (default
  `hwtest-logs/<time>/<test>-<time>.jsonl`): `start`, `step`, `check` (`pass`, `measured`, `limit`), `info`, `cleanup`,
  `result`. The soak adds a `sample` line per unit per interval.
- Safe to abort at any time: Ctrl+C, SIGTERM or a closed console run the cleanup: playback the test started stopped and keys released, a session
  the test started left, slot C restored (playback and sessions it did not start are left as found). `run.py stop` does the stopping on its own, without roles, if anything is left.
- **Slot C only.** Tests that edit the project (`fullctl`, `arp`, `sync`) refuse to start if slots A, B or D have unsaved
  changes (cueing C would park them) or C has (`--discard-scratch-edits` (`--discard-c-edits` is the old alias and means slot C) accepts losing those). They then BACKUP_GET C's record,
  lock bank and variations (CRC-32 checked) into `slotC-<role>-<time>/`, cue C, and at the end RESTORE them if C's flash
  copy differs or C shows unsaved edits, then compare the CRC-32 again. No test ever sends SAVE; the only flash write is that
  RESTORE of C's own backup (and `seed-c`, which you ask for, into an empty C).
- Exit code 0 pass, 1 a check failed, 2 skipped or could not start (a unit missing, the hands-off gate, the silence guard, slot C), 130 interrupted.

## The tests

| Test | Proves | Time | Needs |
|---|---|---|---|
| `discover` | ports paired, units identified, roles, firmware agree | 0.5 min | 1 or 2 units |
| `preflight` | the above, the silence guard, remote panel present, slot C readable and clean | 1 min | 2 units |
| `pair` | guided pairing links with equal digits, A hosts then B hosts, `--runs` (3) each; linked, `fml=1` on the guest, times | 4.5 min | 2 units |
| `transport` | PLAY and STOP on each unit alone (3 times, start and stop times); in a session: PLAY on the host, the guest follows within 30 s, STOP on the host stops both; PLAY and STOP on the guest leave the units in agreement (what the guest does is recorded); both role orders | 6 min | 1 unit (the session part needs 2) |
| `fullctl` | steps 1-4, 6-9, 12 of the 16-step desk list ([`remote-panel.md`](experiments/remote-panel.md#guest-full-control-on-the-desk)): LAYOUT reads SHARED; B's FX turn, step, lock reach A and read back identical (DUMP, STEPS_GET, LOCKS_GET on both), stopped and playing; the same step and the same knob on both end equal, B shows CHANGED ON HOST; TOOLS refusal | 7 min | 2 units, slot C |
| `arp` | on a pitched-model track (restored afterwards), KEYS + ARP opens the ARP page (38; 31 is GRIDS) and K1 turns MODE; the arp is not in DUMP, so it is judged by the page and, with audio capture, by a steady onset pattern from a held chord; in a session (selection made before it: a guest refuses SELECT) B's and A's chord sounds on both outputs within the offset and jitter limits | 6 min | 1 unit (the session part needs 2), slot C, audio optional |
| `sync` | in a session both units' USB audio onsets match, median offset, jitter and drift within limits over `--sync-seconds` (60) | 4 min | 2 units, slot C, audio capture |
| `soak` | `--minutes` (15) of a running session: no restart (uptime, boots, crash count), no link drop, host playing >= 99 %, guest >= 95 %; counter deltas logged | 16 min | 2 units |
| `phones` | `--seconds` (300) of the headphone stream at volume 0 per unit: streaming >= 90 % of samples, no drops, full queues, late DMA or splices | 13 min for two | a saved headset, buds on and in range |
| `soak-vec` | CPU exceptions per hour on both units in four phases: idle, the BACKUP_LIST/GET loop, linked idle, linked with the loop; a phase stops at `--max-crashes` (3); each restart logged with its symbolized record and the vector-fault record ([`vecfault.md`](experiments/vecfault.md)); reads only, nothing played | 4 x (`--phase-minutes` + 2) | 2 units, a vecfault-diag build |
| `overnight` | all of the above except `phones` (`--with-phones`), each in its own process, `stop` between them, `--rounds`; `overnight-summary.json` | 45 min a round | 2 units |

Limits for `sync` and `arp` are my choices, not owner numbers: `--max-offset-ms 40`, `--max-jitter-ms 10`, `--max-drift-ppm 100`
(the simulated session's 20 ms mark is the reference for jitter). Two USB audio inputs run on separate clocks, so the absolute
offset is only good to about one capture buffer; jitter and drift are the trustworthy numbers.

## What is not automated, and why

- **Listening** (steps 4 and 11 "both outputs change together", whether a change sounds right): the audio checks see onsets
  and timing, not tone. PERFORM effects (11) are not captured.
- **fullctl steps 5 (mute and solo), 10 (SONG), 13 (SPLIT 1-4), 14 (handover in flight), 16 (project load on A) and the
  rename and CLEAR ALL refusals of 12**: the MUTE and SONG pages are not list pages, so the remote panel sends no text for
  them; the SPLIT track selection and the rename and clear gestures depend on the page; 14 needs the OVERVIEW request timed
  against a turn in flight; 16 needs a second loadable project and hands on A. Step 1's "normal pages, not the shared editor"
  is judged by `linked`, `fml` and the pairing outcome, not by the screen.
- **fullctl step 15 (link loss)**: physical, carry a unit away or shield it.
- **First-time headset pairing** (a headset in pairing mode, someone to judge the sound) and **the reinstall**: a firmware
  update needs the loader and a decision; the tests only re-check silence after a restart.
- **Arp pitch, accent, LATCH, SLIDE, RATE and the chord refresh after a lost packet**: only the MODE knob and onset timing are
  checked; the simulated session test covers the rest.
- **Flash JEDEC and a separate Bluetooth address**: not on any protocol (see above).

## Assumptions to confirm on the first run

These are read from the firmware and manual, not observed: the gestures (ENV then SCL turns KEYS on; ARP then K1 is MODE;
hold SEQ is TOOLS; HOLD a step key and turn K1 makes a lock); that a guest's editor (DUMP, STEPS_GET, LOCKS_GET) shows its
replica of the shared project (the checks compare what moved, so a different baseline does not fail them, but a guest that
shows its personal project would); that K1 on the HEADPHONES page lowers the volume by at least one step a detent; that
`LAYOUT` is a row of the host's SESSION page. A failed check on one of these says which.

## Offline tests

`python tools/hwtest/test_hwtest.py` (115 tests, about 65 s, no device): the hands-off gate on mocked unit states (playing, session, headset,
panel, unreadable, `--units-free`, nothing but reads sent, no write on a busy rig, ownership of playback and sessions); port pairing with the swapped numbering of Windows,
a unit that does not answer, stale sequence numbers, the GS synth receiving nothing; roles by flash id or radio address whatever the port order,
an old firmware without an id (unknown, never the leftover role), a conflicting id, a third unit, a unit from before the arp merge, a different diagnostics layout; the silence verdict and guard on recorded-style
screens (wrong route, status not confirming, headset loud, N/A, will not go down); that nothing audible is sent to an
unverified or restarted unit; the editor codec (pack7 round trip, INFO, state, DUMP, STEPS, LOCKS, backup list, restore
frames); slot C backup, restore, refusals, no SAVE in the sources; onset detection, offsets, drift, jitter and device
identification on synthetic audio, including a pattern at the quiet level the units really put on USB (about -54 dBFS; the
detector's floor was once -41 dBFS and the sync test found 0 onsets) and two capture clocks started 30 ms apart; the log and the cleanup; the diagnostics sample from a recorded reply
(`fixtures/diag_replies.json`); the dry run touching no MIDI; and `run.py transport` end to end on a fake unit, including a
Ctrl+C while it plays.

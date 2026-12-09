# ARP: STEPS source, CHORD, DEST (design, 2026-12-09)

Owner decisions of 2026-12-09, built on the arpeggiator of 1.4.0 (seq.c `arp_*`, bt_arp.c; manual 05-playing "ARP").

## Pages and knobs

- **[[ARP]] always opens the selected track's arpeggiator**, KEYS on or off. Tap again for the next page:
  - **ARP 1/3:** MODE RATE OCT GATE (as before).
  - **ARP 2/3:** SRC CHORD DEST LATCH. SRC `KEYS` / `STEPS`. CHORD shows `-` with SRC KEYS (the keys make the chord); LATCH shows `-` with SRC STEPS.
  - **ARP 3/3:** ACCNT SLIDE (as before).
- **Grids moves to the SEQ button's pages**, right after PATTERN (where SRC picks G-KCK / G-SNR / G-HAT): SEQ cycles STEP, PATTERN, GRIDS 1/2, GRIDS 2/2, MOTION, SONG. Grids keeps every knob and its graph. `FAM_GRIDS` is gone; the PAGES table is reordered (a saved panel view pointing past PATTERN lands one or two pages off once after the update; harmless).

## Data

- `track_t.arp` (packed word, params.c `arp_wget`) grows by three fields, each 0 = the old behaviour: SRC (bit 19, 1 bit: KEYS / STEPS), CHORD (bits 20..23: OCT 5TH MAJ MIN SUS2 SUS4 MAJ7 MIN7 DOM7), DEST (bits 24..27: PITCH L.TUN R.TUN F.CUT T1..T8). Ids `P_ASRC P_ACHORD P_ADEST` follow `P_ASLIDE` (`ARP_NP` 10).
- CHORD set (intervals from the step's note): OCT 0 (the root alone; OCT spreads it), 5TH 0 7, MAJ 0 4 7, MIN 0 3 7, SUS2 0 2 7, SUS4 0 5 7, MAJ7 0 4 7 11, MIN7 0 3 7 10, DOM7 0 4 7 10.
- **CHORD is lockable per step** through the lock bank (lockbank.c), knob id `P_ACHORD` (90; the key's 7-bit id fits). A held step + the CHORD knob locks it, as any lock. `lock_param(id)` = the recordable knobs plus `P_ACHORD`; motion_step skips it (no `p[]` slot); the ISR reads it at the step (`lk_find`). It travels in a session as `LIVE_LOCK`, in the replica and the project's bank like every lock.
- Runtime: `sarp[NTRK]` (an `arp_t` per track for STEPS), one shared beat counter (`sbt`); on each track `adst` / `anote` (the destination an own-engine DEST holds and the arp note over the root it plays).
- One note player: `arp_step` plays the notes of both kinds (`a->steps` tells them apart: a STEPS one logs to `sarp_log`, never sets `key_nt`, never records).

## Timing (STEPS)

- A track's step that **fires** (on, not a TIE, PROB / condition / FILL passed, the track not following Grids, not held by REPEAT STEP) starts an arpeggio over CHORD from the step's note (its lock, else the track's CHORD). An accented step's arpeggio plays accented; RATCH is not used on a STEPS track.
- **Length: the step, extended by TIEs.** The arpeggio runs from the step's hit until the track's next step begins; a TIE step lets it run on (as TIE holds a note); a rest or a skipped step ends it and starts nothing. This is the existing gate/TIE rule applied to the whole arpeggio. GATE still shapes each arp note.
- Notes sit on the same grid as a KEYS arp (RATE from the beat, SWING for 1/8 1/16 1/32). The first note plays at the step's hit (also a NUDGEd one); a step that falls on a grid point plays its first note there, and a hit less than a quarter arp step before a grid point counts as that point (no second note right after it). Pattern place `i` = arp step N - N at the hit; RND rolls (run, track, N) as today.
- MODE, RATE, OCT, GATE, ACCNT, SLIDE as for KEYS; PLAYD = UP (a chord has no pressed order). LATCH is KEYS-only.
- **No feedback:** a STEPS arp never records (live record writes arp notes only for SRC KEYS, DEST the track's own pitch).
- Runs only while playing (steps fire only then); STOP, PLAY, a session begun or ended end every STEPS arpeggio.
- Block order: KEYS arps, the steps (which start STEPS arpeggios), the STEPS arps' grid, Grids.

## DEST

| DEST | What the arp note drives | Mapping (checked per engine) |
|---|---|---|
| PITCH (default) | the track's note, as before | every engine: TUNE + note in semitones (`dm_tune`: `inc_tune` = 2^(s/12); SAMPLE `smp_go`; SKIN `qnote_inc`; METAL/HATS filters CUT_ST per semitone); a drum's note +-24 |
| L.TUN | the sample LAYER's pitch | LAYER TUNE + note, semitones (`smp_go`), +-24 |
| R.TUN | the RESON's tuning | the ring follows the note 100 % (1/256 semitone units, `reson_key`'s glide), whatever KEYF says |
| F.CUT | the FILTER's cutoff (key tracking) | CUT + note x 299 cutoff units: the cutoff table is exponential (30 Hz..16 kHz over 0..127 << 8, 299.07 units a semitone), so an interval is its frequency ratio to < 0.1 %. No knob quantisation: the offset is below the knob's resolution |
| T1..T8 | another track's pitch | that track's PITCH mapping |

- With L.TUN, R.TUN, F.CUT every arp note still hits the track, at the arpeggio's root (STEPS: the step's note; KEYS: the chord's lowest), and the note moves only the destination; the offset holds until the next arp note (cleared when MODE goes OFF or DEST changes).
- Not offered: MFRQ, RATIO, BEND, PUNCH and the like (linear or listed values, no semitone mapping). Turning DEST skips the track's own T-entry (that is PITCH).
- **T4 driven from T1 (DEST T4):** T1's arpeggio plays T4's sound at the arp notes; T1 itself sounds nothing for those steps. **T4's own steps play on as usual**; an arp note and a T4 step share T4's voice (the later one wins, as a live hit does). To hear only the arp, leave T4's steps empty or mute them per step. T1's MUTE / SOLO gate its arpeggio (a silent T1 starts none); T4's MUTE silences what plays on T4. GATE / SLIDE follow T4's engine.

## Session

- STEPS arps follow from the pattern, the locks, the settings and the shared transport: every unit computes the same notes at the same ticks, nothing new goes on the air. The KEYS path (`arp_due`, LIVE_ARP, the 500 ms refresh) is untouched; the settings words and the CHORD locks travel as before (LIVE_KNOB, LIVE_LOCK, replica).
- A guest's tracks with SRC STEPS play identically on both units (tests/wz_arp_session_test.py). KEYS stays refused on a guest.
- **Guest KEYS later:** the guest's keys would make its chord as today (`akb` -> `arp_link_out` -> LIVE_ARP to the host, stamped and applied at the tick on both), so no new wire format is needed: what is missing is letting a guest enter KEYS mode and routing its key presses into `arp_key_on` instead of refusing them.

## Project format

- `xp5[NTRK][3]` in the record's reserved area (after `xp4`), SRC CHORD DEST as offsets from their defaults; 0 in every older record: SRC KEYS, CHORD OCT, DEST PITCH. Same magic (FDRG), as xp2..xp4 were added. An older firmware ignores xp5.
- A CHORD lock in a lock bank makes an older firmware refuse that slot's bank (its `lk_valid` knows no id 90): the locks of such a project are lost there. Owner to decide whether that matters before release.

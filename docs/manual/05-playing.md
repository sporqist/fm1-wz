# Playing and recording
<!--blurb: KEYS, ACID, live record, step record, REC ALL, mutes, PERFORM and parameter locks.-->

## KEYS: the keys as a keyboard

Tap [[SEL]]: the 27 keys play the selected track chromatically. [[OCT-]] / [[OCT+]] set the octave, -2 to +2. Drum tracks play their sound transposed (C4 plays as tuned); ACID plays a bass line.

- With KEYS on, [[OCT-]] / [[OCT+]] are the octave. LAYER (from EDIT) and the LFO pages' RATE MODE need KEYS off.
- On the STEP page the bank stays on [[KNOB 1]]; on TRACKS the OCT buttons remain the bank.
- TRACKS, COMP, NAME, the menu, PERFORM (FX held), the MUTE screen (GLO held), the step TOOLS (SEQ held) and the cue map (SAVE held) keep their own key jobs.
- KEYS notes send **no MIDI out**. An ACID note (or a tied chain) longer than 5.5 s is cut, a safety limit.
- [[ENV]] turns KEYS off, and [[SEL]] turns STEPS off.

## Notes on steps

Every step holds a note. Drum tracks play their steps transposed from C4 (C4 plays as tuned). A step you turn on with the white keys takes the last KEYS note on an ACID track, or C4 on a drum (the last note resets on LOAD and on clearing the pattern). On an ACID track the STEP page is a **piano roll** and the note shows in the footer.

## ACID: the 303-style bass

ACID is a bass voice: a saw or square into a resonant 24 dB filter, with accent, slide and tie. Its knobs: **TUNE DECAY CUTOF RESO ENVMD ACCNT WAVE GATE**.

- Up to **two tracks** can be ACID (`ACID: 2 TRACKS MAX`). A loaded project keeps ACID on its first two ACID tracks; the others come back as their power-on kit drum.
- On ACID tracks a step can be a **TIE** (the note continues into the next step) or a **SLIDE** (legato glide).
- ACID's SOUND page shows its filter and the note's shape. A held ACID note is the last voice to be stopped when the CPU is overloaded.

## ARP: the arpeggiator

[[ARP]] opens the selected track's arpeggiator, with KEYS on or off (Grids lives on the SEQ pages now, after PATTERN). Tap it again for the next page; after 3/3 it comes back to 1/3.

- **ARP 1/3: MODE RATE OCT GATE.** **MODE** turns it on: OFF, UP, DOWN, UP-DN (up and down, the top and bottom notes once), PLAYD (in the order pressed) or RND. **RATE**: 1/4, 1/8, 8T, 1/16 (the default), 16T, 1/32. **OCT**: the chord over 1 to 4 octaves. **GATE**: TRK (the track's own note length) or 10 % to 100 % of an arp step.
- **ARP 2/3: SRC CHORD DEST LATCH.** **SRC** is where the chord comes from: **KEYS** (the default: the keys you hold) or **STEPS** (the track's own steps, below). **CHORD** (STEPS only) is the chord built on each step's note: OCT (the note alone), 5TH, MAJ, MIN, SUS2, SUS4, MAJ7, MIN7 or DOM7. **DEST** is where the notes go (below). **LATCH** (KEYS only) ON keeps the chord playing after you let go; a chord pressed while no key is held replaces it, a key added while one is held joins it; a latched chord plays on with KEYS off, MODE OFF ends it. The knob that does not apply shows `-`.
- **ARP 3/3: ACCNT SLIDE.** **ACCNT**: OFF, 1ST (the first note of each pass), every 2ND, 3RD or 4TH note, or RND. **SLIDE**: OFF, every 2ND, 3RD or 4TH note, ALL or RND.
- **Playing it.** Hold up to 8 keys: they are the chord, played one note at a time. While the sequencer plays, the notes fall exactly where a step of a track at that RATE falls (SWING included for 1/8, 1/16, 1/32; on an external MIDI clock too), and a chord pressed just after a grid point starts at once. Stopped, the arp starts with the first key and runs at the tempo.
- **Any track.** An ACID track plays the notes as a bass line (ACCNT is its accent, SLIDE its glide, GATE its note length). A drum or SAMPLE track plays them transposed, as its KEYS notes: ACCNT is the velocity (127 against 96), and GATE sets a SAMPLE's sustain when its SUS is on. Drums have no note length or glide and just retrigger; their GATE and SLIDE columns stay empty.
- **Recording.** On an armed track, while playing, each arp note goes into the nearest step (QUANT) with its note, as a KEYS note does: one note a step, so a 1/32 arp on a 1/16 track records every other note.
- **The page** shows the sounding note, the chord, `HELD` or `LATCHED` (SRC STEPS: `PLAYS THE STEPS` and the CHORD), and one pass of the pattern with the current note marked.
- The settings are saved per track in the project; projects from before load with ARP OFF, SRC KEYS, CHORD OCT and DEST PITCH. One KEYS chord plays at a time, on the track it was pressed on (selecting another track and pressing keys ends it). In a shared session each player has a KEYS arp of their own, and both units play the same notes at the same steps; starting or ending a session ends the arps.

### Arpeggiating the pattern: SRC STEPS

Set **MODE** to anything but OFF and **SRC** to **STEPS**, then press [[PLAY]]: every step of the track that plays starts an arpeggio over **CHORD**, built on that step's note.

- **How long.** An arpeggio runs from its step until the track's next step begins: with RATE 1/16 that is one note on a 1/16 track, four on a track whose PATTERN DIV is 1/4. A **TIE** step lets it run on through that step, the pattern going on where it was; a rest, or a step its PROB or condition skips, ends it and starts nothing. A held note longer than one step: use TIE.
- **Timing.** The notes sit on the same grid as a KEYS arp at that RATE (SWING too); the first one plays with its step. A NUDGEd step's arpeggio starts with it.
- **What applies.** MODE, RATE, OCT, GATE, ACCNT and SLIDE as with KEYS (PLAYD plays UP). An accented step plays its whole arpeggio at 127. PROB, conditions, FILL, mutes and solo gate the step and its arpeggio as they gate a plain step. RATCH is not used. LATCH does not apply.
- **CHORD per step.** In STEPS (ENV), hold a step on ARP 2/3 and turn **CHORD**: that step uses its own chord (a parameter lock), the others the track's. Clear it as any lock (hold the step, tap [[OCT-]]). A firmware older than this one refuses a project whose locks include a CHORD lock and loads it without its locks.
- **Nothing is recorded.** The steps make the arpeggios; armed and playing, the arpeggios never write back into the steps. KEYS go on playing the track as without the arp.
- **Only while playing.** Stopped, a STEPS arp is silent; STOP ends it.
- **In a session** a STEPS arp comes from the pattern, its locks and its settings alone, so both units play it alike on any track, the host's or the guest's, with nothing extra on the air. (The guest still cannot play a KEYS arp: KEYS on the guest stays refused.)

### DEST: where the notes go

- **PITCH** (the default): the notes are the track's notes, as before.
- **L.TUN**: the track is hit at the chord's root (a STEPS arp: its step's note; KEYS: the lowest key) and the arp's notes move its LAYER's TUNE instead, semitone for semitone: the layer plays the arpeggio over the main sound's root.
- **R.TUN**: the same on RESON's TUNE, semitone for semitone whatever KEYF is (KEYF still adds the root's share).
- **F.CUT**: the same on the FILTER's CUT, a semitone of cutoff for each semitone (the cutoff's frequency moves by the notes' ratios, within 0.1 %).
- **T1 to T8**: the notes play on another track, with its sound, its GATE and SLIDE (its model decides which apply), its voices. This track stays silent; its MUTE and SOLO still gate the arpeggio, and the other track's MUTE silences it. The other track's own steps play on beside it, sharing its voices (the later note wins a voice). The track's own entry is skipped (its own pitch is PITCH).
- With L.TUN, R.TUN or F.CUT the last note's offset stays until the arp's next note; MODE OFF or another DEST takes it back. An arp with a DEST other than PITCH records nothing.

## Live recording

- **Arm one track.** On TRACKS, a [[REC]] tap arms or disarms the selected track (`T3 REC ARMED` / `T3 REC OFF`).
- **REC ALL.** On every other page a [[REC]] tap is REC ALL: every track armed (`REC ALL`, the REC LED lit). Each white track key then plays and records its own track wherever the keys play tracks (HOME, SOUND, FX, TRACKS...). KEYS, step record and knob motion stay the selected track's.
- **Ending REC ALL.** A [[REC]] tap off TRACKS ends it and arms again the tracks armed before (`T3 REC ARMED`, or `REC OFF` if none). On TRACKS it ends it with the selected track armed.
- **REC never starts the transport.** [[PLAY]] does; an armed track records once playing.
- **What gets written.** A key writes a step as QUANT says (the nearest step by default; see Sequencer). A key held into later steps writes TIEs; a legato overlap writes a SLIDE (TIE and SLIDE on ACID tracks only).
- **MIDI notes** into an armed track while playing are recorded, with their pitch on ROUT SEL and TRACK.
- **Motion.** Knob turns on an armed, playing track are recorded as MOTION (see below).
- While a song plays or is armed, REC says `STOP TO EDIT`. REC ALL is not saved in projects.

## Step record

Start in KEYS mode, on the STEP page, with the transport **stopped**, by a [[REC]] tap. The cursor starts at the bank's first step and the top bar shows `STEP REC nn`.

| Knob | Sets |
| --- | --- |
| **KNOB 1** | STEP (cursor) |
| **KNOB 2** | NOTE |
| **KNOB 3** | TIME: NOTE / TIE / REST |
| **KNOB 4** | FLAG: - / ACC / SLD / A+S |

[[EDIT]] writes a rest. A [[REC]] tap, [[PLAY]] or leaving the page ends step record.

## Clearing with REC

Hold [[REC]] on a SEQ page: **CLEAR TRACK**. On SONG: DELETE ROW / CLEAR SONG. Hold [[REC]] (0.4 s) on any other page to play a **fill** while you hold it (`FILL` on top).

## Mutes and solo

Hold [[GLO]]: the **MUTE screen**, up while GLO is held (a quick tap opens GLOBAL instead; a key pressed while GLO is down opens the screen at once).

| Key | Does |
| --- | --- |
| white F3 to F4 | toggle the mute of tracks 1 to 8 |
| black F#3 to A#4 | **solo** tracks 1 to 8 (several at once; their LEDs lit while soloed) |
| C#5 (top C#) | `MUTE: NOW` |
| D#5 (top D#) | `MUTE: NEXT BAR` |
| F#5 | solo mode: **TGL** (a tap solos / unsolos) or **MOM** (soloed only while the key is held, also after GLO is let go); kept over power-off (`SOLO: TOGGLE` / `SOLO: MOMENTARY`) |
| G4 | MIDI LEARN on / off |

- The eight tracks are boxes: **filled = heard, outline = muted, half filled = hushed by a solo elsewhere**, an **S** in the corner of a soloed box; each with its number and model, and under it the key.
- `MUTE: NEXT BAR` (the same setting as GLOBAL 3/7 MUTE): a mute made while playing blinks, then lands on the next downbeat. It also works while following an external clock. A muted COMP source fades out just before the bar's first hit.
- Solo itself is not saved (INIT and power-on clear it); mutes stay as they are under a solo. It is the same solo state the SMC-Mixer uses.
- While the screen is up the keys play nothing and the knobs and other buttons rest, [[PLAY]] aside. Let go of GLO to return.

## PERFORM

Hold [[FX]] for the PERFORM screen (it shows T1 to T8 and the four repeat rates).

| Keys | While held |
| --- | --- |
| **F#3, G#3, A#3** | REPEAT 1/8, 1/16, 1/32 of the whole mix |
| **C#4, D#4, F#4, G#4, A#4** | REVERSE, TAPE STOP, LPF sweep, HPF sweep, FREEZE |
| **C#5, D#5** | OCT UP, OCT DN |
| **white F3 to F4** | **REPEAT STEP** of tracks 1 to 8 (below) |
| **D5, E5, F5, G5** | the REPEAT STEP rate: 1/4, 1/8, 1/16 (power-on default), 1/32 (a tap picks it; the chosen one is lit; not saved) |
| G4, A4, B4, C5, F#5 | nothing |

The buffer effects (repeat, reverse, tape, freeze, octave) are the last pressed one playing; letting it go returns to the one held before. Repeat and reverse start on the next 1/16. A repeat or reverse longer than the loop at the tempo does nothing (shown dimmed).

The four knobs become the macros:

| Knob | Macro |
| --- | --- |
| **KNOB 1** | FILTER (left LPF, right HPF; 0 at centre) |
| **KNOB 2** | CRUSH |
| **KNOB 3** | THROW (sends the dry mix into the delay and reverb) |
| **KNOB 4** | DEPTH (buffer-effect level; shimmer while OCT UP / DN plays) |

While the PERFORM screen is up the knobs are only these, and [[SELECT]] turns no page under it. **The knob effects stay on** after FX is released and on every page; the top bar shows an amber `FX` while any is on. Turn them back to 0 on the PERFORM screen to switch off; TOOLS `INIT*` switches them all off. They are never saved. The buffer effects stop when their key is released. MENU PERFORM HOLD / PAGE: PAGE keeps the screen up after FX is released.

### REPEAT STEP

Hold [[FX]], then hold a track key (F3 = track 1 ... F4 = track 8): the track plays the step it was on, again and again at the rate, while its own steps pause. The repeat plays the step's note, loud when the step has an accent; a step that is off, a TIE or a Grids track repeats the track's last note (no PROB, no RATCH). Let go and its pattern carries on in time as if it had played all along.

While playing, the repeats land on the grid of the rate (following swing, the tempo and an incoming MIDI clock), the first on the next grid point; while stopped they start at once at the tempo. Several tracks can repeat together. A change of rate while repeating takes over at the next grid point. The repeats are drum hits from the sequencer, so the master effects work on top of them. *If you used FX plus a white key to mute a track in an older version, use the MUTE screen instead.* A controller button learned to a PERFORM mute now holds that track's REPEAT STEP.

## ENV and parameter locks

[[ENV]] toggles **STEPS / TRACKS** (on its release). In STEPS the LED is lit and a padlock shows in the top bar; the white keys are the selected track's steps on **every page** (HOME, EDIT, FX, LFO, COMP, TRACKS armed...), tapped and held as on SEQ. Hold [[ENV]] and press [[OCT+]] / [[OCT-]] for the next / previous bank. [[OCT+]] held plus a step toggles its accent. Finger drumming needs TRACKS. Off at power-on.

### Locking a step

In STEPS, on any page whose knobs MOTION can record (HOME's macros, TRACKS' LEVEL and PAN, SOUND, LAYER, FX, INSERT and SRR, SLICER, RESON, FILTER, a SAMPLE's ATK SUS REL LOOP PLAY, the LFOs' RATE MORPH DEPTH, the DEST slots' DEPTH), **hold a step and turn a knob**: that step plays its own value for that knob, and the next step plays the knob's value again. An LFO on the knob modulates round the locked value.

- The top bar says `LOCK STEP 5` while a step is held; the knob cells show that step's values (a locked one inverted).
- Knobs MOTION cannot record (MODEL, FILTER TYPE, INSERT TYPE, RESON MODEL, an LFO's WAVE, DEST, SRC) do nothing while a step is held.
- Hold the step and tap [[OCT-]] to clear its locks on this page's knobs (`STEP 5 LOCKS CLEARED`); hold [[OCT-]] 0.6 s to clear all its locks (`STEP 5 ALL CLEARED`).
- A step turned off keeps its locks for when it is on again. In STEPS the footer underlines each locked step.
- Locks and MOTION share **1024 events per project** (`LOCKS FULL`). Locks always play; MOTION's PLAY and CLEAR apply to recorded motion only.
- STOP, a model change, a MIDI LEARN CC and a preset SAVE use the knob's own value, never a lock's. Each SONG row plays its own project's locks.

## MOTION

Knob turns are recorded per step while a track plays, and played back with the pattern: up to 1024 events per project (shared by the 8 tracks and the locks). SEQ's MOTION page shows the selected track's MOTION (recorded events) and LOCKS counts, with PLAY and CLEAR.

/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
 * Drum machine fork: 2026 DEADACTIVE */
/* Drum sequencer and input. 8 tracks x 64 steps (hit / accent / PROB / RATCH), per-track length, division and swing.
 * The 8 white keys F3..F4 hit tracks 1..8; MIDI notes play by GLO ROUT (midi_block): NOTE, those on the drum channel
 * hit every track whose NOTE matches; SEL, the selected track, pitched; TRACK, channel 1..8 track 1..8, pitched (upstream
 * Felucca's ROUT SEL / CH1-4, for 8 tracks); an armed track records hits into the nearest step while playing. Runs in the audio ISR
 * before each block (events_block). Grids (grids.c) runs on its own 1/32 clock and plays the tracks whose SRC
 * is one of its channels. KEYS (seq_mode 3): the keys play the selected track chromatically (keys_on). */
static volatile uint8_t transport_req;   /* 1 start, 2 stop (from the UI) */
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
static volatile uint8_t session_quiet;
static int ws_owned(unsigned track, int guest);
/* Audio IRQ only reports an input rejection. The foreground shows it. */
enum { MIDI_GUEST = 1, MIDI_PEER, MIDI_FX, MIDI_FULL, MIDI_ASSET };
static volatile uint8_t midi_refused;
static int midi_session_role(void); /* -1 guest/transition, 0 local, 1 host */
static int midi_track_ok(unsigned k)
{
    if (ws_owned(k, 0)) return 1;
    midi_refused = MIDI_PEER;
    return 0;
}
#endif
static volatile uint8_t fill_on;         /* REC held off SEQ (ui_input.c rec_fill): FILL steps play, !FILL ones not */
static volatile uint8_t panic_req;       /* bit per track: cut its voices */
#if FELUCCA_BLE
static void bt_midi_out_isr(uint32_t pkt); /* bt_midi.c: what goes to USB MIDI out, to the BLE device too */
#define CLK_LINK 4u                       /* G_CLOCK LINK: FM-Link's follower (bt_fml.c) */
static void bt_fml_block(uint32_t n, uint32_t *seq_n);   /* bt_fml.c: FM-Link, CLK INT (leads) / LINK (follows) */
static void bt_fml_adv(void);                           /* .. a MIDI clock's leader: the clock's pulses */
#define CLK_FOLLOWS() (song.g[G_CLOCK] && song.g[G_CLOCK] != (int16_t)CLK_LINK)   /* a MIDI clock (LINK: its own
                                                                                    * clock, held on the leader's) */
#else
#define CLK_FOLLOWS() (song.g[G_CLOCK])
#endif
static uint32_t kb_prev;
/* QUANT (GLOBAL 3/7, spec 2026-10-31 §2): where live recording puts a hit (rec_hit); a device setting (the settings
 * record's palette bits 16..17, project.c), main writes, the ISR reads */
enum { QUANT_16, QUANT_8, QUANT_32, QUANT_OFF, QUANT_N };
static volatile uint8_t rec_quant;
/* live recording (the keys, MIDI notes, the SMC: rec_hit) while the web editor restores (editor_backup.c ed_restoring,
 * ED_RESTORE_LOCK: felucca.c, the editor's host tests): nothing recorded, the hits only play, as the device's other
 * edits are refused meanwhile (ui.c ui_locked) */
#ifdef ED_RESTORE_LOCK
static int ed_restoring(void);
#define REC_LOCKED() ed_restoring()
#else
#define REC_LOCKED() 0
#endif
#define MIC_DUE 1u                               /* track_t.mic (MICRO, seq_tick): the playing step's late hit to come */
#define MIC_EARLY 2u                             /* .. step mic_idx's early hit played (the step before it playing) */
static volatile uint32_t mute_mask;   /* main: GLO's bit while the MUTE screen may take keys (ui_input.c glo_input), SAVE's
                                       * while the cue map may (cue_input), 0 = none; armed before the button is pressed
                                       * (a key struck with it is the screen's) */
static volatile uint32_t kb_mute;     /* ISR: the keys held that are the MUTE screen's (pressed with GLO) */
static volatile uint32_t kb_mute_hit; /* ISR -> main: those presses, until the UI takes them */
static volatile uint32_t kb_mute_up;  /* ISR -> main: their releases (SOLO MOMENTARY: ui_input.c mute_ups) */
static volatile uint8_t ml_keys;      /* main: MIDI LEARN is on (ui_learn.c): a PERFORM layer key picks its effect */
static volatile uint32_t ml_kb_hit;   /* ISR -> main: those presses (no effect played), until the UI takes them */
/* key index (0 = F3, the lowest key) of the white keys F3 G3 A3 B3 C4 D4 E4 F4 -> tracks 1..8 */
static const uint8_t KEY_TRK_KEY[NTRK] = {0, 2, 4, 6, 7, 9, 11, 12};
#define KEY_LEARN 14u                    /* G4, the first white key above F4: MIDI LEARN on the MUTE screen (ui_learn.c) */
/* the STEP grid: steps 1..16 of a bank on the 16 white keys F3 G3 A3 B3 C4 D4 E4 F4 G4 A4 B4 C5 D5 E5 F5 G5
 * (key index from F3); the black keys do nothing there */
static const uint8_t STEP_KEY[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};

static uint32_t trk_index(const track_t *t) { return (uint32_t)(t - trk); }
static uint32_t drum_ch(void) { return (uint32_t)clamp(song.g[G_DRCH], 1, 16) - 1u; }

/* a division (N_DIV id) as num / den beats: ids 0..5 are 1 / DEN (fx.c), the slow ids 6..9 are 2, 4, 8, 16 beats.
 * A step's period carries the remainder of the one before (rem < den), so den steps last exactly num beats: no
 * division drifts against another, or against an external clock (each 1/16 at 120 BPM: 5512, 5513, 5512, 5513) */
static uint32_t div_num_den(uint32_t div, uint32_t *den)
{
    if (div >= 6u && div < 10u) {
        *den = 1u;
        return 1u << (div - 5u);
    }
    *den = DIV_DEN[div % 6u];
    return 1u;
}
static uint32_t div_period(uint32_t div, uint32_t rem)
{
    uint32_t den, num = div_num_den(div, &den);
    return (beat_samples() * num + rem) / den;
}
static uint32_t div_rem_next(uint32_t div, uint32_t rem)
{
    uint32_t den, num = div_num_den(div, &den);
    return (beat_samples() * num + rem) % den;
}
/* the length of the step played as number cnt since PLAY: SWING (the track's + the global) makes the
 * even steps longer and the odd ones shorter, so every odd step starts late. Counted from PLAY, not from
 * the step index, so a pattern of any length (1, 3, ...) keeps the long / short pairs on the bar. */
static uint32_t step_samples(const track_t *t, uint32_t period, uint32_t cnt)
{
    int32_t sw = track_swing(t) * (int32_t)div_samples((uint32_t)t->p[P_SDIV]) / 250;
    return period + (uint32_t)(((cnt ^ t->seq_par) & 1u) ? -sw : sw);
}

/* Grids' clock: one Grids step per 1/32, counted on the 1/16 grid exactly as a 1/16 step track (no track swing)
 * counts its steps: the global swing makes every other 1/16 long; the even 1/32 plays at the 1/16, the odd one at
 * its half. So a tempo change keeps Grids on the step tracks' 1/16s, and no Grids step is ever skipped (the chaos
 * sequence stays the original's). */
#define MUTE_LEAD 256u   /* samples ahead of the bar: the COMP source mute fade (5 ms) and a declick end there */
static struct { uint32_t pos, cnt; uint8_t half, rem, at; } gclk;   /* samples into the 1/16, 1/16s since PLAY, odd 1/32
                                                                      * done; at: a 1/16 started this block (perform.c) */
/* REPEAT STEP (perform.c, the PERFORM layer's track keys): on, the tracks repeating (their steps paused); free, those
 * free-running (stopped), at fpos samples since their last hit; nt / vel, the sound each repeats */
static struct { uint8_t on, free; int8_t nt[NTRK]; uint8_t vel[NTRK]; uint32_t fpos[NTRK]; } rp;
static uint32_t grids_l16(uint32_t cnt)
{
    uint32_t p16 = div_period(2u, gclk.rem);
    int32_t sw = song.g[G_SWING] * (int32_t)div_samples(2u) / 250;
    return p16 + (uint32_t)((cnt & 1u) ? -sw : sw);
}

static void grids_fire(void)                        /* one Grids step: the tracks on a channel that fired play */
{
    uint32_t bits = grids_step(), i;
    for (i = 0; bits & 7u && i < NTRK; i++) {       /* accent 127, else 96; not a track REPEAT STEP holds */
        uint32_t ch = (uint32_t)trk[i].p[P_SRC];
        if (ch >= 1u && ch <= 3u && ((bits >> (ch - 1u)) & 1u) && !((rp.on >> i) & 1u))
            drum_hit(&trk[i], ((bits >> (ch + 2u)) & 1u) ? 127u : 96u);
    }
}

static void rep_grid(uint32_t cnt, uint32_t half);   /* REPEAT STEP on the grid (below) */

static void grids_tick(uint32_t n)
{
    if (!song.playing)
        return;
    gclk.pos += n;
    for (;;) {
        uint32_t l16 = grids_l16(gclk.cnt);
        int start = gclk.pos == 0x7FFFFFFFu + n;    /* PLAY: the first 1/16 starts in this block */
        if (!start && !gclk.half && gclk.pos >= l16 / 2u) {
            gclk.half = 1;                          /* the odd 1/32 */
            grids_fire();
            if (rp.on)
                rep_grid(gclk.cnt, 1);
            continue;
        }
        if (gclk.pos < l16 && !start)
            break;
        if (!start)
            gclk.rem = (uint8_t)div_rem_next(2u, gclk.rem);
        gclk.pos = start ? (CLK_FOLLOWS() ? gclk.pos - 0x7FFFFFFFu : 0) : gclk.pos - l16;   /* (as seq_tick) */
        gclk.cnt++;
        gclk.half = 0;
        gclk.at = 1;
        if (!(gclk.cnt & 3u)) {                     /* METRO (fx.c metro_block): a quarter, the bar's first accented */
            metro.due = gclk.pos + 1u;
            metro.adv = n;
            metro.bar = !(gclk.cnt & 15u);
        }
        grids_fire();                               /* the even 1/32, on the 1/16 */
        if (rp.on)
            rep_grid(gclk.cnt, 0);
    }
}

/* perform.c: 1 when a 1/16 of the Grids clock started in this block (read once a block, then cleared) */
static uint32_t seq_16th(void)
{
    uint32_t a = gclk.at;
    gclk.at = 0;
    return a;
}

/* PROB of step s coming up on track t (LEN len): 100 % plays; a percentage plays when the track's next random
 * number is below it; A/B when loop mod B = A - 1 and 1-SHOT on loop 0, loop = steps since PLAY / LEN; FILL while a
 * fill is held, !FILL while none is */
static int step_plays(track_t *t, const step_t *s, uint32_t len)
{
    uint32_t c = s->cond, loop = t->seq_cnt / (len ? len : 1u), a, b;
    if (!c)
        return 1;
    if (c < COND_1SHOT) {
        t->rng = t->rng * 1664525u + 1013904223u;
        return ((t->rng >> 16) * 100u >> 16) < (c - 1u) * 5u;
    }
    if (c == COND_1SHOT)
        return loop == 0u;
    if (c == COND_FILL || c == COND_NFILL)            /* (spec 2026-10-26) */
        return (c == COND_FILL) == (fill_on != 0u);
    cond_ab(c, &a, &b);
    return loop % b == a - 1u;
}

static const step_t *seq_steps(const track_t *t);   /* song.c: a song's row, else the track's own */
#if WZ_WIFI_SESSION
static const step_t *we_played(const track_t *t, const step_t *s);   /* bt_edit.c: a guest's held step */
#define seq_played we_played
#else
#define seq_played(t, s) (s)
#endif

/* ACID's GATE knob: 10..100 % of len (samples) */
static uint32_t acid_gate_len(const track_t *t, uint32_t len)
{
    return len / 100u * (10u + (uint32_t)clamp(t->p[P_E0 + 7], 0, 127) * 90u / 127u);
}

/* drum_core.c drum_hit: a hit no step drives (MIDI, the keys, Grids) of a gated model closes its gate after GATE of
 * the track's step at the tempo now, as a step's note does (ACID_LIFE stays the backstop) */
static uint32_t hit_gate_len(const track_t *t)
{
    return acid_gate_len(t, div_period((uint32_t)t->p[P_SDIV], 0));
}

/* dm_sample.c: a SAMPLE hit's gate, one step of the track at the tempo now (a block more: a TIE step at the step's end
 * finds it open) */
static uint32_t smpl_gate_len(const track_t *t) { return div_period((uint32_t)t->p[P_SDIV], 0) + CTL; }

/* the gate of the voice the track's model started closes now (its release); gate_n 0 */
static void acid_gate_off(track_t *t)
{
    const dmodel_t *m = &DMODELS[t->model % NMODELS];
    t->gate_n = 0;
    if (m->gate && t->v[0].active)
        m->gate(t, &t->v[0], 0);
}

/* REPEAT STEP: track k's hit (as drum_hit, at its note and velocity; a gated model's gate closes after GATE) */
static void rep_hit(uint32_t k)
{
    track_t *t = &trk[k];
    drum_play(t, rp.vel[k], rp.nt[k]);
    if (trk_model(t)->gate) {
        t->gate_n = hit_gate_len(t);
        t->slide_in = 0;
    }
}

/* REPEAT STEP, the press: the sound of the step under the playhead (its note, 127 with an accent else 96; PROB and
 * RATCH not looked at); a step off, a TIE, a track following Grids: the last note it played at 96. Its roll stops, a
 * gate its steps held closes (they are paused) */
static __attribute__((noinline)) void rep_take(track_t *t, uint32_t k)
{
    uint32_t len = t->p[P_SLEN] > 0 ? (uint32_t)t->p[P_SLEN] : 1u;
    const step_t *s = seq_played(t, &seq_steps(t)[t->seq_idx % len]);
    int on = !t->p[P_SRC] && s->on && !s->tie;
    rp.nt[k] = (int8_t)(on ? clamp(s->nt, NT_MIN, NT_MAX) : t->nt);
    rp.vel[k] = (uint8_t)(on && s->acc ? 127u : 96u);
    t->rat_n = 0;
    if (t->gate_n == GATE_HELD)
        acid_gate_off(t);
}

/* REPEAT STEP, each block after the keys and MIDI, before the steps (events_block): the tracks whose key (or learned
 * button) is held, PERFORM on (perf_kill: none). Stopped: free-running at the tempo, the first hit at once (a track
 * held over STOP: a period after it); playing, the grid's (rep_grid). n: the block */
static __attribute__((noinline)) void rep_keys(uint32_t n)
{
    uint32_t want = perf_kill ? 0u : (perf_held >> PF_T1) & 0xFFu, nw = want & ~(uint32_t)rp.on, k, per;
    rp.on = (uint8_t)want;
    for (k = 0; k < NTRK; k++)
        if ((nw >> k) & 1u)
            rep_take(&trk[k], k);
    if (song.playing) {
        rp.free = 0;
        return;
    }
    per = beat_samples() >> perf_rate;              /* 1/4 1/8 1/16 1/32 of the beat */
    for (k = 0; k < NTRK; k++) {
        if (!((want >> k) & 1u))
            continue;
        if ((nw >> k) & 1u) {
            rep_hit(k);
            rp.fpos[k] = 0;
        } else if (!((rp.free >> k) & 1u)) {
            rp.fpos[k] = 0;
        }
        rp.fpos[k] += n;                            /* (as seq_tick: the block's end) */
        if (rp.fpos[k] >= per) {
            rp.fpos[k] = rp.fpos[k] - per < per ? rp.fpos[k] - per : 0u;   /* (a shorter rate: from now) */
            rep_hit(k);
        }
    }
    rp.free = (uint8_t)want;
}

/* REPEAT STEP while playing (grids_tick): the Grids clock's 1/16 number cnt started (half 0) or its half (1); 1/4 on
 * every 4th 1/16 from PLAY, 1/8 every 2nd, 1/16 each, 1/32 each and each half */
static __attribute__((noinline)) void rep_grid(uint32_t cnt, uint32_t half)
{
    uint32_t r = perf_rate, k;
    if (half ? r != PR_32 : (cnt & (r >= PR_16 ? 0u : (4u >> r) - 1u)) != 0u)
        return;
    for (k = 0; k < NTRK; k++)
        if ((rp.on >> k) & 1u)
            rep_hit(k);
}

/* STOP, PLAY again, a song's row change: every gated track's note ends, nothing slides into the next step */
static __attribute__((noinline)) void acid_gates_close(void)
{
    uint32_t i;
    for (i = 0; i < NTRK; i++) {
        acid_gate_off(&trk[i]);
        trk[i].slide_in = 0;
    }
}

/* the step after the playing one (LEN wraps) */
static const step_t *seq_next(const track_t *t)
{
    uint32_t len = t->p[P_SLEN] > 0 ? (uint32_t)t->p[P_SLEN] : 1u;
    return seq_played(t, &seq_steps(t)[(t->seq_idx + 1u) % len]);
}

/* the gate of the ACID note just started (hit rat_k of the step's rat_n): GATE of a hit's length, held into the next
 * step (GATE_HELD) by the step's last hit when the step slides or the next is a TIE */
static __attribute__((noinline)) void acid_gate_set(track_t *t, const step_t *next)
{
    if (t->rat_k >= t->rat_n && (t->slide_in || next->tie))
        t->gate_n = GATE_HELD;
    else
        t->gate_n = acid_gate_len(t, t->rat_len / t->rat_n);
}

/* a gated model's step (spec §3): TIE holds the sounding note, its gate open through the whole step (the next step
 * decides: a rest closes it, an ON step restarts or glides, a TIE goes on); a slid-into ON step glides, any other ON
 * step restarts; the gate stays open into the next step when this one slides or the next is a TIE. Following Grids,
 * the steps play nothing (its hits close their own gates, drum_hit): a gate a step held closes. */
static __attribute__((noinline)) void acid_step(track_t *t, const step_t *s, const step_t *next, uint32_t len_s)
{
    const dmodel_t *m = trk_model(t);
    dvoice_t *v = &t->v[0];
    uint32_t len = t->p[P_SLEN] > 0 ? (uint32_t)t->p[P_SLEN] : 1u, held;
    int plays;
    model_follow(t);                                   /* a model changed this block: not its old voice's gate */
    held = v->active && (v->x[2] & 1);
    t->rat_n = 0;
    if (t->p[P_SRC]) {
        if (t->gate_n == GATE_HELD)
            acid_gate_off(t);
        t->slide_in = 0;
        return;
    }
    plays = s->on && !s->tie && step_plays(t, s, len);
    if (s->tie) {                                      /* PROB, RATCH, ACC ignored; after a rest: nothing; a live
                                                        * hit's gate (drum_hit) is not the sequencer's: not extended */
        if (!held || t->gate_n != GATE_HELD)
            return;
        t->slide_in = s->slide;                        /* a TIE with SLIDE glides into the next ON step */
        t->gate_n = GATE_HELD;
        return;
    }
    if (!plays) {                                      /* a rest, or PROB skipped it: a gate the sequencer holds
                                                        * closes; a counting one (a live hit's) ends by itself */
        if (t->gate_n == GATE_HELD)
            acid_gate_off(t);
        t->slide_in = 0;
        return;
    }
    t->rat_vel = (uint8_t)(s->acc ? 127u : 96u);
    if (held && t->slide_in) {
        t->nt = (int8_t)clamp(s->nt, NT_MIN, NT_MAX);
        v->vel = t->rat_vel;                           /* glide reads it: the slid-to step's accent */
        m->glide(t, v);
    } else {
        drum_play(t, t->rat_vel, s->nt);
    }
    t->rat_nt = t->nt;                                 /* the roll's note (rat_due) */
    t->slide_in = s->slide;
    t->rat_n = (uint8_t)(s->rat < 3u ? s->rat + 1u : 4u);
    t->rat_k = 1;
    t->rat_len = len_s;
    acid_gate_set(t, next);
}

static int arp_steps_on(const track_t *t);                          /* the arp plays t's steps (ARP SRC STEPS) */
static void sarp_fire(track_t *t, const step_t *s, uint32_t len, uint32_t idx);   /* .. its step came up */

/* the step that came up: decided once (step_plays), then RATCH hits spread over its length len_s, the first
 * now (rat_due plays the others). A track following Grids plays nothing from its steps; a drum's TIE step nothing.
 * ARP SRC STEPS: the step starts an arpeggio instead (sarp_fire) */
static void step_fire(track_t *t, uint32_t len_s)
{
    const step_t *s = seq_played(t, &seq_steps(t)[t->seq_idx]);
    uint32_t len = t->p[P_SLEN] > 0 ? (uint32_t)t->p[P_SLEN] : 1u;
    t->rat_off = 0;                                 /* (a nudged hit's roll: its callers set where it began) */
    if ((rp.on >> trk_index(t)) & 1u) {             /* REPEAT STEP holds the track: its steps paused */
        t->rat_n = 0;
        return;
    }
    if (arp_steps_on(t)) {
        sarp_fire(t, s, len, t->seq_idx);
        return;
    }
    if (trk_model(t)->gate) {
        acid_step(t, s, seq_next(t), len_s);
        return;
    }
    t->rat_n = 0;
    if (s->tie && !t->p[P_SRC])
        smpl_tie(t, len_s);                         /* (a SAMPLE note with SUS: held through it) */
    if (t->p[P_SRC] || !s->on || s->tie || !step_plays(t, s, len))
        return;
    t->rat_vel = (uint8_t)(s->acc ? 127u : 96u);
    drum_play(t, t->rat_vel, s->nt);
    t->rat_nt = t->nt;
    t->rat_n = (uint8_t)(s->rat < 3u ? s->rat + 1u : 4u);
    t->rat_k = 1;
    t->rat_len = len_s;
}

/* the roll's hits whose time has come; one not played before the step ends (the tempo changed) is dropped. MICRO: the
 * roll began rat_off into the playing step (an early hit's: before it, < 0) */
static void rat_due(track_t *t, uint32_t cur_len)
{
    while (t->rat_k < t->rat_n) {
        int32_t at = t->rat_off + (int32_t)(t->rat_k * t->rat_len / t->rat_n);
        if (at > (int32_t)t->seq_pos || at >= (int32_t)cur_len)
            break;
        drum_play(t, t->rat_vel, t->rat_nt);
        t->rat_k++;
        if (trk_model(t)->gate)
            acid_gate_set(t, seq_next(t));          /* ACID: each hit its gate, the last one held when it slides */
    }
}

/* MICRO (spec 2026-10-31 §1): a step's micro, -50..+50 */
static int32_t step_micro(const step_t *s) { return clamp(s->micro, -MICRO_MAX, MICRO_MAX); }

/* live recording: into a step of the track's own grid, as swung, by QUANT (spec 2026-10-31 §2): 1/16 the nearest step
 * (the playing one, or the next one past its middle), micro 0; 1/8 the nearest even step (an odd one's neighbours),
 * micro 0; 1/32 the nearest step, micro 0 or +-50 (the nearest half step); OFF the nearest step, the hit's own offset
 * as its micro (/ 100 of the playing step). The next step: it sounds now, so it must not hit again (rskip); the playing
 * one: its late hit still to come is this one (MIC_DUE off). Returns the step */
static uint32_t rec_hit(track_t *t, uint32_t vel)
{
    uint32_t len = t->p[P_SLEN] > 0 ? (uint32_t)t->p[P_SLEN] : 1u, idx = t->seq_idx % len, pos = t->seq_pos;
    uint32_t period = div_period((uint32_t)t->p[P_SDIV], t->seq_rem), cur = step_samples(t, period, t->seq_cnt);
    uint32_t q = rec_quant, ahead;
    int32_t off, m = 0;
    if (pos >= 0x7FFFFFFFu) {                       /* PLAY's block: step 0, on it */
        ahead = 1;
        off = 0;
    } else {
        ahead = pos > cur / 2u;
        if (q == QUANT_8 && (idx & 1u)) {           /* an odd step: the even one before, or after (nearer) */
            ahead = 2u * pos + step_samples(t, period, t->seq_cnt - 1u) > cur;
            if (!ahead) {
                idx = idx ? idx - 1u : len - 1u;    /* (past: nothing to skip) */
                pos = 0;
            }
        } else if (q == QUANT_8 && (((idx + 1u) % len) & 1u)) {
            ahead = 0;                              /* an even step, an odd one next: this one */
        }
        off = ahead ? (int32_t)pos - (int32_t)cur : (int32_t)pos;
    }
    if (q == QUANT_OFF)
        m = clamp((off * 100 + (off < 0 ? -(int32_t)cur / 2 : (int32_t)cur / 2)) / (int32_t)cur, -MICRO_MAX, MICRO_MAX);
    else if (q == QUANT_32 && 4 * (off < 0 ? -off : off) > (int32_t)cur)
        m = off < 0 ? -MICRO_MAX : MICRO_MAX;
    if (ahead) {
        idx = (idx + 1u) % len;
        t->rskip = 1;                               /* it sounds now: that step must not hit again */
        t->rskip_idx = (uint8_t)idx;
    } else if (idx == t->seq_idx % len) {
        t->mic &= (uint8_t)~MIC_DUE;
    }
    t->step[idx].micro = (int8_t)m;
    t->step[idx].on = 1;
    t->step[idx].tie = 0;                           /* (a TIE is read first: the hit would never play) */
    t->step[idx].cond = 0;                          /* a recorded step always plays, once */
    t->step[idx].rat = 0;
    if (!trk_model(t)->gate)
        t->step[idx].nt = 0;                        /* a drum's hit sounds at C4 (drum_hit): no NOTE left on the step
                                                     * (KEYS record writes its own after, keys_rec) */
    if (vel > 110u)
        t->step[idx].acc = 1;
    return idx;
}

enum { LIVE_HIT, LIVE_PITCH, LIVE_KEY, LIVE_GLIDE, LIVE_RELEASE, LIVE_KEY_OFF, LIVE_CUE, LIVE_STEP, LIVE_KNOB, LIVE_GLOBAL, LIVE_PERF, LIVE_LOCK, LIVE_MOTION, LIVE_SOLO, LIVE_FILL, LIVE_BAR_MUTE };
#if WZ_WIFI_SESSION
enum { LIVE_SOUND = LIVE_BAR_MUTE + 1 };
#else
#define LIVE_SOUND LIVE_BAR_MUTE
#endif
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
static int session_enqueue(unsigned action, unsigned track, unsigned vel, int nt, uint32_t owner);
#else
#define session_enqueue(action, track, vel, nt, owner) 0
#endif

#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
static int session_control(unsigned action, unsigned track, unsigned id, int value, unsigned record);
static int session_value(unsigned action, unsigned track, unsigned id, int value);
#else
#define session_control(action, track, id, value, record) 0
#define session_value(action, track, id, value) (value)
#endif
#if WZ_WIFI_SESSION
/* bt_edit.c: a guest's edits go to the host. LIVE_UNLOCK: id the knob (LIVE_ALL_IDS every one), value the step
 * (255 every step) */
enum { LIVE_UNLOCK = LIVE_SOUND + 1, LIVE_ARP_HI, LIVE_ARP, LIVE_ALL_IDS = 127 };   /* (LIVE_ARP*: bt_arp.c) */
static int we_lock(uint32_t k, uint32_t s, uint32_t id, int16_t *v);
static int we_unlock(uint32_t k, uint32_t s, const uint32_t *ids);
static int16_t ws_shown(const int16_t *vp);
static int ws_full_control(void);
static int ws_guest_refuse(const char *why);
static int we_panel_keys(void);
static uint8_t ws_solo_shown(void);
#else
#define we_lock(k, s, id, v) 0
#define we_unlock(k, s, ids) 0
#define ws_shown(vp) (*(vp))
#define ws_guest_refuse(why) 0
#define ws_solo_shown() (song.solo)
#define ws_full_control() 0
#define LIVE_UNLOCK LIVE_SOUND
#define LIVE_ARP LIVE_UNLOCK                                 /* (no arp on the air: bt_arp.c is the Wi-Fi session's) */
#endif

/* A live input records at the player's press. Both synths subsequently apply
 * the same voice operation with the same hold/release identity. */
static void live_voice(unsigned action, track_t *t, unsigned vel, int nt, uint32_t owner)
{
    if (action >= LIVE_RELEASE) {
        if (action == LIVE_KEY_OFF && DMODELS[t->model % NMODELS].gate && !t->gate_n)
            acid_gate_off(t);
        smpl_release(owner);
        return;
    }
    const dmodel_t *m = trk_model(t);
    uint32_t age = dvage;
    if (action == LIVE_GLIDE && m->gate) {
        model_follow(t);
        dvoice_t *v = &t->v[0];
        if (v->active && (v->x[2] & 1) && !t->gate_n) {
            t->nt = (int8_t)nt;
            v->vel = (uint8_t)vel;
            m->glide(t, v);
            t->slide_in = 0;
            return;
        }
    }
    drum_play(t, vel, nt);
    if (m->gate) {
        t->gate_n = action < LIVE_KEY ? hit_gate_len(t) : 0;
        t->slide_in = 0;
    }
    if (owner) smpl_hold(t, owner, age);
}

static void live_input(unsigned action, track_t *t, unsigned vel, int nt, uint32_t owner)
{
    if (!session_enqueue(action, trk_index(t), vel, nt, owner))
        live_voice(action, t, vel, nt, owner);
}

static void input_hit_held(track_t *t, uint32_t vel, uint32_t owner)
{
    if (((song.rec >> trk_index(t)) & 1u) && song.playing && !t->p[P_SRC] && !REC_LOCKED())
        rec_hit(t, vel);
    live_input(LIVE_HIT, t, vel, 0, owner);
}

static void input_hit(track_t *t, uint32_t vel) { input_hit_held(t, vel, 0); }

/* KEYS (spec §5; ui.c keys_mode, song.seq_mode 3): the 27 keys a chromatic keyboard of the selected track, F3 = NOTE 53
 * at octave 0 (song.octave -2..+2). kz: the key sounding + 1 (0 none) and its track; live record (Task 2): rec 1 while
 * the key's note is being written, last the step it wrote last, first the step its phrase started on (the TIEs stop
 * there: a note held longer than LEN does not erase itself) */
static struct { uint8_t key, trk, rec, last, first; } kz;

static int32_t keys_nt(uint32_t key) { return (int32_t)key - 7 + 12 * song.octave; }   /* NOTE - 60 */
/* the note key plays on t (NOTE - 60) into *nt: keys_nt's; a SAMPLE track on PLAY CHOP (dm_sample.c smpl_chop): the 16
 * white keys (STEP_KEY) chops 1..16 = notes C4 + 0..15 on any octave, a black key nothing (0) */
static int keys_note(const track_t *t, uint32_t key, int32_t *nt)
{
    uint32_t i;
    if ((uint32_t)t->p[P_MODEL] % NMODELS != DM_SMPL || t->p[P_SPLAY] != 1) {
        *nt = clamp(keys_nt(key), NT_MIN, NT_MAX);
        return 1;
    }
    for (i = 0; i < 16u && STEP_KEY[i] != key; i++)
        ;
    *nt = (int32_t)i;
    return i < 16u;
}
static volatile uint8_t keys_chop;                  /* KEYS: the chop a key played last + 1 (the UI says it: ui.c) */
static volatile uint8_t keys_chop_n;                /* .. a count of them (a new press, the same chop again) */

/* the sounding key let go (or a key on another track took over): the note it holds on a gated model ends; a gate the
 * sequencer took over since (counting, or held) is the sequencer's: left alone */
static __attribute__((noinline)) void keys_off(void)
{
    track_t *t = &trk[kz.trk % NTRK];
    live_input(LIVE_KEY_OFF, t, 0, 0, SH_KEYS);
    kz.key = 0;
    kz.rec = 0;
}

/* KEYS live record (spec §6): the key's note into the nearest step (rec_hit): ON + NOTE; a gated model's key goes on
 * recording while held (TIE, keys_tie), and a key pressed over it (legato) puts SLIDE on its last step. A drum: ON +
 * NOTE only */
static __attribute__((noinline)) void keys_rec(track_t *t, int32_t nt, int legato)
{
    uint32_t idx = rec_hit(t, 100u);
    step_t *s = &t->step[idx];
    int gated = DMODELS[(uint32_t)t->p[P_MODEL] % NMODELS].gate != 0;
    s->nt = (int8_t)clamp(nt, NT_MIN, NT_MAX);
    s->tie = 0;
    s->slide = 0;
    if (gated && legato && kz.rec && kz.last != idx)
        t->step[kz.last % NSTEP].slide = 1;
    if (!legato || !kz.rec)
        kz.first = (uint8_t)idx;                       /* a phrase starts here (a legato note goes on with it) */
    kz.rec = (uint8_t)gated;
    kz.last = (uint8_t)idx;
}

/* KEYS live record, every block while a gated model's key records: held past the middle of the step after the one it
 * wrote last: TIE there (the note goes on through it), a plain one (no PROB, RATCH, ACC, SLIDE). Disarmed, stopped,
 * round the loop to the phrase's start (LEN 1 too), or LEN cut under that start (its note out of the loop: a TIE would
 * hold another note): the recording ends */
static __attribute__((noinline)) void keys_tie(void)
{
    track_t *t = &trk[kz.trk % NTRK];
    uint32_t len = t->p[P_SLEN] > 0 ? (uint32_t)t->p[P_SLEN] : 1u, nx = (kz.last + 1u) % len;
    step_t *s;
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
    if (!ws_owned(kz.trk, 0)) {
        kz.rec = 0;
        return;
    }
#endif
    if (!song.playing || !((song.rec >> kz.trk) & 1u) || nx == kz.first || kz.first >= len) {
        kz.rec = 0;
        return;
    }
    if (t->seq_idx % len != nx || t->seq_pos >= 0x7FFFFFFFu ||
        t->seq_pos <= step_samples(t, div_period((uint32_t)t->p[P_SDIV], t->seq_rem), t->seq_cnt) / 2u)
        return;
    s = &t->step[nx];
    s->on = 0;
    s->tie = 1;
    s->slide = 0;
    s->acc = 0;
    s->cond = 0;
    s->rat = 0;
    s->nt = t->step[kz.last % NSTEP].nt;
    kz.last = (uint8_t)nx;
}

/* key pressed: the selected track plays its note at 100 (as the drum keys), no MIDI out. A gated model (ACID) is mono:
 * a key pressed while the last one still sounds slides to it (no restart), and the key holds the gate (gate_n 0: no
 * countdown; the sequencer's rests and TIEs leave it; keys_off closes it; ACID_LIFE stays the backstop). A drum: a hit
 * transposed by the note (drum_play, as a step's) */
static __attribute__((noinline)) void keys_on(uint32_t key)
{
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
    if (!ws_owned(song.sel, 0)) return;
#endif
    track_t *t = TSEL;
    int32_t nt;
    int legato = kz.key && kz.trk == song.sel;
    if (!keys_note(t, key, &nt))
        return;                                        /* (a black key on a CHOP track: nothing) */
    if (t->p[P_SPLAY] == 1 && (uint32_t)t->p[P_MODEL] % NMODELS == DM_SMPL) {
        keys_chop = (uint8_t)(nt + 1);
        keys_chop_n++;
    }
    if (kz.key && !legato)
        keys_off();                                    /* mono over the keys: another track's held note ends */
    if (((song.rec >> song.sel) & 1u) && song.playing && !t->p[P_SRC] && !REC_LOCKED())
        keys_rec(t, nt, legato);                       /* live record (spec §6) */
    else
        kz.rec = 0;
    live_input(legato ? LIVE_GLIDE : LIVE_KEY, t, 100, nt, SH_KEYS);
    t->key_nt = (int8_t)nt;
    kz.key = (uint8_t)(key + 1u);
    kz.trk = song.sel;
}

/* ---------------------------------------------------------------------------------------------- the arpeggiator ---
 * KEYS on a track whose ARP MODE is on (the ARP pages: P_AMODE .. P_ASLIDE, track_t.arp): the keys held are a chord the
 * arp plays a note at a time on the tempo's grid. Each player has one arp (arp[o], o its origin id: 0 this unit's own
 * keys, a session's other players 1 .. ARP_P-1), on the track whose keys made its chord (a LATCHed chord plays on while
 * another track is selected and played; the player's chord on another arp track moves it there; a chord on a track
 * another player's arp plays takes it over). Playing, a beat starts where the Grids clock's every 4th 1/16 does (gclk:
 * the step tracks' 1/16s, counted alike, so tempo changes and an external clock keep it on them) and RATE divides it
 * into 1, 2, 3, 4, 6 or 8 at the points a track of that DIV starts its steps (the carried remainder: floor(k x beat /
 * n); the odd 1/8s, 1/16s and 1/32s late by the track's SWING, as step_samples does): an arp note sounds in the block
 * such a step does. Stopped: the same grid from the chord's first key, at the tempo. A note plays as a KEYS note does
 * (drum_play at its note: a drum transposed), at 96 (127 accented), no MIDI out; a gated model's gate (ACID) counts
 * down GATE; a SAMPLE note with SUS holds GATE. Armed and playing: each note recorded as a KEYS note is (rec_hit), one
 * a step.
 *   Deterministic: what an arp plays follows from its inputs only, the settings word, the chord (arp_apply) and the
 * grid. Its step N (the beat x its steps a beat + the step in it; playing the beat is the Grids clock's since PLAY)
 * names the note: the pattern's place is N - n0 (n0: the step its chord began on) and RND rolls a hash of the run, the
 * track and N. In a shared session (bt_arp.c) a player's keys make its chord (akb), the host stamps it a tick a lead
 * ahead (arp_due) and every unit applies it at that tick: they play the same notes with no note on the air */
#define ARP_N 8u                                        /* notes in a chord */
#if WZ_WIFI_SESSION
#define ARP_P 2u                                        /* players (origin ids; the wire has room for 4): the host and
                                                         * its guest */
#else
#define ARP_P 1u
#endif
static const uint8_t ARP_DIV[6] = {0, 1, 4, 2, 5, 3};   /* P_ARATE -> the N_DIV id: 1/4 1/8 8T 1/16 16T 1/32 */
enum { ARP_NEW = 1u, ARP_SYNC = 2u, ARP_FIX = 4u };     /* arp_apply: a new chord (its pattern from the start); a
                                                         * session's (at its tick: no late press); n0 given (a refresh) */
typedef struct {
    uint32_t pos;                                       /* samples since the beat began */
    uint32_t beat;                                      /* the beat (playing: the Grids clock's since PLAY; stopped:
                                                         * counted from the chord's start) */
    uint32_t n0;                                        /* the step the chord's pattern began on (arp step N) */
    uint32_t rcnt;                                      /* live record: the step count last written + 1 */
    uint32_t idx;                                       /* the last step's pattern place + 1 (the ARP page) */
    uint8_t sub;                                        /* the beat's next arp step (0: the beat's own, at its line) */
    uint8_t den;                                        /* .. its steps a beat (RATE) */
    uint8_t trk, n;                                     /* the track it plays; the chord's notes */
    uint8_t now;                                        /* a new chord: its first note in the next block */
    uint8_t fresh;                                      /* .. its pattern starts at the next step (n0 then) */
    uint8_t slid;                                       /* the note sounding glides into the next (SLIDE) */
    int8_t cur;                                         /* the note sounding (the ARP page) */
    int8_t nt[ARP_N];                                   /* the chord (NOTE - 60) as played */
    int8_t up[ARP_N];                                   /* .. low to high */
    uint8_t steps;                                      /* a STEPS arp (sarp[], below): its step's accent (acc), its
                                                         * CHORD, the grid point its early hit took (skip) */
    uint8_t acc, chord, skip;
    uint8_t dtrk;                                       /* the track its last note played on (DEST T1..T8: another) */
} arp_t;
static arp_t arp[ARP_P];
static arp_t sarp[NTRK];                                /* each track's STEPS arp (sarp_*: after motion.c) */
/* this unit's keys into its arp: the chord they make, sent whole (arp_out) */
static struct {
    uint32_t keys, nkeys;                               /* the keys held into it; the chord's notes' keys */
    uint8_t trk, n;
    uint8_t own;                                        /* the arp plays it (sent; not taken over since) */
    int8_t nt[ARP_N];                                   /* as played */
    uint8_t key[ARP_N];
} akb;
static uint32_t arp_runs;                               /* PLAYs counted: RND's run outside a session */
#ifdef ARP_TRACE
static uint16_t arp_log[ARP_P][256];                    /* (tests: each player's step N & 255: its track, accent, note) */
static uint32_t arp_steps;
static uint16_t sarp_log[NTRK][256];                    /* (.. each track's STEPS arp's) */
static uint32_t sarp_steps;
#endif

#if WZ_WIFI_SESSION
/* a session's chord for arp[o] on its way: applied at tick at (the block's tick: arp_tick, live_block's) */
static struct {
    uint32_t at;
    uint16_t n0;                                        /* ARP_FIX: the pattern's start (its low 16 bits) */
    uint8_t has, trk, flags, n;
    int8_t nt[ARP_N];
} arp_due[ARP_P];
static uint32_t arp_tick;
static uint8_t arp_mode;                                /* the session mode the arps began in (another ends them) */
static int arp_link_out(uint32_t k, uint32_t flags, uint32_t n, const int8_t *nt);   /* bt_arp.c: 1 the session has it */
static uint32_t arp_link_run(void);                     /* .. RND's run (the session's, else arp_runs) */
static uint32_t arp_link_me(void);                      /* .. this unit's origin id */
static uint32_t arp_link_mode(void);
static uint32_t arp_link_rec(void);                     /* .. 1: this unit records (it holds the project) */
#else
#define arp_link_out(k, flags, n, nt) 0
#define arp_link_run() arp_runs
#define arp_link_me() 0u
#define arp_link_rec() 1u
#endif

/* the arp plays track t's keys: MODE on (a BLE-only session: off, its notes would be voices the partner never hears) */
static int arp_on(const track_t *t)
{
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO && !WZ_WIFI_SESSION
    if (midi_session_role())
        return 0;
#endif
    return arp_get(t, P_AMODE) > 0;
}
/* .. SRC KEYS: the keys held make its chord (arp[]); SRC STEPS: each step that plays does (sarp[]) */
static int arp_keys_on(const track_t *t) { return arp_on(t) && arp_get(t, P_ASRC) != 1; }
static int arp_steps_on(const track_t *t) { return arp_on(t) && arp_get(t, P_ASRC) == 1; }

/* the arp playing track k (0: none) */
static const arp_t *arp_at(uint32_t k)
{
    uint32_t o;
    for (o = 0; o < ARP_P; o++)
        if (arp[o].n && arp[o].trk == k)
            return &arp[o];
    return 0;
}
/* .. the one the ARP page shows: SRC STEPS the track's arpeggio sounding (0: none), else arp_at */
static const arp_t *arp_shown(uint32_t k)
{
    return arp_steps_on(&trk[k % NTRK]) ? (sarp[k % NTRK].n ? &sarp[k % NTRK] : 0) : arp_at(k);
}

/* a's chord's note number i of its pattern (MODE; RND: the order UP) over OCT octaves, into *pass the pattern's length */
static int32_t arp_pick(const arp_t *a, const track_t *t, uint32_t i, uint32_t *pass)
{
    uint32_t n = a->n ? a->n : 1u, len = n * (uint32_t)clamp(arp_get(t, P_AOCT), 1, 4), j = i % len, k;
    int32_t mode = arp_get(t, P_AMODE);
    *pass = len;
    if (mode == 2) {                                    /* DOWN */
        j = len - 1u - j;
    } else if (mode == 3) {                             /* UP-DN: the top and the bottom once */
        *pass = len > 1u ? 2u * len - 2u : 1u;
        k = i % *pass;
        j = k < len ? k : *pass - k;
    }
    return clamp((mode == 4 ? a->nt : a->up)[j % n] + 12 * (int32_t)(j / n), NT_MIN, NT_MAX);
}

/* a's steps a beat by t's RATE; RATE changed (or the arp moved to another track's): the beat's next step is the first
 * of the new ones not passed yet, the pattern going on from its place */
static uint32_t arp_grid(arp_t *a, const track_t *t, uint32_t beat)
{
    uint32_t den = DIV_DEN[ARP_DIV[clamp(arp_get(t, P_ARATE), 0, 5)]], i;
    if (den != a->den) {
        i = a->beat * a->den + a->sub - a->n0;          /* (the pattern's next place) */
        a->den = (uint8_t)den;
        if (a->sub)
            a->sub = (uint8_t)(a->pos >= beat ? den : a->pos * den / beat + 1u);
        a->n0 = a->beat * den + a->sub - i;
    }
    return den;
}

/* a's chord ends: a slid note's held gate closes (one counting GATE ends by itself) */
static void arp_stop(arp_t *a)
{
    track_t *t = &trk[a->dtrk % NTRK];
    if (a->slid && t->gate_n && t->gate_n != GATE_HELD)
        acid_gate_off(t);
    a->n = 0;
    a->slid = 0;
}

/* player o's chord (n notes nt as played, on track k) into its arp, at once or (ARP_SYNC) at its tick: none ends it; a
 * new one (ARP_NEW, after none, on another track) starts its pattern: stopped at once, playing at the next grid point
 * (a local one within a quarter of an arp step after one: at once, a late press); else the notes change and the
 * pattern goes on. Another player's arp on track k ends */
static __attribute__((noinline)) void arp_apply(uint32_t o, uint32_t k, uint32_t flags, uint32_t n, const int8_t *nt)
{
    arp_t *a = &arp[o];
    track_t *t;
    uint32_t i, j, beat, den, at, fresh;
    k %= NTRK;
    t = &trk[k];
    fresh = (flags & ARP_NEW) || !a->n || k != a->trk;
    if (a->n && (!n || k != a->trk))
        arp_stop(a);
    for (i = 0; n && i < ARP_P; i++)
        if (i != o && arp[i].n && arp[i].trk == k) {
            arp_stop(&arp[i]);
            if (i == arp_link_me())
                akb.own = 0;                            /* (this unit's keys start a chord anew) */
        }
    a->trk = (uint8_t)k;
    n = n > ARP_N ? ARP_N : n;
    for (i = 0; i < n; i++) {
        a->nt[i] = (int8_t)clamp(nt[i], NT_MIN, NT_MAX);
        for (j = i; j && a->up[j - 1u] > a->nt[i]; j--)
            a->up[j] = a->up[j - 1u];
        a->up[j] = a->nt[i];
    }
    a->n = (uint8_t)n;
    if (!n || !fresh)
        return;
    a->slid = 0;
    a->fresh = 1;
    a->idx = 0;
    t->key_nt = a->nt[0];                               /* (a new step's note: as KEYS) */
    if (!song.playing) {
        a->now = 1;
        return;
    }
    if (flags & ARP_SYNC)
        return;
    beat = beat_samples();
    den = arp_grid(a, t, beat);
    at = a->sub ? beat * (a->sub - 1u) / den : 0u;
    a->now = (uint8_t)(a->sub && a->sub <= den && a->pos >= at && a->pos - at < beat / den / 4u);
}

/* akb's chord to this unit's arp: through the session (every unit at one tick) or at once */
static void arp_out(uint32_t flags)
{
    akb.own = akb.n != 0;
    if (!arp_link_out(akb.trk, flags, akb.n, akb.nt))
        arp_apply(0, akb.trk, flags, akb.n, akb.nt);
}

/* akb's notes whose keys are in mask leave it (and the arp's chord, while it plays akb's) */
static __attribute__((noinline)) void arp_drop(uint32_t mask)
{
    uint32_t i, k = 0;
    for (i = 0; i < akb.n; i++) {
        if ((mask >> akb.key[i]) & 1u)
            continue;
        akb.nt[k] = akb.nt[i];
        akb.key[k++] = akb.key[i];
    }
    akb.nkeys &= ~mask;
    if (k == akb.n)
        return;
    akb.n = (uint8_t)k;
    if (akb.own)
        arp_out(0);
}

/* a key pressed into the arp (KEYS, track sel's MODE on): with no key held, the arp on another track or taken over, a
 * new chord (a latched one replaced); else the chord gains its note */
static __attribute__((noinline)) void arp_key_on(uint32_t key)
{
    int32_t nt;
    uint32_t i, flags = 0;
    if (!keys_note(TSEL, key, &nt))
        return;                                         /* (a black key on a CHOP track) */
    if (!akb.keys || akb.trk != song.sel || !akb.own) {
        akb.n = 0;
        akb.nkeys = 0;
        akb.trk = song.sel;
        flags = ARP_NEW;
    }
    akb.keys |= 1u << key;
    for (i = 0; i < akb.n && akb.nt[i] != nt; i++)
        ;
    if (i < akb.n || akb.n >= ARP_N)
        return;                                         /* (the note in it already, or the chord full) */
    akb.nt[akb.n] = (int8_t)nt;
    akb.key[akb.n++] = (uint8_t)key;
    akb.nkeys |= 1u << key;
    arp_out(flags);
}

/* keys let go: out of the chord unless LATCHed (LATCH turned off: the notes let go before leave too) */
static void arp_keys_off(uint32_t mask)
{
    akb.keys &= ~mask;
    if (!arp_get(&trk[akb.trk % NTRK], P_ALATCH) && (akb.nkeys & ~akb.keys))
        arp_drop(akb.nkeys & ~akb.keys);
}

/* live record of an arp note (playing, armed): into the nearest step as a KEYS note (rec_hit, its NOTE; SLIDE when it
 * glides on), one a step (a faster arp: the step's first); no TIEs: GATE plays as the step's own */
static __attribute__((noinline)) void arp_rec(arp_t *a, track_t *t, int32_t nt, uint32_t vel, uint32_t slide)
{
    uint32_t pos = t->seq_pos, cur = step_samples(t, div_period((uint32_t)t->p[P_SDIV], t->seq_rem), t->seq_cnt);
    uint32_t c = t->seq_cnt + (pos >= 0x7FFFFFFFu || pos > cur / 2u) + 1u, idx;
    if (c == a->rcnt)
        return;
    a->rcnt = c;
    idx = rec_hit(t, vel);
    t->step[idx].nt = (int8_t)nt;
    t->step[idx].slide = (uint8_t)slide;
}

/* RND's roll for step N on track k: the run (a session's: every unit alike), the track, the step */
static uint32_t arp_roll(uint32_t k, uint32_t n)
{
    uint32_t x = arp_link_run() ^ k * 0x85EBCA6Bu ^ n * 0x9E3779B1u;
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    return x ^ (x >> 16);
}

/* a's step N: the pattern's note there on track t (per: an arp step's samples). DEST (arp_dest): PITCH the note on t;
 * L.TUN R.TUN F.CUT t hit at the chord's root (its lowest), the note over it there (t->anote); T1..T8 the note on that
 * track (its model's GATE, SLIDE, voice; t silent: its MUTE, SOLO gate it). The pattern, the log, the roll are t's */
static __attribute__((noinline)) void arp_step(arp_t *a, track_t *t, uint32_t per, uint32_t n)
{
    uint32_t c = (uint32_t)arp_get(t, P_AACC), s = (uint32_t)arp_get(t, P_ASLIDE), g = (uint32_t)arp_get(t, P_AGATE);
    uint32_t i, r = arp_roll(a->trk, n), pass, acc, slide, vel, age = dvage, k, dst = arp_dest(t);
    track_t *pt = dst >= ADST_T1 ? &trk[dst - ADST_T1] : t;   /* (the track that sounds) */
    const dmodel_t *m = trk_model(pt);
    int32_t nt, pn;
    if (a->fresh) {
        a->n0 = n;
        a->fresh = 0;
    }
    i = n - a->n0;
    a->idx = i + 1u;
    nt = arp_pick(a, t, i, &pass);
    if (arp_get(t, P_AMODE) == 5)                      /* RND: any of them */
        nt = arp_pick(a, t, (r >> 8) % pass, &pass);
    acc = c == 1u ? i % pass == 0u : c >= 2u && c <= 4u ? (i + 1u) % c == 0u : c == 5u && r % 3u == 0u;
    slide = m->gate && (s >= 1u && s <= 3u ? (i + 1u) % (s + 1u) == 0u : s == 4u || (s == 5u && (r & 256u)));
    vel = acc || a->acc ? 127u : 96u;                  /* (a STEPS arp: its step's accent too) */
    pn = nt;
    if (dst >= ADST_LTUN && dst <= ADST_FCUT) {         /* the note on an engine's tune: the root hit, the rest there */
        pn = a->up[0];
        t->adst = (uint8_t)dst;
        t->anote = (int8_t)clamp(nt - pn, -48, 48);
    }
    k = a->dtrk % NTRK;
    if (a->slid && k != (uint32_t)(pt - trk) && trk[k].gate_n && trk[k].gate_n != GATE_HELD)
        acid_gate_off(&trk[k]);                         /* (DEST changed under a slide: the old track's gate closes) */
    a->dtrk = (uint8_t)(pt - trk);
    if (pt != t && trk_silent(t)) {                     /* (another track's notes: this one's MUTE / SOLO gate them) */
        slide = 0;
    } else if (m->gate) {
        dvoice_t *v = &pt->v[0];
        model_follow(pt);
        if (a->slid && v->active && (v->x[2] & 1)) {    /* the last note glides here: no restart */
            pt->nt = (int8_t)pn;
            v->vel = (uint8_t)vel;
            m->glide(pt, v);
        } else {
            drum_play(pt, vel, pn);
        }
        pt->gate_n = slide ? per + per / 2u : g ? per / 10u * g : acid_gate_len(pt, per);   /* (a slide: open past the
                                                         * next step, swung too) */
        if (!pt->gate_n)
            pt->gate_n = 1;
        pt->slide_in = 0;
    } else {
        drum_play(pt, vel, pn);
        for (k = 0; g && k < NDV; k++)                  /* SAMPLE with SUS: GATE (TRK: a step, as its hits) */
            if (pt->v[k].age > age && smpl_gated(pt, &pt->v[k]) && !pt->v[k].inc[1])
                pt->v[k].x[1] = (int32_t)(per / 10u * g);
    }
    a->slid = (uint8_t)slide;
    a->cur = (int8_t)nt;
#ifdef ARP_TRACE
    if (a->steps) {
        sarp_log[a->trk & 7u][n & 255u] = (uint16_t)(0x8000u | (uint32_t)a->trk << 9 | (vel > 96u) << 8 | (uint8_t)nt);
        sarp_steps++;
    } else {
        arp_log[a - arp][n & 255u] = (uint16_t)(0x8000u | (uint32_t)a->trk << 9 | acc << 8 | (uint8_t)nt);
        arp_steps++;
    }
#endif
    if (a->steps)
        return;                                         /* (STEPS: the steps make the notes, never the other way) */
    t->key_nt = (int8_t)nt;
    if (((song.rec >> a->trk) & 1u) && song.playing && !t->p[P_SRC] && !REC_LOCKED() && arp_link_rec() &&
        dst == ADST_PITCH)                              /* (DEST elsewhere: the steps would not play them back) */
        arp_rec(a, t, nt, vel, slide);                  /* (a session guest: the host's steps come over) */
}

#if WZ_WIFI_SESSION
static uint32_t arp_take(uint32_t o, uint32_t off, uint32_t adv);   /* (bt_arp.c: a session's chord due) */
#else
static uint32_t arp_take(uint32_t o, uint32_t off, uint32_t adv) { (void)o; (void)off; (void)adv; return 0; }
#endif

/* arp[o] every block (adv: the steps' advance): MODE off ends the chord; the grid moves on (playing: on the Grids
 * clock's beats, before grids_tick moves it), a chord due comes in at its tick and the step due plays (one a block: a
 * tempo jump drops the others, as a roll's) */
static __attribute__((noinline)) void arp_run(uint32_t o, uint32_t adv)
{
    arp_t *a = &arp[o];
    track_t *t = &trk[a->trk % NTRK];
    uint32_t beat = beat_samples(), den = arp_grid(a, t, beat), line = 0, fired = 0, sw = 0, off, th;
    if (a->n && !arp_keys_on(t))
        arp_stop(a);
    if (song.playing) {
        if (gclk.pos >= 0x7FFFFFFFu) {                  /* PLAY: the first beat (as grids_tick); the pattern anew */
            line = 1;
            a->beat = 0;
            a->fresh = 1;
            a->pos = CLK_FOLLOWS() ? adv : 0u;
        } else if (!((gclk.cnt + 1u) & 3u) && gclk.pos + adv >= grids_l16(gclk.cnt)) {
            line = 1;                                   /* a beat's first 1/16 starts in this block */
            a->beat = (gclk.cnt + 1u) >> 2;
            a->pos = gclk.pos + adv - grids_l16(gclk.cnt);
        } else {
            a->pos += adv;
        }
        if (a->now && !line && a->n) {                  /* a late press: the grid point just gone */
            arp_step(a, t, beat / den, a->beat * den + a->sub - 1u);
            fired = 1;
        }
    } else if (arp_take(o, adv, adv) == 2u) {           /* a session's new chord: its grid from its tick */
        line = 1;
        t = &trk[a->trk];
    } else {
        if (!a->n)
            return;
        a->pos += adv;
        if (a->now || a->pos >= beat) {                 /* the chord's first key, or the tempo's next beat */
            line = 1;
            a->beat = a->now ? 0u : a->beat + 1u;
            a->pos = a->now || a->pos - beat >= beat ? 0u : a->pos - beat;
        }
    }
    a->now = 0;
    if (line)
        a->sub = 0;
    if (!(den & 1u))                                    /* 1/8 1/16 1/32: the odd ones late by SWING (step_samples) */
        sw = (uint32_t)track_swing(t) * (beat / den) / 250u;
    while (a->sub < den) {
        th = a->sub ? beat * a->sub / den + ((a->sub & 1u) ? sw : 0u) : 0u;
        if (a->sub ? a->pos < th : !line)
            break;
        off = a->pos - th < adv ? adv - (a->pos - th) : 0u;   /* (the point's samples into the block) */
        if (song.playing && arp_take(o, off, adv))
            t = &trk[a->trk];                           /* (a chord due by the point: before it) */
        a->sub++;
        if (a->n && !fired) {
            arp_step(a, t, beat / den, a->beat * den + a->sub - 1u);
            fired = 1;
        }
    }
    if (song.playing)
        arp_take(o, adv, adv);                          /* (one due later in the block: from the next point) */
}

/* every block before the steps (events_block, adv: the steps' advance): each player's arp. A session begun or ended
 * ends them */
static void arp_block(uint32_t adv)
{
    uint32_t o;
#if WZ_WIFI_SESSION
    if (arp_link_mode() != arp_mode) {
        arp_mode = (uint8_t)arp_link_mode();
        for (o = 0; o < ARP_P; o++) {
            arp_stop(&arp[o]);
            arp_due[o].has = 0;
        }
        for (o = 0; o < NTRK; o++)
            if (sarp[o].n)
                arp_stop(&sarp[o]);
        akb.own = 0;
    }
#endif
    for (o = 0; o < ARP_P; o++)
        arp_run(o, adv);
}

static void keyboard_block(void)
{
    uint32_t cur = fm1_in.notes, ch = cur ^ kb_prev, i, key;
    kb_prev = cur;
#if FELUCCA_BLE
    /* A guest's editor owns its presses through release, even if it exits
     * with a key held. Previously sounding notes still get their release. */
    static uint32_t session_keys;
#if WZ_WIFI_SESSION
    /* A guest with full control keeps PERFORM and the MUTE screen (bt_edit.c sends them); its notes stay quiet. */
    if (song.seq_mode == 4u &&
        !(we_panel_keys() && ((fm1_in.buttons & (perf_mask | mute_mask)) || (perf_mask & PERF_PAGE))))
        session_keys |= ch & cur;
#else
    if (song.seq_mode == 4u) session_keys |= ch & cur;
#endif
    ch &= ~session_keys;
    session_keys &= cur;
#endif
    for (key = 0; key < 27u; key++) {                     /* PERFORM (perform.c): a key pressed with FX held is the layer's
                                                     * until let go: its effect, no note, no MIDI, nothing recorded */
        uint32_t bit = 1u << key;
        if (!(ch & bit))
            continue;
        if (cur & bit) {
            if ((fm1_in.buttons & perf_mask) || (perf_mask & PERF_PAGE)) {
                kb_layer |= bit;
                if (ml_keys)
                    ml_kb_hit |= bit;                   /* MIDI LEARN: the key picks its effect (ui_learn.c), plays
                                                         * none (its release: perf_press of an effect not held) */
                else
                    if (!session_enqueue(LIVE_PERF, 0, key, 0, 1)) perf_key_down(key);                 /* (a rate key: REPEAT STEP's rate) */
                ch &= ~bit;
            } else if (fm1_in.buttons & mute_mask) {   /* GLO held: the MUTE screen's until let go (ui_input.c
                                                         * glo_input takes kb_mute_hit): no note, no MIDI */
                kb_mute |= bit;
                kb_mute_hit |= bit;
                ch &= ~bit;
            }
        } else if (kb_layer & bit) {
            kb_layer &= ~bit;
            if (!session_enqueue(LIVE_PERF, 0, key, 0, 0)) perf_press(perf_key(key), 0);
            ch &= ~bit;
        } else if (kb_mute & bit) {
            kb_mute &= ~bit;
            kb_mute_up |= bit;
            ch &= ~bit;
        }
    }
    if (kz.key && ((ch >> (kz.key - 1u)) & 1u) && !((cur >> (kz.key - 1u)) & 1u))
        keys_off();                                 /* KEYS: the sounding key let go, whoever has the keys now */
    if ((akb.keys & ch & ~cur) || (akb.nkeys & ~akb.keys))
        arp_keys_off(akb.keys & ch & ~cur);         /* the arp's keys let go, whoever has the keys now (LATCH turned
                                                     * off: the notes let go before) */
    if (kz.rec)
        keys_tie();                                 /* KEYS live record: the held note's TIEs (before this block's
                                                     * presses: a legato key in the block that passes a middle finds
                                                     * its TIE, the SLIDE goes there) */
    if (song.seq_mode == 3u) {                      /* KEYS: the presses play the selected track */
        for (key = 0; key < 27u; key++)
            if (((ch & cur) >> key) & 1u) {
                if (arp_keys_on(TSEL))
                    arp_key_on(key);                /* ARP on (SRC KEYS): the key into the arp's chord */
                else
                    keys_on(key);
            }
        ch &= ~cur;                                 /* (releases still send their note-off, as on the grid) */
    } else if (song.seq_mode == 1u) {
        ch &= ~cur;                                 /* the STEP grid / TRACKS / COMP ducks (ui_input.c) own presses; releases
                                                     * still send their note-off (no hung notes). TRACKS while armed
                                                     * (seq_mode 2): the keys play and record */
    }
    for (i = 0; ch && i < NTRK; i++) {
        uint32_t k = KEY_TRK_KEY[i], note = (uint32_t)trk[i].p[P_NOTE] & 127u, mc = drum_ch();
        if (!((ch >> k) & 1u))
            continue;
        if (song.g[G_ROUTE] == RT_TRACK) {          /* ROUT TRACK: the track's channel, C4 (as it plays back) */
            mc = i;
            note = 60u;
        }
        if ((cur >> k) & 1u) {
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
            if (!ws_owned(i, 0)) {
                session_keys |= 1u << k;
                continue;
            }
#endif
            input_hit_held(&trk[i], 100u, SH_PAD | i);
            midi_out_event(0x09u | (0x90u | mc) << 8 | note << 16 | 100u << 24);
#if FELUCCA_BLE
            bt_midi_out_isr(0x09u | (0x90u | mc) << 8 | note << 16 | 100u << 24);   /* (bt_midi.c: the BLE device, MIDI
                                                     * mode) */
#endif
        } else {
            live_input(LIVE_RELEASE, &trk[i], 0, 0, SH_PAD | i);
            midi_out_event(0x08u | (0x80u | mc) << 8 | note << 16);
#if FELUCCA_BLE
            bt_midi_out_isr(0x08u | (0x80u | mc) << 8 | note << 16);
#endif
        }
    }
}

/* the MIDI ring emptied and open again (usb_app.c's overflow flag cleared) */
static void midi_drop(void)
{
    mi_r = mi_w;
    midi_in_overflow = 0;
}

static void midi_clock_pulse(uint32_t ms);                   /* midi_clock.c */
static void midi_clock_transport(uint32_t status, uint32_t ms);
static void learn_cc(uint32_t cc, uint32_t v);                /* midi_learn.c: MIDI LEARN */
static int learn_note(uint32_t n, uint32_t on);
static void learn_block(void);

/* ROUT SEL / TRACK: a hit of t at velocity vel, note nt from C4 (as the KEYS play a drum); an armed track keeps the
 * note on the step it records. A gated model's (ACID) gate closes after GATE, as drum_hit's */
static __attribute__((noinline)) void midi_play(track_t *t, uint32_t vel, int32_t nt, uint32_t owner, int pitched)
{
    nt = clamp(nt, NT_MIN, NT_MAX);
    unsigned action = pitched ? LIVE_PITCH : LIVE_HIT;
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
    if (!midi_track_ok(trk_index(t))) return;
    /* Reserve the performance event before modifying an armed track. */
    int queued = session_enqueue(action, trk_index(t), vel, nt, owner);
    if (queued < 0) { midi_refused = MIDI_FULL; return; }
#else
    int queued = 0;
#endif
    if (((song.rec >> trk_index(t)) & 1u) && song.playing && !t->p[P_SRC] && !REC_LOCKED()) {
        unsigned step = rec_hit(t, vel);
        if (pitched) t->step[step % NSTEP].nt = (int8_t)nt;
    }
    if (!queued) live_voice(action, t, vel, nt, owner);
}

static void midi_block(void)
{
    learn_block();                                  /* (MIDI LEARN: PERFORM off ends the effects MIDI holds) */
    if (midi_in_overflow) {                         /* (upstream 1.0, usb_app.c) the ring overflowed: the stream is
                                                     * broken, drop the backlog */
        midi_drop();
        return;
    }
    while (mi_r != mi_w) {
        uint32_t at = mi_r % MQ, pkt = midi_in_q[at], st = (pkt >> 8) & 0xF0u, ch = (pkt >> 8) & 0x0Fu;
        uint32_t d1 = (pkt >> 16) & 0x7Fu, d2 = (pkt >> 24) & 0x7Fu, i, status = (pkt >> 8) & 0xFFu;
        mi_r++;
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
        /* Guest notes cannot use the host's clock/recording path. Reject
         * before MIDI learn, so PLAY/REC cannot replay after leaving. */
        if (midi_session_role() < 0) {
            if ((st == 0x90u && d2) || st == 0xB0u) midi_refused = MIDI_GUEST;
            continue;
        }
#endif
        if (status >= 0xF8u) {                      /* realtime: the chosen clock source's (CLK USB / TRS) */
            uint32_t src = midi_in_source[at] ? midi_in_source[at] : 1u;
            if (song.g[G_CLOCK] && (uint32_t)song.g[G_CLOCK] == src) {
                if (status == 0xF8u)
                    midi_clock_pulse(midi_in_ms[at]);
                else
                    midi_clock_transport(status, midi_in_ms[at]);
            }
            continue;
        }
        if (st == 0xB0u) {                          /* a CC, any channel: MIDI LEARN's (midi_learn.c) */
            learn_cc(d1, d2);
            continue;
        }
        if ((st == 0x90u || st == 0x80u) && learn_note(d1, st == 0x90u && d2))
            continue;                               /* a learned note (any channel): its action, no drum */
        if (st != 0x90u || !d2) {                   /* note-offs: one-shots ignore them; a SAMPLE note with SUS */
            if (st == 0x80u || st == 0x90u)         /* the note held ends */
                live_input(LIVE_RELEASE, &trk[0], 0, 0, SH_MIDI | ch << 8 | d1);
            continue;
        }
        if (song.g[G_ROUTE] == RT_TRACK) {          /* channel 1..8: track 1..8, pitched */
            if (ch < NTRK) {
                midi_play(&trk[ch], d2, (int32_t)d1 - 60, SH_MIDI | ch << 8 | d1, 1);
            }
            continue;
        }
        if (ch != drum_ch())
            continue;
        if (song.g[G_ROUTE] == RT_SEL) {            /* the selected track, pitched */
            midi_play(TSEL, d2, (int32_t)d1 - 60, SH_MIDI | ch << 8 | d1, 1);
            continue;
        }
        for (i = 0; i < NTRK; i++)
            if ((uint32_t)trk[i].p[P_NOTE] == d1) {
                midi_play(&trk[i], d2, 0, SH_MIDI | ch << 8 | d1, 0);
            }
    }
}

#include "lockbank.c"               /* the lock bank: motion events and parameter locks, sorted (spec 2026-10-24) */
#include "varpack.c"                /* the variations 2..8 of a slot, packed (spec 2026-10-26 cue / variations) */
#include "motion.c"                 /* knob moves per step (upstream 1.0's motion recording) */

/* --------------------------------------------------------------------------- the arpeggiator on the steps ---
 * ARP SRC STEPS (owner 2026-12-09): each step of the track that fires (on, not a TIE, its PROB / condition / FILL
 * passed, the track not following Grids nor held by REPEAT STEP) starts an arpeggio over CHORD (the step's lock, else
 * the track's) from the step's note: the track's sarp[k]. An accented step's notes play at 127; RATCH is not used. It
 * runs until the track's next step begins: a TIE step lets it run on, a rest or a skipped step ends it (and starts
 * none). Its notes sit on the KEYS arp's grid (arp_run: RATE from the beat, SWING): the first at the step's hit, at
 * the grid point when one falls in that block, else at once (a hit a quarter arp step before a point is that point's:
 * no second note right after it). The rest as a KEYS arp (arp_step: MODE OCT GATE ACCNT SLIDE; PLAYD as UP), never
 * recorded. Only while playing. It follows from the pattern, the locks, the settings and the transport alone: a
 * session's units play it alike, nothing on the air. The steps begin it (seq_tick), its grid runs after them */
static const int8_t ARP_CHORD[ARP_NCHORD][4] = {{0}, {0, 7}, {0, 4, 7}, {0, 3, 7}, {0, 2, 7}, {0, 5, 7}, {0, 4, 7, 11},
                                                {0, 3, 7, 10}, {0, 4, 7, 10}};   /* params.c N_ACHORD */
static const uint8_t ARP_CHORD_N[ARP_NCHORD] = {1, 2, 3, 3, 3, 3, 4, 4, 4};
static struct { uint32_t beat, pos; } sbt;              /* the beat the STEPS arps are in, samples into it (the last
                                                         * block's end; arp_run's, playing) */

/* the CHORD of track k's step s: its lock (a song's row: its slot's bank), else the track's */
static uint32_t sarp_chord(const track_t *t, uint32_t k, uint32_t s)
{
    const lk_bank_t *m = mo.src ? mo.src : &mo.b;
    int i;
#if FELUCCA_HEADPHONE_AUDIO
    if (mo.model && !mo.src)
        m = 0;                                          /* (a song's row with no locks, as motion_step) */
#endif
    i = m ? lk_find(m, lk_key(k, s & 63u, P_ACHORD), 1) : -1;
    return (uint32_t)clamp(i >= 0 ? m->val[i] : arp_get(t, P_ACHORD), 0, (int32_t)ARP_NCHORD - 1);
}

/* grid point j of a beat cut into den (arp_run's: the odd ones late by sw), and that SWING */
static uint32_t sarp_th(uint32_t beat, uint32_t den, uint32_t j, uint32_t sw)
{
    return j ? beat * j / den + ((j & 1u) ? sw : 0u) : 0u;
}
static uint32_t sarp_sw(const track_t *t, uint32_t beat, uint32_t den)
{
    return den & 1u ? 0u : (uint32_t)track_swing(t) * (beat / den) / 250u;
}

/* track t's step s (index idx, LEN len) came up (step_fire) */
static __attribute__((noinline)) void sarp_fire(track_t *t, const step_t *s, uint32_t len, uint32_t idx)
{
    uint32_t k = trk_index(t), c, i, beat, den, sw;
    arp_t *a = &sarp[k];
    int32_t root;
    t->rat_n = 0;
    if (s->tie && !t->p[P_SRC] && a->n)
        return;                                         /* a TIE: the arpeggio runs on */
    if (a->n)
        arp_stop(a);
    if (t->gate_n == GATE_HELD)
        acid_gate_off(t);                               /* (a gate the plain steps held before SRC STEPS) */
    if (t->p[P_SRC] || !s->on || s->tie || !step_plays(t, s, len))
        return;
    c = sarp_chord(t, k, idx);
    root = clamp(s->nt, NT_MIN, NT_MAX);
    for (i = 0; i < ARP_CHORD_N[c]; i++)
        a->up[i] = a->nt[i] = (int8_t)clamp(root + ARP_CHORD[c][i], NT_MIN, NT_MAX);
    a->n = ARP_CHORD_N[c];
    a->trk = (uint8_t)k;
    a->dtrk = (uint8_t)k;
    a->steps = 1;
    a->chord = (uint8_t)c;
    a->acc = s->acc;
    a->fresh = 1;
    a->now = 1;
    a->slid = 0;
    a->skip = 0;
    a->idx = 0;
    beat = beat_samples();                              /* where the grid stands: the points sbt has passed */
    den = DIV_DEN[ARP_DIV[clamp(arp_get(t, P_ARATE), 0, 5)]];
    sw = sarp_sw(t, beat, den);
    a->beat = sbt.beat;
    a->pos = sbt.pos;
    a->den = (uint8_t)den;
    for (a->sub = 1; a->sub < den && sarp_th(beat, den, a->sub, sw) <= a->pos; a->sub++)
        ;
}

/* every block after the steps (events_block, adv: their advance): the STEPS arps' grid; a note due plays, an arpeggio
 * just begun its first. SRC no longer STEPS, MODE OFF, REPEAT STEP holding the track, STOP: it ends */
static __attribute__((noinline)) void sarp_block(uint32_t adv)
{
    uint32_t k, beat = beat_samples(), den, per, sw, th, n, line = 0;
    if (!song.playing) {
        for (k = 0; k < NTRK; k++)
            if (sarp[k].n)
                arp_stop(&sarp[k]);
        return;
    }
    if (gclk.pos >= 0x7FFFFFFFu) {                      /* PLAY: the first beat (as arp_run) */
        line = 1;
        sbt.beat = 0;
        sbt.pos = CLK_FOLLOWS() ? adv : 0u;
    } else if (!((gclk.cnt + 1u) & 3u) && gclk.pos + adv >= grids_l16(gclk.cnt)) {
        line = 1;                                       /* a beat's first 1/16 starts in this block */
        sbt.beat = (gclk.cnt + 1u) >> 2;
        sbt.pos = gclk.pos + adv - grids_l16(gclk.cnt);
    } else {
        sbt.pos += adv;
    }
    for (k = 0; k < NTRK; k++) {
        arp_t *a = &sarp[k];
        track_t *t = &trk[k];
        uint32_t fired = 0;
        if (!a->n)
            continue;
        if (!arp_steps_on(t) || ((rp.on >> k) & 1u)) {
            arp_stop(a);
            continue;
        }
        a->beat = sbt.beat;
        a->pos = sbt.pos;
        den = arp_grid(a, t, beat);
        per = beat / den;
        sw = sarp_sw(t, beat, den);
        if (line)
            a->sub = 0;
        while (a->sub < den) {
            th = sarp_th(beat, den, a->sub, sw);
            if (a->sub ? a->pos < th : !line)
                break;
            a->sub++;
            if (a->skip) {                              /* (the point an early hit took) */
                a->skip = 0;
                continue;
            }
            if (!fired) {
                arp_step(a, t, per, a->beat * den + a->sub - 1u);
                fired = 1;
            }
        }
        if (a->now && !fired) {                         /* begun off a grid point: its first note now */
            th = a->sub < den ? sarp_th(beat, den, a->sub, sw) : beat;
            if (th > a->pos && th - a->pos < per / 4u) {   /* .. a point a quarter step on: the hit is that point's */
                n = a->sub < den ? a->beat * den + a->sub : (a->beat + 1u) * den;
                a->skip = 1;
            } else {
                n = a->beat * den + (a->sub ? a->sub - 1u : 0u);
            }
            arp_step(a, t, per, n);
        }
        a->now = 0;
    }
}
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
static uint32_t session_pending(unsigned action, unsigned track, unsigned id, uint32_t current);
/* Full slot imports require stopped transport. A raw value carries no
 * receipt proving the peer has a newly selected user bank. Check the
 * resting patch, not a transient lock/LFO. Also account for a model change
 * already in the timed queue. Foreground callers must hold the audio IRQ
 * guard. The MIDI caller is already in the ISR. Never unmask it here. */
static int session_asset_ok(unsigned k, unsigned id, int value)
{
    if ((!song.playing && transport_req != 1) || !midi_session_role()) return 1;
    if (k >= NTRK) return 0;
    if (id == P_LLEVEL && value > 0)
        return motion_rest(k, P_LSET) < SMP_NSETS || motion_rest(k, P_LLEVEL) > 0;
    if (id == P_LSET)
        return value < SMP_NSETS || motion_rest(k, P_LSET) == value;
    if (id != P_E4 || value < SMP_NSETS) return 1;
    unsigned engine = (unsigned)motion_rest(k, P_MODEL);
    if (engine == DM_SMPL) return motion_rest(k, P_E4) == value;
#if WZ_WIFI_SESSION
    if (session_pending(LIVE_SOUND, k, 0, 0)) return 0;
#endif
    return session_pending(LIVE_KNOB, k, P_MODEL, engine) != DM_SMPL;
}
#else
#define session_asset_ok(k, id, value) 1
#endif
static void seq_stop(void);
#include "song.c"                   /* SONG: rows of the four slots (upstream 1.0's song chain) */
#include "cue.c"                    /* the live cue of slots and variations (spec 2026-10-26) */
#include "midi_learn.c"             /* MIDI LEARN: a learned CC sets its parameter, a CC / note its action (upstream
                                     * 1.5's, adapted) */
#include "midi_out.c"               /* GLO SYNC (MIDI clock out) and THRU */

static void seq_start(void)
{
    uint32_t i;
    acid_gates_close();                             /* (PLAY while playing: nothing slides into step 0) */
    for (i = 0; i < NTRK; i++) {                    /* every track from its step 0, together */
        track_t *t = &trk[i];
        t->mic = 0;
        t->seq_idx = (uint16_t)(t->p[P_SLEN] - 1);
        t->seq_pos = 0x7FFFFFFF;                    /* step 0 fires on the first block */
        t->seq_cnt = 0xFFFFFFFFu;                   /* step 0 is count 0 */
        t->seq_rem = 0;
        t->seq_par = 0;
        t->rskip = 0;
        t->rat_n = 0;
        t->rng = 0x9E3779B9u * (i + 1u);           /* PROB: the same variations after every PLAY */
    }
    for (i = 0; i < ARP_P; i++)
        arp[i].rcnt = 0;                            /* (the arps' live record: a step count from PLAY) */
    for (i = 0; i < NTRK; i++)
        sarp[i].n = sarp[i].slid = 0;               /* (the STEPS arps from the steps anew; the gates closed above) */
    arp_runs++;                                     /* (RND's run outside a session) */
    gclk.pos = 0x7FFFFFFF;                          /* Grids step 0 on the first block too */
    gclk.cnt = 0xFFFFFFFFu;
    gclk.rem = 0;
    grids_start();
    lfo_start();
    song.tick = 0;
    song.playing = 1;
    slicer_start();
    motion_begin();
    cue_start();                                    /* cue.c: the grid's time from PLAY */
    chain_start();                                  /* song.c: an armed song from row 1 */
    mout_start();                                   /* midi_out.c: SYNC's Start */
}

static void seq_stop(void)
{
    uint32_t i, j;
    song.playing = 0;
    for (i = 0; i < NTRK; i++)                      /* SAMPLE's LOOPI voices end (nothing drones on after STOP) */
        for (j = 0; j < NDV; j++)
            if (trk[i].v[j].active && trk[i].model == DM_SMPL && (trk[i].v[j].k[2] & SE_INF))
                dv_cut(&trk[i], &trk[i].v[j]);
    acid_gates_close();                             /* ACID: no note drones on */
    motion_end();                                   /* motion.c: the patch back */
    chain_stop();                                   /* song.c: the timing and REC back */
    cue_stop();                                     /* cue.c: a queued cue dropped */
    mout_stop();                                    /* midi_out.c: SYNC's Stop */
}

/* MICRO (spec 2026-10-31 §1): a song's row or a queued cue restarts every track within rem samples (no early hit
 * across it: the new step 0 plays at the restart) */
static __attribute__((noinline)) int seq_cut_ahead(uint32_t rem)
{
    const track_t *r;
    uint32_t len, cur;
    if (chain.running) {
        if (chain.left > 1u)
            return 0;                               /* (a repeat: the tracks just loop) */
        r = &trk[chain.ref];
    } else if (cue.q_slot || cue.q_var) {
        if (cue.now)
            return 1;                               /* (at the soonest next step) */
        r = &trk[cue_longest()];
    } else {
        return 0;
    }
    len = (uint32_t)clamp(r->p[P_SLEN], 1, NSTEP);
    if (r->seq_pos >= 0x7FFFFFFFu || r->seq_idx + 1u != len)
        return 0;
    cur = step_samples(r, div_period((uint32_t)r->p[P_SDIV], r->seq_rem), r->seq_cnt);
    return cur <= r->seq_pos + rem;
}

/* MICRO: the playing step's late hit (MIC_DUE), micro / 100 of its length cur in (or the step ending: now): its locks,
 * then the hit (PROB decided then), its roll over the rest of the step */
static __attribute__((noinline)) void mic_due(track_t *t, uint32_t cur)
{
    int32_t m = step_micro(seq_played(t, &seq_steps(t)[t->seq_idx]));
    uint32_t at = m > 0 ? cur * (uint32_t)m / 100u : 0u;
    if (t->seq_pos < at)
        return;
    t->mic &= (uint8_t)~MIC_DUE;
    motion_step(t, t->seq_idx, MS_LOCK);
    step_fire(t, cur - at);
    t->rat_off = (int32_t)at;
}

/* MICRO: the next step nudged early: its hit (100 + micro) / 100 into the playing step (cur long; -50 halfway), played
 * as that step (its count: PROB's loop; its next step: ACID's), the playing step's locks let go for its own, its roll
 * to its own end. Not a step live recording just put there (rskip: it sounded), nor across a restart */
static __attribute__((noinline)) void mic_early(track_t *t, uint32_t cur)
{
    uint32_t div = (uint32_t)t->p[P_SDIV], len = t->p[P_SLEN] > 0 ? (uint32_t)t->p[P_SLEN] : 1u;
    uint32_t cnt = t->seq_cnt + 1u, nx = cnt % len, idx = t->seq_idx, at, nl;
    int32_t m = step_micro(seq_played(t, &seq_steps(t)[nx]));
    if (m >= 0)
        return;
    at = cur * (uint32_t)(100 + m) / 100u;
    if (t->seq_pos < at || (t->rskip && t->rskip_idx == nx) || seq_cut_ahead(cur - t->seq_pos))
        return;
    nl = step_samples(t, div_period(div, div_rem_next(div, t->seq_rem)), cnt);
    t->mic |= MIC_EARLY;
    t->mic_idx = (uint8_t)nx;
    t->seq_idx = (uint16_t)nx;
    t->seq_cnt = cnt;
    motion_step(t, nx, MS_REL | MS_LOCK);
    step_fire(t, cur - at + nl);
    t->seq_idx = (uint16_t)idx;
    t->seq_cnt = cnt - 1u;
    t->rat_off = (int32_t)at;
}

/* MICRO: t entered the step whose early hit played (prev: the step before's length): its motion (its locks hold since
 * the hit), its roll goes on in this step's samples; a live hit put into it since (rskip) is spent */
static __attribute__((noinline)) void mic_enter(track_t *t, uint32_t prev)
{
    t->mic = 0;
    motion_step(t, t->seq_idx, MS_MOT);
    t->rat_off -= (int32_t)prev;
    if (t->rskip && t->rskip_idx == t->seq_idx)
        t->rskip = 0;
}

static void seq_tick(track_t *t, uint32_t n)
{
    uint32_t div = (uint32_t)t->p[P_SDIV], len = (uint32_t)t->p[P_SLEN];
    if (t->gate_n && t->gate_n != GATE_HELD) {        /* ACID: the gate closes this block (stopped too: a hit's) */
        if (t->gate_n <= n)
            acid_gate_off(t);
        else
            t->gate_n -= n;
    }
    if (!song.playing)
        return;
    t->seq_pos += n;
    for (;;) {
        uint32_t cur_len = step_samples(t, div_period(div, t->seq_rem), t->seq_cnt);
        int late;
        if (t->mic & MIC_DUE)
            mic_due(t, cur_len);                    /* MICRO: the step's late hit */
        rat_due(t, cur_len);
        if (t->seq_pos < cur_len && t->seq_pos != 0x7FFFFFFFu + n) {
            if (t->seq_pos >= cur_len / 2u && !(t->mic & MIC_EARLY))
                mic_early(t, cur_len);              /* MICRO: the next step's early hit (-50: halfway) */
            break;
        }
        if (t->seq_pos >= 0x7FFFFFFFu) {            /* PLAY: step 0 (its remainder 0); following a clock, the advance
                                                     * into it counts (it began on the pulse), else the steps sit that
                                                     * far behind the clock's grid for good */
            t->seq_pos = CLK_FOLLOWS() || chain.cut ? t->seq_pos - 0x7FFFFFFFu : 0;   /* (a song's row change: the
                                                     * block's rest after it, as the clock's) */
        } else {
            t->seq_pos -= cur_len;
            t->seq_rem = (uint8_t)div_rem_next(div, t->seq_rem);
        }
        t->seq_cnt++;                               /* the step: steps since PLAY mod LEN, so a LEN change keeps
                                                     * the track on the shared clock (and LEN back = in sync) */
        t->seq_idx = (uint16_t)(t->seq_cnt % (len ? len : 1u));
        if ((t->mic & MIC_EARLY) && t->mic_idx == t->seq_idx) {
            mic_enter(t, cur_len);                  /* MICRO: its hit played early */
            continue;
        }
        t->mic = 0;
        late = seq_played(t, &seq_steps(t)[t->seq_idx])->micro > 0 && !(t->rskip && t->rskip_idx == t->seq_idx);
        motion_step(t, t->seq_idx, late ? MS_REL | MS_MOT : MS_ALL);   /* motion.c: its knobs at this step (before
                                                     * the hit; a late hit's locks at the hit) */
        if (t->rskip && t->rskip_idx == t->seq_idx) {
            t->rskip = 0;
            t->rat_n = 0;
        } else if (late) {
            t->mic = MIC_DUE;                       /* MICRO: later in the step (mic_due) */
            t->rat_n = 0;
        } else {
            step_fire(t, step_samples(t, div_period(div, t->seq_rem), t->seq_cnt));
        }
    }
}

#include "midi_clock.c"

/* TRACKS' waiting mutes (song.mute_q), before the bar's first steps: flipped in the block whose sequencer advance adv
 * crosses the bar line (the 1/16 grids_tick counts as the bar's first), at once when stopped; returns the tracks to
 * cut. The COMP source plays on muted (ghost key): it changes lead samples ahead of the bar (its 5 ms fade ends before
 * the bar's first hit). Own clock: adv = the block (known before the block's input), lead MUTE_LEAD. Following a clock
 * the advance is midi_clock_advance's, known only after the block's Clock packets are read: it stalls 1/8 pulse short
 * of each pulse and jumps over the bar line when the bar's pulse arrives, so the block's length predicts nothing (the
 * bar was never seen: the mutes waited forever); lead = a pulse: the source mutes on the bar's last pulse before it */
static __attribute__((noinline)) uint32_t mute_bar(uint32_t adv, uint32_t lead)
{
    uint32_t i, pr = 0, src = comp_src(), gs = comp_ghost_src(), sb = gs < NTRK ? 1u << gs : 0u, l16;
    int bar;
    if (!song.mute_q)
        return 0;
    l16 = grids_l16(gclk.cnt);
    bar = song.playing && ((gclk.cnt + 1u) & 15u) == 0u;
    if (bar && (song.mute_q & sb) && gclk.pos + adv + lead >= l16) {
        if (!trk[src].p[P_MUTE]) {
            trk[src].p[P_MUTE] = 1;                 /* mute: its 5 ms fade (fx.c) ends before the bar's first hit */
            song.mute_q &= (uint8_t)~sb;
        } else {
            pr |= sb;                               /* unmute: its silent voices end (declick) before the bar */
        }
    }
    if (!song.playing || (bar && gclk.pos + adv >= l16)) {
        for (i = 0; i < NTRK; i++)
            if ((song.mute_q >> i) & 1u) {
                trk[i].p[P_MUTE] = (int16_t)!trk[i].p[P_MUTE];
                if (trk[i].p[P_MUTE])
                    pr |= 1u << i;
                else if (i == src && song.playing && (!song.solo || ((song.solo >> i) & 1u)))
                    trk[i].gfade = 0;               /* heard at once: the bar's first hit with its attack (unless
                                                     * another track's SOLO silences it: trk_silent, inline here) */
            }
        song.mute_q = 0;
    }
    return pr;
}

/* cue.c (spec 2026-10-26), every block before the steps: the mix gain of a slot switch's fade; playing (run), no
 * song: a queued switch's boundary in this block -> the switch (its fade's lead: CUE_LEAD, following a clock a pulse at
 * least). noinline: the audio ISR's loops stay as they were (target_budget.py) */
static __attribute__((noinline)) void cue_block(uint32_t n, uint32_t adv, uint32_t run)
{
    cue_fade_tick(n);
    if (run && !chain.running)
        cue_tick(n, adv, song.g[G_CLOCK] && midi_clock.pulse_samples > CUE_LEAD ? midi_clock.pulse_samples : CUE_LEAD);
}

/* everything that happens between two rendered blocks */
static void events_block(uint32_t n)
{
    uint32_t i, pr, seq_n = n, run, clock_mode = (uint32_t)song.g[G_CLOCK];
    if (midi_clock.mode != clock_mode) {             /* CLK changed (knob or project): stop, a clean clock state */
        seq_stop();
        memset(&midi_clock, 0, sizeof midi_clock);
        midi_clock.mode = (uint8_t)clock_mode;
        midi_beat_samples = 0;
    }
#if FELUCCA_BLE
    if (clock_mode == CLK_LINK)
        clock_mode = 0;                               /* FM-Link's follower: its own clock, held on the leader's */
    bt_fml_block(n, &seq_n);                          /* (bt_fml.c: PLAY / STOP as the link wants, the advance) */
#endif
    if (transport_req == 1u) {
        if (clock_mode)
            midi_clock_transport(0xFAu, fm1_ms);     /* PLAY while following: a Start, the steps wait for pulses */
        else
            seq_start();
        transport_req = 0;
    } else if (transport_req == 2u) {
        seq_stop();
        transport_req = 0;
    }
    pr = panic_req;
    panic_req = 0;
    if (!clock_mode)                                /* TRACKS' waiting mutes: the own clock's advance is the block */
        pr |= mute_bar(n, MUTE_LEAD);
    for (i = 0; i < NTRK; i++)
        if ((pr >> i) & 1u)
            drum_cut(&trk[i]);
    keyboard_block();
    midi_block();
    if (clock_mode) {                                /* following: the steps move with the clock (after its packets */
        seq_n = song.playing ? 0u : n;               /* of this block are read, as upstream: a tempo change rescales */
        if (song.playing) {                          /* first, then this block's advance is in the new units) */
            uint32_t last = midi_clock.have_pulse ? midi_clock.last_ms : midi_clock.start_ms;
#if USB8_OK
            if (fm1_ms - last > 500u && (clock_mode != 1u || (int32_t)(fm1_ms - usb_hold_until) >= 0)) {
#else
            if (fm1_ms - last > 500u) {
#endif
                seq_stop();                          /* the clock lost (a cable out): stop, nothing left running (CLK
                                                      * USB: not while MENU > USB AUDIO reconnects, ui_menu.c) */
                midi_clock.tempo_valid = 0;
            } else {
                seq_n = midi_clock_advance(fm1_ms);
            }
        }
        pr = mute_bar(seq_n, midi_clock.pulse_samples > MUTE_LEAD ? midi_clock.pulse_samples : MUTE_LEAD);
        for (i = 0; pr && i < NTRK; i++)            /* (after the block's keys and MIDI: a live hit in the bar's block
                                                     * counts as one just before the bar) */
            if ((pr >> i) & 1u)
                drum_cut(&trk[i]);
#if FELUCCA_BLE
        bt_fml_adv();                                /* (bt_fml.c: FM-Link's leader moves with the clock) */
#endif
    }
    if (rp.on | ((perf_held >> PF_T1) & 0xFFu))
        rep_keys(n);                                 /* REPEAT STEP: the held tracks (their steps paused below) */
    run = !clock_mode || midi_clock.have_pulse || !song.playing;   /* following: step 0 / the resumed step on the first
                                                     * pulse; stopped, seq_tick counts ACID's gates in real time */
    cue_block(n, seq_n, run);                        /* cue.c: this block's fade; a queued switch's boundary */
    if (run) {
        if (chain.running)
            chain_tick(seq_n);                       /* song.c: a row ends in this block -> the next one */
        arp_block(seq_n);                            /* the arpeggiator (before the steps: a note it records into the
                                                      * step about to play replaces that step's hit) */
        for (i = 0; i < NTRK; i++)
            seq_tick(&trk[i], seq_n);
        sarp_block(seq_n);                           /* the STEPS arps the steps began (before grids_tick moves its
                                                      * clock: their grid is arp_run's) */
        for (i = 0; i < NTRK; i++)                   /* ARP DEST L.TUN R.TUN F.CUT: the note held there until the arp's
                                                      * next one; MODE OFF or another DEST, gone */
            if (trk[i].adst && (!arp_on(&trk[i]) || arp_dest(&trk[i]) != trk[i].adst)) {
                trk[i].adst = 0;
                trk[i].anote = 0;
            }
        grids_tick(seq_n);
        chain.cut = 0;
    }
    mout_block(n, run);                             /* midi_out.c: SYNC's Clocks on the own clock (after grids_tick) */
    if (song.playing)
        song.tick++;
}

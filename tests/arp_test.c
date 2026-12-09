/* SPDX-License-Identifier: GPL-3.0-only
 * Drum machine fork: 2026 DEADACTIVE */
/* The arpeggiator (seq.c arp_*): KEYS on a track whose ARP MODE is on. Its notes in the block a step of a track at the
 * arp's RATE plays (every RATE, SWING, a tempo with remainders, an external clock), stopped on the tempo from the first
 * key; MODE's orders and OCT, LATCH, ACCNT and SLIDE; a drum transposed; live recording into the steps; the cost of a
 * block. SRC STEPS: each step that plays starts an arpeggio over CHORD from its note (its grid, its length, TIE, a
 * rest, PROB, a CHORD lock, the step's accent, no recording, the keys left alone, its cost with every track on it).
 * DEST: the arp's fifth as the frequency ratio 2^(7/12) on the track's pitch, its LAYER, RESON and FILTER, another
 * track's pitch (MUTE on either silencing it).
 * Hits are logged as perform_test.c logs them (a voice's age changes). */
#include <time.h>
#include "drum_host.h"

static int fails;
static int check(const char *what, int ok)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        fails++;
    return ok;
}

#define RH 1024u
static uint32_t rh_at[NTRK][RH], rh_n[NTRK], rh_blk;
static uint8_t rh_vel[NTRK][RH];
static int8_t rh_nt[NTRK][RH];
static void rh_reset(void)
{
    memset(rh_n, 0, sizeof rh_n);
    rh_blk = 0;
}
static uint32_t newest_vel(const track_t *t)
{
    uint32_t i, a = 0, v = 0;
    for (i = 0; i < NDV; i++)
        if (t->v[i].active && t->v[i].age >= a) {
            a = t->v[i].age;
            v = t->v[i].vel;
        }
    return v;
}
static void rh_block(void)                           /* one block, logging each track's hits (block, velocity, note) */
{
    uint32_t k, age[NTRK];
    for (k = 0; k < NTRK; k++)
        age[k] = hit_age(&trk[k]);
    render_mix(0, 0, CTL);
    for (k = 0; k < NTRK; k++)
        if (hit_age(&trk[k]) != age[k] && rh_n[k] < RH) {
            rh_vel[k][rh_n[k]] = (uint8_t)newest_vel(&trk[k]);
            rh_nt[k][rh_n[k]] = trk[k].nt;
            rh_at[k][rh_n[k]++] = rh_blk;
        }
    rh_blk++;
}
static void rh_run(uint32_t blocks)
{
    while (blocks--)
        rh_block();
}
/* the hits of track a in [from, to) are track b's there (within tol blocks), at least min */
static int rh_same(uint32_t a, uint32_t b, uint32_t from, uint32_t to, uint32_t tol, uint32_t min)
{
    uint32_t i = 0, j = 0, n = 0;
    while (i < rh_n[a] && rh_at[a][i] < from)
        i++;
    while (j < rh_n[b] && rh_at[b][j] < from)
        j++;
    for (; i < rh_n[a] && rh_at[a][i] < to; i++, j++, n++)
        if (j >= rh_n[b] || rh_at[b][j] + tol < rh_at[a][i] || rh_at[a][i] + tol < rh_at[b][j]) {
            printf("      T%u hit %u at block %u, T%u's at %u\n", a + 1u, n, rh_at[a][i], b + 1u,
                   j < rh_n[b] ? rh_at[b][j] : 0u);
            return 0;
        }
    if (j < rh_n[b] && rh_at[b][j] < to) {
        printf("      T%u missed T%u's hit at block %u\n", a + 1u, b + 1u, rh_at[b][j]);
        return 0;
    }
    return n >= min;
}
static uint32_t rh_count(uint32_t k, uint32_t from, uint32_t to)
{
    uint32_t i, n = 0;
    for (i = 0; i < rh_n[k]; i++)
        n += rh_at[k][i] >= from && rh_at[k][i] < to;
    return n;
}
static uint32_t rh_first(uint32_t k, uint32_t from)
{
    uint32_t i;
    for (i = 0; i < rh_n[k]; i++)
        if (rh_at[k][i] >= from)
            return i;
    return rh_n[k];
}

#define C4 7u                                        /* key index from F3 */
#define E4 11u
#define G4 14u
#define D4 9u
static void keys(uint32_t mask) { fm1_in.notes = mask; }
/* a clean machine at bpm, nothing on any step, the reference track 8 a muted HATC; track 1 ACID (or model m), selected,
 * KEYS, ARP MODE mode at RATE rate */
static void arp_fresh(int32_t bpm, uint32_t m, uint32_t mode, uint32_t rate)
{
    uint32_t k, s;
    host_init();
    song.g[G_BPM] = (int16_t)bpm;
    for (k = 0; k < NTRK; k++)
        for (s = 0; s < NSTEP; s++)
            memset(&trk[k].step[s], 0, sizeof trk[k].step[s]);
    old_set_model(&trk[0], m);
    old_set_model(&trk[7], DM_HATC);
    trk[7].p[P_LEVEL] = 0;
    song.sel = 0;
    song.seq_mode = 3;
    arp_set(&trk[0], P_AMODE, (int16_t)mode);
    arp_set(&trk[0], P_ARATE, (int16_t)rate);
    rh_reset();
}
static void ref_track(uint32_t div)                  /* track 8: every step on at DIV div */
{
    uint32_t s;
    trk[7].p[P_SDIV] = (int16_t)div;
    for (s = 0; s < NSTEP; s++)
        trk[7].step[s].on = 1;
}

static const char *const RATE_NAME[6] = {"1/4", "1/8", "8T", "1/16", "16T", "1/32"};

/* playing: each RATE's notes in the blocks a track at that DIV plays its steps (the chord held from mid-step, the first
 * note on the next grid point), SWING and a tempo with remainders too */
static void grid_case(uint32_t r, int32_t bpm, int32_t swing)
{
    uint32_t press;
    char what[160];
    arp_fresh(bpm, DM_ACID, 1, r);
    song.g[G_SWING] = (int16_t)swing;
    ref_track(ARP_DIV[r]);
    transport_req = 1;
    rh_run(97);                                      /* mid-1/16 */
    press = rh_blk;
    keys(1u << C4 | 1u << E4);
    rh_run(3000);
    snprintf(what, sizeof what, "ARP %s at %d BPM%s: each note in the block a %s track's step plays", RATE_NAME[r], bpm,
             swing ? ", SWING 60" : "", RATE_NAME[r]);
    check(what, rh_same(0, 7, press + 2u, rh_blk, 0, r ? 6u : 3u) && rh_at[0][rh_first(0, press)] >= press);
    keys(0);
    rh_run(4);
}
static void test_grid(void)
{
    uint32_t r;
    for (r = 0; r < 6u; r++)
        grid_case(r, 120, 0);
    for (r = 0; r < 6u; r++)
        grid_case(r, 97, 0);
    grid_case(1, 120, 60);
    grid_case(3, 120, 60);
    grid_case(5, 97, 60);
    grid_case(3, 233, 0);
}

/* the chord pressed in the block of a grid point (a late press within a quarter step): its first note at once */
static void test_late_press(void)
{
    uint32_t press, i, ok;
    arp_fresh(120, DM_ACID, 1, 3);
    ref_track(2);
    transport_req = 1;
    rh_run(1);
    while (rh_n[7] < 3u)
        rh_block();
    press = rh_blk + 1u;                             /* a block after track 8's third step */
    rh_block();
    keys(1u << C4);
    rh_block();
    i = rh_first(0, press);
    ok = i < rh_n[0] && rh_at[0][i] == press;
    rh_run(2000);
    check("ARP: a chord a block after a grid point: its first note at once, then on the grid",
          ok && rh_same(0, 7, press + 1u, rh_blk, 0, 10u));
    keys(0);
}

/* stopped: the first key's note at once, then a note every arp step at the tempo (1/16 at 120 BPM: 5512.5 samples) */
static void test_stopped(void)
{
    uint32_t i, ok = 1, first;
    arp_fresh(120, DM_ACID, 1, 3);
    rh_run(10);
    first = rh_blk;
    keys(1u << C4 | 1u << E4 | 1u << G4);
    rh_run(44100u / CTL * 2u);
    ok &= rh_n[0] >= 16u && rh_at[0][0] == first;
    for (i = 1; ok && i < 16u; i++) {
        uint32_t want = first + (uint32_t)((double)i * 5512.5 / CTL);
        ok &= rh_at[0][i] >= want && rh_at[0][i] <= want + 1u;
    }
    check("ARP stopped: the first note at the press, then every 1/16 at the tempo (the block of each)", ok);
    keys(0);
    rh_run(20);
    i = rh_n[0];
    rh_run(1000);
    check("ARP stopped: the keys let go (LATCH OFF): no more notes", rh_n[0] == i);
}

/* PLAY with a chord held: the arp moves onto the transport's grid (its first note with step 0) */
static void test_play_while_held(void)
{
    uint32_t play;
    arp_fresh(120, DM_ACID, 1, 3);
    ref_track(2);
    keys(1u << C4 | 1u << G4);
    rh_run(333);
    play = rh_blk;
    transport_req = 1;
    rh_run(2000);
    check("ARP: PLAY with a chord held: from step 0 on the transport's grid", rh_same(0, 7, play, rh_blk, 0, 10u));
    keys(0);
}

/* MODE: the orders over OCT octaves */
static int order_case(uint32_t mode, uint32_t oct, uint32_t keys_mask, const int8_t *want, uint32_t n)
{
    uint32_t i, ok;
    arp_fresh(120, DM_K909, mode, 3);
    arp_set(&trk[0], P_AOCT, (int16_t)oct);
    keys(keys_mask);
    rh_run(44100u / CTL * 3u);
    ok = rh_n[0] >= n;
    for (i = 0; ok && i < n; i++)
        ok &= rh_nt[0][i] == want[i];
    if (!ok)
        for (i = 0; i < n && i < rh_n[0]; i++)
            printf("      note %u: %d (want %d)\n", i, rh_nt[0][i], want[i]);
    keys(0);
    rh_run(4);
    return (int)ok;
}
static void test_orders(void)
{
    static const int8_t UP2[] = {0, 4, 7, 12, 16, 19, 0, 4};
    static const int8_t DOWN[] = {7, 4, 0, 7, 4, 0};
    static const int8_t UPDN2[] = {0, 7, 12, 19, 12, 7, 0, 7, 12};
    static const int8_t PLAYD[] = {0, 7, 2, 0, 7, 2};     /* as pressed: C4 (first block), then G4, then D4 */
    uint32_t i, ok = 1, seen = 0;
    check("ARP UP, OCT 2: C E G, an octave up, again (a drum transposed by each note)",
          order_case(1, 2, 1u << C4 | 1u << E4 | 1u << G4, UP2, 8));
    check("ARP DOWN: G E C", order_case(2, 1, 1u << C4 | 1u << E4 | 1u << G4, DOWN, 6));
    check("ARP UP-DN, OCT 2: C G C' G' C' G C ... (the top and the bottom once)",
          order_case(3, 2, 1u << C4 | 1u << G4, UPDN2, 9));
    arp_fresh(120, DM_K909, 4, 3);                    /* PLAYD: the order pressed */
    keys(1u << C4);
    rh_run(1);
    keys(1u << C4 | 1u << G4);
    rh_run(1);
    keys(1u << C4 | 1u << G4 | 1u << D4);
    rh_run(44100u / CTL * 2u);
    for (i = 0; i < 6u; i++)
        ok &= rh_nt[0][i] == PLAYD[i];
    check("ARP PLAYD: the notes in the order pressed (C G D)", ok && rh_n[0] >= 6u);
    keys(0);
    rh_run(4);
    arp_fresh(120, DM_K909, 5, 5);                    /* RND, OCT 2, 1/32 */
    arp_set(&trk[0], P_AOCT, 2);
    keys(1u << C4 | 1u << E4);
    rh_run(44100u / CTL * 3u);
    ok = rh_n[0] > 40u;
    for (i = 0; i < rh_n[0]; i++) {
        int32_t v = rh_nt[0][i];
        ok &= v == 0 || v == 4 || v == 12 || v == 16;
        seen |= 1u << (v & 31);
    }
    check("ARP RND, OCT 2: only the chord's notes over 2 octaves, each of them", ok && seen == (1u | 1u << 4 | 1u << 12 | 1u << 16));
    keys(0);
}

/* LATCH: the chord plays on after the keys are let go; a new chord (pressed with none held) replaces it; MODE OFF
 * ends it */
static void test_latch(void)
{
    uint32_t n, i, ok = 1;
    arp_fresh(120, DM_K909, 1, 3);
    arp_set(&trk[0], P_ALATCH, 1);
    keys(1u << C4 | 1u << E4);
    rh_run(100);
    keys(0);
    n = rh_n[0];
    rh_run(1000);
    check("ARP LATCH: the chord plays on after the keys are let go", rh_n[0] > n + 4u && arp[0].n == 2u);
    keys(1u << G4);
    rh_run(2);
    n = rh_n[0];
    rh_run(500);
    for (i = n; i < rh_n[0]; i++)
        ok &= rh_nt[0][i] == 7;
    check("ARP LATCH: a new chord replaces it (G4 alone)", ok && rh_n[0] > n + 1u && arp[0].n == 1u);
    keys(1u << G4 | 1u << C4);
    rh_run(2);
    check("ARP LATCH: a key added while one is held joins the chord", arp[0].n == 2u);
    keys(0);
    rh_run(10);
    arp_set(&trk[0], P_ALATCH, 0);
    rh_run(2);
    check("ARP: LATCH turned off with no key held: the chord ends", arp[0].n == 0u);
    arp_set(&trk[0], P_ALATCH, 1);
    keys(1u << C4);
    rh_run(10);
    keys(0);
    arp_set(&trk[0], P_AMODE, 0);
    rh_run(2);
    n = rh_n[0];
    rh_run(500);
    check("ARP: MODE OFF ends a latched chord", arp[0].n == 0u && rh_n[0] == n);
    keys(1u << D4);
    rh_run(2);
    check("ARP OFF: the keys play the track as KEYS (D4 at once)", rh_n[0] == n + 1u && rh_nt[0][n] == 2 && arp[0].n == 0u);
    keys(0);
}

/* ACCNT: 127 on the pattern's notes, 96 elsewhere (any model: the velocity) */
static void test_accent(void)
{
    uint32_t i, ok = 1;
    arp_fresh(120, DM_K909, 1, 3);
    arp_set(&trk[0], P_AACC, 2);                             /* 2ND: every 2nd note */
    keys(1u << C4 | 1u << E4 | 1u << G4);
    rh_run(44100u / CTL * 2u);
    for (i = 0; i < 12u; i++)
        ok &= rh_vel[0][i] == (i % 2u == 1u ? 127u : 96u);
    check("ARP ACCNT 2ND: every 2nd note at 127, the others at 96", ok && rh_n[0] >= 12u);
    keys(0);
    rh_run(4);
    arp_fresh(120, DM_K909, 1, 3);
    arp_set(&trk[0], P_AACC, 1);                             /* 1ST: each pass's first */
    keys(1u << C4 | 1u << E4 | 1u << G4);
    rh_run(44100u / CTL * 2u);
    for (i = 0, ok = 1; i < 12u; i++)
        ok &= rh_vel[0][i] == (i % 3u == 0u ? 127u : 96u);
    check("ARP ACCNT 1ST: the first note of each pass at 127", ok && rh_n[0] >= 12u);
    keys(0);
}

/* SLIDE on ACID: a slid note glides into the next (the same voice, no restart; the gate open between); GATE: the
 * gate closes at its share of the arp step */
static void test_slide_gate(void)
{
    track_t *t = &trk[0];
    uint32_t b, age, glides = 0, restarts = 0, nt = 0, closed = 0, open_n = 0;
    arp_fresh(120, DM_ACID, 1, 3);
    arp_set(t, P_ASLIDE, 4);                               /* ALL */
    keys(1u << C4 | 1u << G4);
    rh_run(2);
    age = t->v[0].age;
    for (b = 0; b < 2000u; b++) {
        int32_t pitch = t->v[0].x[1];
        render_mix(0, 0, CTL);
        if (t->v[0].x[1] != pitch) {
            nt++;
            if (t->v[0].age == age)
                glides++;
            else
                restarts++;
            age = t->v[0].age;
        }
        closed += !(t->v[0].x[2] & 1);
    }
    check("ARP SLIDE ALL on ACID: every note glides on (one voice, the gate never closes)", nt >= 10u && glides == nt &&
          !restarts && !closed);
    keys(0);
    rh_run(4);
    arp_fresh(120, DM_ACID, 1, 3);
    arp_set(t, P_AGATE, 5);                                /* 50 % of a 1/16: 2756 samples, 86 blocks */
    keys(1u << C4);
    rh_run(1);
    for (b = 0; b < 172u; b++) {                      /* (one arp step: 5512 samples) */
        render_mix(0, 0, CTL);
        open_n += (t->v[0].x[2] & 1) != 0;
    }
    check("ARP GATE 50 % on ACID: the gate open half the arp step", open_n >= 84u && open_n <= 88u);
    keys(0);
    rh_run(4);
    arp_fresh(120, DM_K909, 1, 3);
    arp_set(t, P_ASLIDE, 4);
    check("ARP on a drum: SLIDE and GATE have no knob (no glide, no note length)", track_desc(t, P_ASLIDE) == &TP_NONE &&
          track_desc(t, P_AGATE) == &TP_NONE);
}

/* live record: armed and playing, each arp note into its step (NOTE, ON), one note a step; the step the note went into
 * does not hit again (rskip): the hits are the arp's */
static void test_record(void)
{
    uint32_t s, ok = 1, n;
    arp_fresh(120, DM_ACID, 1, 3);
    song.rec = 1u;
    transport_req = 1;
    rh_run(3);
    keys(1u << C4 | 1u << E4 | 1u << G4);
    rh_run(16u * 5512u / CTL + 40u);                  /* 16 steps (C4 at the press: step 0; E4 there after the wrap) */
    keys(0);
    for (s = 1; s < 16u; s++)
        ok &= trk[0].step[s].on && trk[0].step[s].nt == (int8_t)(s % 3u == 0u ? 0 : s % 3u == 1u ? 4 : 7);
    n = rh_count(0, 0, rh_blk);
    check("ARP live record (1/16 on a 1/16 track): every note into its step in turn, its NOTE", ok);
    check(".. and no step hit twice (the hits are the arp's 16 and the steps' own after the keys let go)", n >= 16u && n <= 18u);
    arp_fresh(120, DM_ACID, 1, 5);                    /* 1/32 on a 1/16 track: the step's first note only */
    song.rec = 1u;
    transport_req = 1;
    rh_run(3);
    keys(1u << C4 | 1u << G4);
    rh_run(8u * 5512u / CTL + 20u);
    keys(0);
    for (s = 1, ok = 1; s < 8u; s++)
        ok &= trk[0].step[s].on && trk[0].step[s].nt == 0;   /* (C4 G4 C4 G4 ...: the on-step ones are C4) */
    check("ARP 1/32 recorded on a 1/16 track: one note a step (the step's first)", ok);
}

/* following a MIDI clock (CLK USB, a little slower than 120 BPM): the notes on the clock's 1/16s, as a 1/16 track's */
static void test_clock(void)
{
    double pulse = FS * 60.0 / 120.0 / 24.0, next = 0.0;
    uint64_t now = 0;
    uint32_t b, press = 0;
    arp_fresh(120, DM_ACID, 1, 3);
    ref_track(2);
    song.g[G_CLOCK] = 1;
    render_mix(0, 0, CTL);
    fm1_ms = 0;
    midi_enqueue(0x0Fu | 0xFAu << 8, 1u);
    for (b = 0; b < 3000u; b++) {
        while (next < (double)(now + CTL)) {
            fm1_ms = (uint32_t)(next * 1000.0 / FS);
            midi_enqueue(0x0Fu | 0xF8u << 8, 1u);
            next += pulse * 1.07;
        }
        fm1_ms = (uint32_t)((now + CTL) * 1000u / FS);
        if (b == 701u) {
            press = rh_blk;
            keys(1u << C4 | 1u << E4);
        }
        rh_block();
        now += CTL;
    }
    check("CLK USB: ARP 1/16 on the clock's 1/16s (as a 1/16 track following it)", rh_same(0, 7, press + 2u, rh_blk, 0, 10u));
    keys(0);
    song.g[G_CLOCK] = 0;
    render_mix(0, 0, CTL);
}

/* the arp's cost, its heaviest: an 8-note chord, OCT 4, UP-DN at 1/32 and 240 BPM (16 notes a second), the kit
 * playing every 1/16 on the other tracks. arp_block timed alone (the timer's own cost taken off), its slowest block
 * (the one with the note: drum_play) next to a whole block */
#ifndef __SANITIZE_ADDRESS__
static uint64_t ns_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}
static void test_cost(void)
{
    uint32_t b, k, s, n = 0;
    uint64_t t0, d, all = 0, a = 0, amed, tmr = ~0ull, nb[256];
    arp_fresh(240, DM_ACID, 3, 5);
    for (k = 1; k < NTRK; k++)
        for (s = 0; s < 16u; s++)
            trk[k].step[s].on = 1;
    arp_set(&trk[0], P_AOCT, 4);
    keys(0x5555u);                                    /* 8 keys */
    transport_req = 1;
    rh_run(4);
    for (b = 0; b < 1000u; b++) {
        t0 = ns_now();
        d = ns_now() - t0;
        tmr = d < tmr ? d : tmr;
    }
    for (b = 0; b < 20000u; b++) {
        uint32_t was = arp[0].idx;
        t0 = ns_now();
        arp_block(CTL / 2u);                          /* (half a block each: the arp's time goes on as one block's) */
        d = ns_now() - t0 - tmr;
        a += d;
        if (arp[0].idx != was && n < 256u)
            nb[n++] = d;
        t0 = ns_now();
        render_mix(0, 0, CTL);                        /* (its own arp_block, the other half) */
        all += ns_now() - t0 - tmr;
    }
    for (b = 0; b < n; b++)                           /* the note blocks sorted: their median (the host is no RTOS: */
        for (k = b + 1u; k < n; k++)                  /*  a preempted one says nothing) */
            if (nb[k] < nb[b]) {
                d = nb[b];
                nb[b] = nb[k];
                nb[k] = d;
            }
    amed = n ? nb[n / 2u] : 0;
    printf("      host ns: arp_block %llu a block on average, %llu a note's block (median), a whole block %llu; %u notes\n",
           (unsigned long long)(a / 20000u), (unsigned long long)amed, (unsigned long long)(all / 20000u), n);
    check("ARP at its heaviest: arp_block under 2 % of a block on average, a note's block under 25 %",
          n > 100u && a * 50u < all && amed * 4u < all / 20000u);
    keys(0);
}
#endif

/* ---- SRC STEPS (seq.c sarp_*): the steps make the arpeggios */
/* arp_fresh, SRC STEPS, CHORD chord, track 1's steps at DIV div (N_DIV id: 0 = 1/4, 2 = 1/16) */
static void steps_fresh(int32_t bpm, uint32_t rate, uint32_t chord, uint32_t div)
{
    arp_fresh(bpm, DM_ACID, 1, rate);
    arp_set(&trk[0], P_ASRC, 1);
    arp_set(&trk[0], P_ACHORD, (int16_t)chord);
    trk[0].p[P_SDIV] = (int16_t)div;
}
static void step_on(uint32_t s, int32_t nt) { trk[0].step[s].on = 1; trk[0].step[s].nt = (int8_t)nt; }
/* track 1's notes from hit i on are want[0..n) */
static int notes_are(uint32_t i, const int8_t *want, uint32_t n)
{
    uint32_t j;
    for (j = 0; j < n; j++)
        if (i + j >= rh_n[0] || rh_nt[0][i + j] != want[j]) {
            printf("      note %u: %d, wanted %d\n", j, i + j < rh_n[0] ? rh_nt[0][i + j] : 99, want[j]);
            return 0;
        }
    return 1;
}
#define Q_BLK(q) ((uint32_t)((q) * 22050.0 / CTL))   /* q quarters at 120 BPM in blocks */

/* one step tied over the bar: its arpeggio on the grid of a track at the arp's RATE, MODE UP over the chord */
static void steps_grid_case(uint32_t r, int32_t bpm, int32_t swing)
{
    static const int8_t maj[9] = {0, 4, 7, 0, 4, 7, 0, 4, 7};
    uint32_t s, f, bar = 4u * DIV_DEN[ARP_DIV[r]];   /* (the notes in the pattern's bar: then step 1 anew) */
    char what[160];
    steps_fresh(bpm, r, 2, 2);
    song.g[G_SWING] = (int16_t)swing;
    ref_track(ARP_DIV[r]);
    step_on(0, 0);
    for (s = 1; s < 16u; s++) {
        step_on(s, 0);
        trk[0].step[s].tie = 1;
    }
    transport_req = 1;
    rh_run(3000);
    f = rh_n[0] ? rh_at[0][0] : 0u;
    snprintf(what, sizeof what, "STEPS, ARP %s at %d BPM%s: the tied step's arpeggio in the blocks a %s track plays, "
             "C E G C ..", RATE_NAME[r], bpm, swing ? ", SWING 60" : "", RATE_NAME[r]);
    if (bar > rh_n[0])
        bar = rh_n[0];
    if (!check(what, rh_n[0] >= (r ? 6u : 4u) && rh_same(0, 7, f, rh_blk, 0, r ? 6u : 3u) &&
                     notes_are(0, maj, bar < 9u ? bar : 9u)))
        for (s = 0; s < 6u; s++)
            printf("      hit %u: T1 block %u note %d, T8 block %u\n", s, rh_at[0][s], rh_nt[0][s], rh_at[7][s]);
}
static void test_steps_grid(void)
{
    steps_grid_case(0, 120, 0);
    steps_grid_case(1, 120, 0);
    steps_grid_case(3, 120, 0);
    steps_grid_case(5, 120, 0);
    steps_grid_case(3, 97, 0);
    steps_grid_case(4, 97, 0);
    steps_grid_case(3, 120, 60);
    steps_grid_case(1, 97, 60);
}

/* quarter steps, RATE 1/16: each step four notes from its own note (CHORD MIN, OCT 1: the root again on the 4th) */
static void test_steps_length(void)
{
    static const int8_t want[16] = {0, 3, 7, 0, 2, 5, 9, 2, 5, 8, 12, 5, -5, -2, 2, -5};
    static const int8_t want2[4] = {0, 3, 7, 0};
    uint32_t b0;
    steps_fresh(120, 3, 3, 0);
    step_on(0, 0);
    step_on(1, 2);
    step_on(2, 5);
    step_on(3, -5);
    transport_req = 1;
    rh_run(Q_BLK(4) + 4u);
    check("STEPS: each quarter step four 1/16 notes over its own note (MIN: root, 3rd, 5th, root)",
          rh_n[0] == 16u && notes_are(0, want, 16));
    check(".. the notes start at the step: the step's hit and the arpeggio's first are one", rh_at[0][0] <= 1u);
    steps_fresh(120, 3, 3, 0);                        /* a rest ends it, the next step begins anew */
    step_on(0, 0);
    step_on(2, 0);
    transport_req = 1;
    rh_run(Q_BLK(3) + 4u);
    b0 = rh_n[0] > 4u ? rh_at[0][4] : 0u;
    check("STEPS: a rest ends the arpeggio (nothing in it), the next step starts its pattern from the root",
          rh_n[0] == 8u && rh_count(0, Q_BLK(1) + 2u, Q_BLK(2) - 2u) == 0u && notes_are(0, want2, 4) &&
          notes_are(4, want2, 4) && b0 + 2u >= Q_BLK(2) && b0 <= Q_BLK(2) + 2u);
}

/* TIE: the arpeggio runs on through the tied step (its pattern going on); PROB 0 %: the step skipped ends it */
static void test_steps_tie_prob(void)
{
    static const int8_t want[8] = {0, 4, 7, 0, 4, 7, 0, 4};
    steps_fresh(120, 3, 2, 0);
    step_on(0, 0);
    step_on(1, 9);
    trk[0].step[1].tie = 1;                           /* (a TIE's own NOTE: not used) */
    transport_req = 1;
    rh_run(Q_BLK(3) + 4u);
    check("STEPS: a TIE step lets the arpeggio run on, its pattern going on (8 notes over two quarters, then a rest)",
          rh_n[0] == 8u && notes_are(0, want, 8));
    steps_fresh(120, 3, 2, 0);
    step_on(0, 0);
    step_on(1, 5);
    trk[0].step[1].cond = 1;                          /* PROB 0 % */
    step_on(2, 7);
    transport_req = 1;
    rh_run(Q_BLK(3) + 4u);
    check("STEPS: a step its PROB skips plays nothing and ends the one before (4 + 0 + 4 notes)",
          rh_n[0] == 8u && rh_nt[0][4] == 7 && rh_count(0, Q_BLK(1) + 2u, Q_BLK(2) - 2u) == 0u);
}

/* CHORD locked on a step: that step's arpeggio over it, the others over the track's; every CHORD's intervals */
static void test_steps_chord(void)
{
    static const int8_t want[8] = {0, 4, 7, 0, 0, 3, 7, 10};
    static const int8_t iv[9][5] = {{0, 0, 0, 0, 1}, {0, 7, 0, 7, 2}, {0, 4, 7, 0, 3}, {0, 3, 7, 0, 3}, {0, 2, 7, 0, 3},
                                    {0, 5, 7, 0, 3}, {0, 4, 7, 11, 4}, {0, 3, 7, 10, 4}, {0, 4, 7, 10, 4}};
    uint32_t c, ok = 1;
    int16_t v;
    steps_fresh(120, 3, 2, 0);
    step_on(0, 0);
    step_on(1, 0);
    lock_set(0, 1, P_ACHORD, 7);                     /* MIN7 on step 2 */
    transport_req = 1;
    rh_run(Q_BLK(2) + 4u);
    check("STEPS: a step's CHORD lock (MIN7) for its arpeggio, the track's CHORD (MAJ) for the others",
          lock_get(0, 1, P_ACHORD, &v) && v == 7 && rh_n[0] == 8u && notes_are(0, want, 8));
    {
        static lk_bank_t b;
        b = mo.b;
        lk_seal(&b, 3);
        check(".. a lock bank holding a CHORD lock is a valid one (saved and loaded)", b.count == 1u && lk_valid(&b, 3));
    }
    for (c = 0; c < 9u; c++) {
        int8_t w[4];
        uint32_t j;
        steps_fresh(120, 3, c, 0);
        arp_set(&trk[0], P_AOCT, 1);
        step_on(0, 0);
        transport_req = 1;
        rh_run(Q_BLK(1) - 2u);
        for (j = 0; j < 4u; j++)
            w[j] = iv[c][j % (uint32_t)iv[c][4]];
        ok &= rh_n[0] == 4u && notes_are(0, w, 4);
    }
    check("STEPS: CHORD OCT 5TH MAJ MIN SUS2 SUS4 MAJ7 MIN7 DOM7: their intervals, UP", ok);
    steps_fresh(120, 3, 0, 0);
    arp_set(&trk[0], P_AOCT, 2);
    step_on(0, 0);
    transport_req = 1;
    rh_run(Q_BLK(1) - 2u);
    {
        static const int8_t oct[4] = {0, 12, 0, 12};
        check("STEPS: CHORD OCT with OCT 2: the step's note and its octave", rh_n[0] == 4u && notes_are(0, oct, 4));
    }
}

/* the step's accent: its notes at 127, the others' at 96 (ACCNT OFF); the keys do not reach a STEPS arp; armed, the
 * steps stay as they are (no note recorded) */
static void test_steps_acc_rec(void)
{
    uint32_t i, ok = 1;
    step_t before[NSTEP];
    steps_fresh(120, 3, 2, 0);
    step_on(0, 0);
    step_on(1, 0);
    trk[0].step[1].acc = 1;
    transport_req = 1;
    rh_run(Q_BLK(2) + 4u);
    for (i = 0; i < 8u && i < rh_n[0]; i++)
        ok &= rh_vel[0][i] == (i < 4u ? 96u : 127u);
    check("STEPS: an accented step's arpeggio at 127, a plain one's at 96 (ACCNT OFF)", rh_n[0] == 8u && ok);
    steps_fresh(120, 3, 2, 2);
    step_on(0, 0);
    step_on(4, 5);
    memcpy(before, trk[0].step, sizeof before);
    song.rec = 1u;
    transport_req = 1;
    rh_run(Q_BLK(4));
    check("STEPS, armed and playing: the steps unchanged (the arpeggios record nothing)",
          rh_n[0] >= 2u && !memcmp(before, trk[0].step, sizeof before));
    song.rec = 0;
    keys(1u << C4 | 1u << G4);
    rh_run(40);
    check(".. keys held: no KEYS arp (the keys play as without the arp)", !arp[0].n && arp_at(0) == 0);
    keys(0);
    rh_run(4);
    steps_fresh(120, 3, 2, 2);
    step_on(0, 0);
    transport_req = 1;
    rh_run(10);
    transport_req = 2;
    rh_run(4);
    check("STEPS: STOP ends the arpeggio", !sarp[0].n);
}

/* ---- DEST: a STEPS arp's C then G (CHORD 5TH, UP) on a SAMPLE track with a LAYER; each place measured at each note */
#include <math.h>
static const dvoice_t *newest(const dvoice_t *v)    /* the newest of a track's NDV voices (main or layer) */
{
    const dvoice_t *b = 0;
    uint32_t i;
    for (i = 0; i < NDV; i++)
        if (v[i].active && (!b || v[i].age > b->age))
            b = &v[i];
    return b;
}
static double g_hz(int32_t cut)                      /* filter.c flt_coef's g at cut -> its frequency */
{
    int32_t i = clamp(cut, 0, 127 << 8) >> 8;
    double g = SVF_G24[i];
    if (i < 127)
        g += ((double)SVF_G24[i + 1] - g) * (cut & 255) / 256.0;
    return atan(g / 16777216.0) * FS / M_PI;
}
static int near(double r, double want, double tol) { return fabs(r / want - 1.0) < tol; }
typedef struct { double inc, lay, rs, cut; uint32_t k; } dest_at_t;
/* DEST d (track k sounding): the first two notes' main voice rate, layer rate, RESON offset, cutoff */
static uint32_t dest_run(uint32_t d, uint32_t k, dest_at_t *at)
{
    uint32_t n = 0, b;
    steps_fresh(120, 3, 1, 0);
    old_set_model(&trk[0], DM_SMPL);
    old_set_model(&trk[3], DM_SMPL);
    trk[0].p[P_LLEVEL] = 100;
    trk[0].p[P_RMODEL] = 1;
    trk[0].p[P_RKEY] = 0;
    trk[0].p[P_FTYPE] = 1;
    trk[0].p[P_FCUT] = 64;
    arp_set(&trk[0], P_ADEST, (int16_t)d);
    step_on(0, 0);
    transport_req = 1;
    for (b = 0; b < Q_BLK(1) - 4u && n < 2u; b++) {
        rh_block();
        if (rh_n[k] > n) {
            const dvoice_t *v = newest(trk[k].v), *l = newest(trk[k].lv);
            uint32_t j;
            for (j = 0; j < 80u; j++)                   /* (RESON: a ringing line glides to it) */
                rh_block();
            at[n].inc = v ? (double)v->sv.s[5] : 0.0;
            at[n].lay = l ? (double)l->sv.s[5] : 0.0;
            at[n].rs = trk[k].rs.kq / 256.0;
            at[n].cut = g_hz(flt_cut(&trk[k]));
            at[n].k = k;
            n = rh_n[k];
        }
    }
    return n;
}
static void test_steps_dest(void)
{
    dest_at_t at[2];
    double fifth = pow(2.0, 7.0 / 12.0);
    uint32_t n, i;
    memset(at, 0, sizeof at);
    n = dest_run(ADST_PITCH, 0, at);
    check("DEST PITCH: the fifth on the track's voice and its layer (x 2^(7/12)); RESON and FILTER where they were",
          n == 2u && at[0].inc > 0.0 && near(at[1].inc / at[0].inc, fifth, 0.002) && near(at[1].lay / at[0].lay, fifth, 0.002) &&
          at[1].rs == 0.0 && at[1].cut == at[0].cut);
    n = dest_run(ADST_LTUN, 0, at);
    check("DEST L.TUN: the voice stays on the root, the layer a fifth up (x 2^(7/12))", n == 2u && at[0].lay > 0.0 &&
          at[1].inc == at[0].inc && near(at[1].lay / at[0].lay, fifth, 0.002) && trk[0].adst == ADST_LTUN);
    n = dest_run(ADST_RTUN, 0, at);
    check("DEST R.TUN: RESON a fifth up (7 semitones whole, KEYF 0), the voice on the root", n == 2u &&
          at[0].rs == 0.0 && near(pow(2.0, at[1].rs / 12.0), fifth, 1e-9) && at[1].inc == at[0].inc);
    n = dest_run(ADST_FCUT, 0, at);
    check("DEST F.CUT: the cutoff a fifth up (x 2^(7/12) in Hz, within 0.1 %), the voice on the root", n == 2u &&
          near(at[1].cut / at[0].cut, fifth, 0.001) && at[1].inc == at[0].inc);
    printf("      F.CUT: %.1f Hz -> %.1f Hz (x %.4f, a fifth x %.4f)\n", at[0].cut, at[1].cut, at[1].cut / at[0].cut, fifth);
    n = dest_run(ADST_T1 + 3u, 3, at);
    check("DEST T4: the notes on track 4's voice (x 2^(7/12)), track 1 silent", n == 2u && rh_n[0] == 0u &&
          near(at[1].inc / at[0].inc, fifth, 0.002) && trk[3].nt == 7);
    steps_fresh(120, 3, 1, 0);                        /* DEST T4, track 1 muted: nothing; track 4 muted: nothing */
    arp_set(&trk[0], P_ADEST, ADST_T1 + 3u);
    step_on(0, 0);
    trk[0].p[P_MUTE] = 1;
    transport_req = 1;
    rh_run(Q_BLK(1));
    n = rh_n[3];
    steps_fresh(120, 3, 1, 0);
    arp_set(&trk[0], P_ADEST, ADST_T1 + 3u);
    step_on(0, 0);
    trk[3].p[P_MUTE] = 1;
    transport_req = 1;
    rh_run(Q_BLK(1));
    check("DEST T4: track 1's MUTE gates its arpeggio, track 4's MUTE silences it", n == 0u && rh_n[3] == 0u &&
          rh_n[0] == 0u);
    steps_fresh(120, 3, 1, 0);                        /* T4's own steps play on beside the arp's notes */
    arp_set(&trk[0], P_ADEST, ADST_T1 + 3u);
    step_on(0, 0);
    trk[3].p[P_SDIV] = 3;                             /* (1/32: its step 4 between the arp's 1/16s) */
    trk[3].step[3].on = 1;
    trk[3].step[3].nt = 12;
    transport_req = 1;
    rh_run(Q_BLK(1) - 4u);
    for (i = 0, n = 0; i < rh_n[3]; i++)
        n += rh_nt[3][i] == 12;
    check("DEST T4: track 4's own step plays too (its note), the arp's four around it", n == 1u && rh_n[3] == 5u);
    arp_set(&trk[0], P_ADEST, ADST_T1);
    check("DEST: its own track's entry plays as PITCH", arp_dest(&trk[0]) == ADST_PITCH);
    arp_set(&trk[0], P_ADEST, ADST_FCUT);
    trk[0].adst = ADST_FCUT;
    trk[0].anote = 7;
    arp_set(&trk[0], P_AMODE, 0);
    rh_run(2);
    check("DEST F.CUT, MODE OFF: the offset gone", !trk[0].adst && !trk[0].anote);
}

#ifndef __SANITIZE_ADDRESS__
/* the STEPS arps' cost at their heaviest: every track SRC STEPS, DOM7 over OCT 4, UP-DN at 1/32 and 240 BPM, every
 * 1/16 step on (each a new arpeggio): sarp_block timed alone (as test_cost), its note blocks' median */
static void test_steps_cost(void)
{
    uint32_t b, k, s, n = 0, was;
    uint64_t t0, d, all = 0, a = 0, amed, tmr = ~0ull, nb[256];
    arp_fresh(240, DM_ACID, 3, 5);
    for (k = 0; k < NTRK; k++) {
        if (k)
            old_set_model(&trk[k], k & 1u ? DM_ACID : DM_K909);
        arp_set(&trk[k], P_AMODE, 3);
        arp_set(&trk[k], P_ARATE, 5);
        arp_set(&trk[k], P_AOCT, 4);
        arp_set(&trk[k], P_ASRC, 1);
        arp_set(&trk[k], P_ACHORD, 8);
        trk[k].p[P_LEVEL] = 100;
        for (s = 0; s < 16u; s++) {
            trk[k].step[s].on = 1;
            trk[k].step[s].nt = (int8_t)(s & 7u);
        }
    }
    transport_req = 1;
    rh_run(4);
    for (b = 0; b < 1000u; b++) {
        t0 = ns_now();
        d = ns_now() - t0;
        tmr = d < tmr ? d : tmr;
    }
    for (b = 0; b < 20000u; b++) {
        for (k = 0, was = 0; k < NTRK; k++)
            was += sarp[k].idx;
        t0 = ns_now();
        sarp_block(CTL / 2u);
        d = ns_now() - t0 - tmr;
        a += d;
        for (k = 0; k < NTRK; k++)
            was -= sarp[k].idx;
        if (was && n < 256u)
            nb[n++] = d;
        t0 = ns_now();
        render_mix(0, 0, CTL);
        all += ns_now() - t0 - tmr;
    }
    for (b = 0; b < n; b++)
        for (k = b + 1u; k < n; k++)
            if (nb[k] < nb[b]) {
                d = nb[b];
                nb[b] = nb[k];
                nb[k] = d;
            }
    amed = n ? nb[n / 2u] : 0;
    printf("      host ns: sarp_block %llu a block on average, %llu a note's block (median), a whole block %llu; %u note "
           "blocks\n", (unsigned long long)(a / 20000u), (unsigned long long)amed, (unsigned long long)(all / 20000u), n);
    check("STEPS on all 8 tracks at their heaviest: sarp_block under 3 % of a block on average, a note's block under 40 %",
          n > 100u && a * 33u < all && amed * 5u < all / 20000u * 2u);
}
#endif

int main(void)
{
    test_grid();
    test_late_press();
    test_stopped();
    test_play_while_held();
    test_orders();
    test_latch();
    test_accent();
    test_slide_gate();
    test_record();
    test_clock();
    test_steps_grid();
    test_steps_length();
    test_steps_tie_prob();
    test_steps_chord();
    test_steps_acc_rec();
    test_steps_dest();
#ifndef __SANITIZE_ADDRESS__                          /* (timed: not under ASan) */
    test_cost();
    test_steps_cost();
#endif
    printf(fails ? "arp_test: %d FAILED\n" : "arp_test: all passed\n", fails);
    return fails != 0;
}

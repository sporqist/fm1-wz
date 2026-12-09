/* SPDX-License-Identifier: GPL-3.0-only
 * Drum machine fork: 2026 DEADACTIVE */
/* FILTER (spec docs/superpowers/specs/2026-10-08-filter-design.md): a filter on each track's sound, after RESON and
 * before DIST (fx.c mix_part): LP / BP / HP / NOTCH of the models' SVF (dm_dsp.c dsvf_coef: Simper's trapezoidal
 * SVF, as upstream's TRIO; NOTCH = LP + HP). Its own tick takes 64-bit products: a track's block reaches +-2^19 and
 * RESO 127 rings ~7x, beyond dsvf_tick's state clamp. The cutoff is set once per 32-sample block: CUT + ENV x the
 * hit's envelope x its velocity (+ the LFOs, which write CUT / RESO). After the last voice it rings out, then the
 * track goes idle (fring 0): a block with no input that moves by <= 2 within +-64 (~ -66 dB) is the end; while the
 * track sounds it never ends. Coefficients Q24 (flt_coef), the input x 8 inside: no dead band to speak of. */
#define FLT_SMAX (1 << 28)                               /* state clamp (64-bit products: no overflow below it) */
#define FLT_OMAX 524287                                  /* the track's range: mix_part's level product fits */
#define FLT_ENV1 (1 << 24)
#define FLT_IN 3                                         /* the input x 8 inside the filter (precision; headroom) */

#if FELUCCA_HEADPHONE_AUDIO && defined(__PI32V2__) && !defined(DRUM_HOST)
#include "fm1_dsp.h"
#endif

typedef struct { int32_t a1, a2, a3, k; } flt_coef_t;   /* Q24, Q24, Q24; k: damping Q12 */

/* the trapezoidal SVF's coefficients (as dsp.c tsvf_coef) at Q24, from SVF_G24 (cut 0..127 << 8, reso 0..127):
 * at Q12 / Q13 the low cutoffs' a3 = g^2 a1 rounds to 0 and the filter holds a constant for ever */
static void flt_coef(flt_coef_t *c, int32_t cut, int32_t reso)
{
    int32_t i;
    int64_t g;
    uint32_t den;
    cut = clamp(cut, 0, 127 << 8);
    i = cut >> 8;
    g = SVF_G24[i];
    if (i < 127)
        g += (((int64_t)SVF_G24[i + 1] - g) * (cut & 255)) >> 8;
    c->k = 8192 - reso * 7600 / 127;                     /* damping 2.0 .. ~0.15 (Q12), as tsvf_coef */
    den = (uint32_t)((1 << 24) + ((g * (g + ((int64_t)c->k << 12))) >> 24));
    c->a1 = (int32_t)(((uint64_t)1 << 48) / den);
    c->a2 = (int32_t)(((int64_t)c->a1 * g) >> 24);
    c->a3 = (int32_t)(((int64_t)c->a2 * g) >> 24);
}

/* the DECAY knob -> TIME_MS_X10 / ENV_EXP (1 ms .. 10 s over 0..127): 22..105 = 5 ms .. 2 s, ~99 % back to CUT */
static uint32_t flt_dec_idx(int32_t v) { return 22u + (uint32_t)clamp(v, 0, 127) * 83u / 127u; }

static void trk_filter_hit(track_t *t, uint32_t vel)     /* drum_hit: the envelope from the top */
{
    t->fenv = FLT_ENV1;
    t->fvel = (uint8_t)(vel > 127u ? 127u : vel);
}

/* the cutoff this block, 0 .. 127 << 8: CUT + ENV (+-64 units at full) x the envelope x the velocity; ARP DEST F.CUT: +
 * the arp's note over its root (seq.c arp_step: t->anote) at FLT_ST a semitone */
#define FLT_ST 299                                       /* cutoff units a semitone (30 Hz..16 kHz over 127 << 8; dm_dsp.c
                                                          * CUT_ST) */
static int32_t flt_cut(const track_t *t)
{
    int32_t depth = t->p[P_FENV];
    int32_t cut = clamp(t->p[P_FCUT], 0, 127) << 8;
    if (t->adst == ADST_FCUT)
        cut = clamp(cut + t->anote * FLT_ST, 0, 127 << 8);
    if (!depth)
        return cut;
    int32_t ev = mulq15(t->fenv >> 9, t->fvel * 258);  /* Q15 */
    int32_t off = (int32_t)(((int64_t)clamp(depth, -64, 63) * 256 * ev) >> 15);
    return clamp(cut + off, 0, 127 << 8);
}

/* Cache the exact fixed-point coefficients. Neither filter type nor envelope
 * state needs to be in the key: both are already accounted for at the call. */
static struct { uint32_t key; flt_coef_t c; } flt_cache[NTRK] __attribute__((section(".pool")));

static const flt_coef_t *flt_cached(const track_t *t)
{
    int32_t cut = flt_cut(t), reso = clamp(t->p[P_FRESO], 0, 127);
    uint32_t key = 1u + ((uint32_t)cut << 7) + (uint32_t)reso;
    unsigned k = t - trk;
    if (key != flt_cache[k].key) {
        flt_coef(&flt_cache[k].c, cut, reso);
        flt_cache[k].key = key;
    }
    return &flt_cache[k].c;
}

static inline __attribute__((always_inline)) int32_t flt_sum(int32_t a, int32_t b, int32_t s, int32_t v)
{
#if FELUCCA_HEADPHONE_AUDIO && defined(__PI32V2__) && !defined(DRUM_HOST)
    int64_t p = fm1_mac_s32(1 << 23, a, s);
    return (int32_t)(fm1_mac_s32(p, b, v) >> 24);
#else
    return (int32_t)(((int64_t)a * s + (int64_t)b * v + (1 << 23)) >> 24);
#endif
}

/* A nonzero input always keeps the track alive. Scan the output only for a zero-input tail. */
static __attribute__((noinline)) uint32_t flt_tail(const int32_t *b, uint32_t n)
{
    int32_t lo = 64, hi = -64;
    for (uint32_t i = 0; i < n; i++) {
        int32_t v = b[i];
        lo = v < lo ? v : lo;
        hi = v > hi ? v : hi;
        if (hi - lo > 2 || hi > 64 || lo < -64)
            return 1;
    }
    return 0;
}

/* track t's block b through its filter; 1 while it sounds or rings. TYPE OFF: 0, the state cleared (a later
 * TYPE starts from silence) */
static __attribute__((noinline)) uint32_t trk_filter(track_t *t, int32_t *b, uint32_t n)
{
    uint32_t i, ty = (uint32_t)clamp(t->p[P_FTYPE], 0, FT_N - 1), ring;
    int32_t in = 0;
    if (ty != t->fmode) {
        t->fs[0] = t->fs[1] = 0;
        t->fmode = (uint8_t)ty;
    }
    if (ty == FT_OFF) {
        t->fring = 0;
        return 0;
    }
    const flt_coef_t c = *flt_cached(t);
    {
        int32_t s0 = t->fs[0], s1 = t->fs[1];
#define FLT_LOOP(Y)                                                                                      \
        for (i = 0; i < n; i++) {                                                                    \
            int32_t x = b[i] * (1 << FLT_IN), v3 = x - s1, y;                                        \
            int32_t v1 = flt_sum(c.a1, c.a2, s0, v3);                                                 \
            int32_t v2 = s1 + flt_sum(c.a2, c.a3, s0, v3);                                            \
            s0 = clamp(2 * v1 - s0, -FLT_SMAX, FLT_SMAX);                                            \
            s1 = clamp(2 * v2 - s1, -FLT_SMAX, FLT_SMAX);                                            \
            y = clamp(((Y) + (1 << (FLT_IN - 1))) >> FLT_IN, -FLT_OMAX, FLT_OMAX);                   \
            in |= b[i];                                                                              \
            b[i] = y;                                                                                \
        }
        if (ty == FT_LP)                                 /* one loop per TYPE: the outputs it needs (rounded: */
            FLT_LOOP(v2)                                 /* floors hold an offset) */
        else if (ty == FT_BP)
            FLT_LOOP(v1)
        else if (ty == FT_HP)
            FLT_LOOP(x - (int32_t)(((int64_t)c.k * v1) >> 12) - v2)
        else
            FLT_LOOP(x - (int32_t)(((int64_t)c.k * v1) >> 12))   /* NOTCH = LP + HP */
#undef FLT_LOOP
        t->fs[0] = s0;
        t->fs[1] = s1;
    }
    ring = in || flt_tail(b, n);                      /* rung out: a block with no input whose output is still */
    if (!ring)                                       /* (moving <= 2) and quiet: the state cleared (a rounding */
        t->fs[0] = t->fs[1] = 0;                     /* dead band can hold a small offset for ever) */
    t->fenv -= (int32_t)(((int64_t)t->fenv * ENV_EXP[flt_dec_idx(t->p[P_FDEC])]) >> 16);
    t->fring = (uint8_t)ring;
    return ring;
}

static void track_srr(track_t *t, int32_t *b, uint32_t n, uint32_t snd);   /* insert.c */
/* the track's inserts before DIST (fx.c mix_part): RESON (reson.c) while it rings or the track sounds with a MODEL,
 * then the FILTER while the track sounds or the filter rings (TYPE OFF: once more, to clear its state); both keep
 * the track on; then SRR (insert.c) on a block that sounds (SRR 0, or held and now 0 / silent: once more, at rest).
 * Out of line, so mix_part stays straight: a condition there was laid out as a cold block jumping back, which
 * tests/target_budget.py reads as a loop around the whole mix */
static __attribute__((noinline)) uint32_t trk_inserts(track_t *t, int32_t *b, uint32_t n, uint32_t snd)
{
    if (t->rs.ring || (snd && t->p[P_RMODEL]))
        snd |= reson_block(t, b, n);
    if (t->p[P_FTYPE] ? snd || t->fring : t->fmode)
        snd |= trk_filter(t, b, n);
    if (t->p[P_SRR] | t->srr_a)
        track_srr(t, b, n, snd);
    return snd;
}

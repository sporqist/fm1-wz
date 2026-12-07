/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Shared DSP building blocks for the Felucca engines (all fixed point).
 * Voice output convention: add sample * amp to out[], where a full-scale
 * oscillator at amp = 1.0 (Q15 32767) contributes VOICE_FS. */
#define VOICE_FS 24000           /* per-voice level: one voice peaks near -6 dBFS before the master */

static inline int32_t mulq15(int32_t a, int32_t b) { return (a * b) >> 15; }
/* k is a Q16 fraction in 0..65536. The pi32v2 does the full product in one register pair. */
#if defined(__PI32V2__)
static inline __attribute__((always_inline)) int32_t mulq16(int32_t a, uint32_t k)
{
    return (int32_t)(((int64_t)a * (int32_t)k) >> 16);
}
#else
static inline int32_t mulq16(int32_t a, uint32_t k)
{
    return (int32_t)(((a >> 16) * (int32_t)k) + (int32_t)(((uint32_t)(a & 0xFFFF) * k) >> 16));
}
#endif
static inline int32_t clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

#if FELUCCA_HEADPHONE_AUDIO && defined(__GNUC__)
/* Avoid passing two constant limits at every MIDI and PCM clamp. Only
 * compile-time pairs select a helper. Dynamic bounds are evaluated once. */
static int32_t clamp_midi(int32_t v) { return v < 0 ? 0 : v > 127 ? 127 : v; }
static int32_t clamp_pcm(int32_t v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }
#define clamp(v, lo, hi) \
    (__builtin_constant_p(lo) && __builtin_constant_p(hi) && (int32_t)(lo) == 0 && (int32_t)(hi) == 127 ? clamp_midi(v) : \
     __builtin_constant_p(lo) && __builtin_constant_p(hi) && (int32_t)(lo) == -32768 && (int32_t)(hi) == 32767 ? clamp_pcm(v) : \
     clamp(v, lo, hi))
#endif

/* Keep one quarter in RAM. The generated table's other quadrants are exact mirrors and negations. */
#if FELUCCA_HEADPHONE_AUDIO && defined(__PI32V2__)
/* dsp_lut_init fills every entry before audio starts. The table can share
 * the RAMTEXT bank with the other explicitly initialized DSP buffers. */
static int16_t sine_ram[257] __attribute__((section(".ram_bss"), aligned(4)));
static void dsp_lut_init(void)
{
    memcpy(sine_ram, SINE, sizeof sine_ram);
}

/* Retain all 15 fractional bits until the caller selects Q15 or Q19. */
static inline int32_t sine_interpolated(uint32_t ph)
{
    uint32_t i = (ph >> 22) & 255u, next = i + 1u;
    if (ph & (1u << 30)) {
        i = 256u - i;
        next = i - 1u;
    }
    int32_t a = sine_ram[i], b = sine_ram[next];
    int32_t sample = a * 32768 + (b - a) * (int32_t)((ph >> 7) & 0x7FFFu);
    return ph & (1u << 31) ? -sample : sample;
}
#else
#define dsp_lut_init() ((void)0)
#endif

/* sine, linearly interpolated between the 1024 table points (plain lookup: THD -55 dB) */
static inline int32_t sine_i(uint32_t ph)
{
#if FELUCCA_HEADPHONE_AUDIO && defined(__PI32V2__)
    return sine_interpolated(ph) >> 15;
#else
    uint32_t i = ph >> 22;
    int32_t a = SINE[i], b = SINE[(i + 1u) & 1023u];
    return a + (((b - a) * (int32_t)((ph >> 7) & 0x7FFFu)) >> 15);
#endif
}
static inline int32_t osc_sine(uint32_t ph) { return sine_i(ph); }

/* polyBLEP residual (Q15) around a wrap of a phase accumulator */
static inline int32_t blep(uint32_t ph, uint32_t inc)
{
    uint32_t d = inc >> 15;
    int32_t x;
    if (!d)
        return 0;
    if (ph < inc) {
        x = (int32_t)(ph / d);                       /* 0..32767 */
        return x + x - ((x * x) >> 15) - 32768;
    }
    if (ph > 0xFFFFFFFFu - inc) {
        x = -(int32_t)((0xFFFFFFFFu - ph) / d);       /* -32767..0 */
        return ((x * x) >> 15) + x + x + 32768;
    }
    return 0;
}

static inline int32_t osc_saw(uint32_t ph, uint32_t inc)
{
    return ((int32_t)(ph >> 16) - 32768) - blep(ph, inc);
}

static inline int32_t osc_pulse(uint32_t ph, uint32_t inc, uint32_t pw)
{
    return (osc_saw(ph, inc) - osc_saw(ph + pw, inc)) >> 1;
}

static inline int32_t osc_tri(uint32_t ph)
{
    int32_t s = (int32_t)(ph >> 15);                 /* 0..131071 */
    return s < 65536 ? s - 32768 : 98303 - s;
}

/* tanh(x / 32768) * 32767, linearly interpolated (a plain lookup gives
 * 256-unit steps, audible on quiet signals) */
static inline int32_t softclip(int32_t x)
{
    int32_t a = x < 0 ? -x : x, i = a >> 8, y;
    if (i >= 256)
        y = TANH_Q15[256];                           /* continuous with the table */
    else
        y = TANH_Q15[i] + (((TANH_Q15[i + 1] - TANH_Q15[i]) * (a & 255)) >> 8);
    return x < 0 ? -y : y;
}

static inline uint32_t noise32(int32_t *st)
{
    uint32_t s = (uint32_t)*st;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    *st = (int32_t)s;
    return s;
}

/* Trapezoidal SVF (A. Simper), unconditionally stable. Coefficients per
 * block in Q13; signals stay within +-150000 so products fit in 32 bits. */
typedef struct { int32_t a1, a2, a3; } tsvf_t;
static inline void tsvf_coef(tsvf_t *c, int32_t cut, int32_t reso)   /* cut: 0..127 << 8 */
{
    int32_t i, g, den, k = 8192 - reso * 7600 / 127;   /* damping 2.0 .. ~0.15 (Q12) */
    cut = clamp(cut, 0, 127 << 8);
    i = cut >> 8;
    g = SVF_G[i];
    if (i < 127)                                       /* between table points: sweeps without 128 steps */
        g += ((SVF_G[i + 1] - g) * (cut & 255)) >> 8;
    den = 4096 + ((g * (g + k)) >> 12);
    c->a1 = (int32_t)((4096u << 13) / (uint32_t)den);
    c->a2 = (c->a1 * g) >> 12;
    c->a3 = (c->a2 * g) >> 12;
}

static inline int32_t tsvf_lp(const tsvf_t *c, int32_t in, int32_t *ic1, int32_t *ic2)
{
    int32_t v3 = in - *ic2;
    int32_t v1 = (c->a1 * *ic1 + c->a2 * v3) >> 13;
    int32_t v2 = *ic2 + ((c->a2 * *ic1 + c->a3 * v3) >> 13);
    *ic1 = clamp(2 * v1 - *ic1, -150000, 150000);
    *ic2 = clamp(2 * v2 - *ic2, -150000, 150000);
    return v2;
}

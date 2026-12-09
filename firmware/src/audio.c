/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
#ifndef FELUCCA_COMPACT_DIAGNOSTICS
#define FELUCCA_COMPACT_DIAGNOSTICS 0
#endif
#define BENCH_RUNNING (!FELUCCA_COMPACT_DIAGNOSTICS && bench.mode)
/* I2S output (ALNK0 -> external codec) and the audio ISR: each half buffer is
 * rendered in blocks of CTL samples by mix_block (fx.c: events -> each drum track
 * -> dist -> level / pan -> sends -> buses -> master), then scaled to 24-bit stereo. */
/* registers: hal/fm1_audio.h */
#define HALF_WORDS (HALF_FRAMES * 2u)
#define OUT_SHIFT 7               /* Q15 -> 24-bit, -6 dBFS ceiling */
#if FELUCCA_HEADPHONE_AUDIO
#if FELUCCA_BLE && defined(__PI32V2__)
#include "fm1_ble_hal.h"
#endif
#include "ble/headphone_audio.h"
#include "ble/headphone_radio.h"
#if WZ_WIFI_SESSION
_Static_assert(CTL == HP_TAP, "match the headphone activity and timestamp quantum");
#endif
static void bt_st_load(void);
static unsigned speaker_mode(void);
static unsigned output_delay(void);

enum { ALIGN_CAP = DLY_LEN / 4u };
_Static_assert(FS * 300u / 1000u < ALIGN_CAP, "300 ms stereo must fit in half the echo line");

/* Crossfade adjacent knob settings over 128 frames instead of jumping from
 * one place in a live waveform to another. Never read unwritten history. */
static unsigned align_old, align_fade;
static void align_dac(int32_t *out, unsigned n)
{
    int16_t *fifo = dly_buf + DLY_LEN / 2u;
    for (unsigned i = 0; i < n; ++i) {
        unsigned w = align_pos, r = (w - align_frames) & (ALIGN_CAP - 1u);
        for (unsigned ch = 0; ch < 2; ++ch) {
            fifo[2*w + ch] = (int16_t)*out;
            int v = align_filled >= align_frames ? fifo[2*r + ch] : 0;
            if (align_fade) {
                unsigned prev = (w - align_old) & (ALIGN_CAP - 1u);
                int old = align_filled >= align_old ? fifo[2*prev + ch] : 0;
                v += ((old - v) * (int)align_fade) >> 7;
            }
            *out++ = v;
        }
        if (align_fade) --align_fade;
        if (align_filled < ALIGN_CAP) ++align_filled;
        align_pos = (w + 1u) & (ALIGN_CAP - 1u);
    }
}
static volatile int dac_gain = 1 << OUT_SHIFT; /* Current render gain, also reported by the console. */
static int dac_target = 1 << OUT_SHIFT;
enum { JACK_HALVES = (FS * 150u / 1000u + HALF_FRAMES - 1u) / HALF_FRAMES };
static volatile unsigned jack_halves;

static void update_dac_route(void)
{
    /* A wired plug mechanically silences the speaker. Wait out contact
     * bounce before feeding the wired output, and mute on the first unplug. */
    if (!fm1_audio_jack_in())
        jack_halves = 0;
    else if (jack_halves < JACK_HALVES)
        jack_halves++;
    unsigned mode = speaker_mode();
    dac_target = mode != SPEAKER_DIGITAL_ONLY &&
                 (mode == SPEAKER_PLAY_WITH_BT || jack_halves == JACK_HALVES || !headphone_radio_has_media())
                 ? 1 << OUT_SHIFT : 0;
}
#endif

static int32_t abuf[2u * HALF_WORDS] __attribute__((aligned(4)));
#if FELUCCA_HEADPHONE_AUDIO
static void mute_local_dac(void)
{
    /* A settings-sector erase can hold off rendering while DMA continues.
     * Clear both already-rendered halves before the mode can be saved. */
    fm1_irq_off();
    align_filled = align_fade = 0;
    dac_gain = dac_target = 0;
    memset(abuf, 0, sizeof abuf);
    fm1_irq_on();
}
#endif

/* diagnostics, kept across resets and UBOOT entry: read with `fm1t memr` */
#define DBG_MAGIC 0x44424731u                       /* "DBG1" */
struct felucca_dbg {
    uint32_t magic, halves, max_us, nested, in_audio, late, timer_irqs, ui_frames;
    uint32_t last_us, cpu_q8, boots;
    uint32_t stage, page, home;           /* where the main loop is (breadcrumbs) */
    uint32_t prev_stage, prev_page, prev_home, prev_rst, prev_frames;   /* as found at boot */
} felucca_dbg __attribute__((section(".noinit")));
#if FELUCCA_HEADPHONE_AUDIO && FELUCCA_BLE && defined(__PI32V2__)
volatile struct wz_wdt_record wz_wdt __attribute__((section(".noinit")));
static void watchdog_capture_boot(void)
{
    const uint32_t version = 0x575A4401u;
    if (wz_wdt.magic != version) {
        wz_wdt.magic = version;
        wz_wdt.boot = 0;
    } else if (fm1_boot.p3_rst & 4u) {
        wz_wdt.saved_op = wz_wdt.op;
        wz_wdt.saved_task = wz_wdt.op == WZ_BT_TASKS ? ble_watchdog_task() : 0;
        wz_wdt.saved_pc = wz_wdt.pc;
        wz_wdt.saved_frame = wz_wdt.frame;
        wz_wdt.boot = felucca_dbg.boots;
    }
    wz_wdt.op = wz_wdt.pc = wz_wdt.frame = 0;
}
#endif
static volatile uint32_t audio_halves, audio_max_us;
volatile uint32_t core_audio_isr_ticks;                 /* this ISR's TIMER4 ticks since power-on (wifi/wz_wifi.c tx_cost) */
static volatile uint32_t t5_nested_ticks;              /* TIMER4 ticks TIMER5 spent nested in this ISR (main.c, upstream 1.0) */
#define SCOPE_N 512u
#if FELUCCA_HEADPHONE_AUDIO
static int16_t scope_buf[SCOPE_N] __attribute__((section(".pool")));
#else
static int16_t scope_buf[SCOPE_N];
#endif
static uint32_t scope_w;

#if WZ_WIFI_SESSION
static const int32_t *wz_private_mix(const int32_t *out, unsigned n);
#endif
static void audio_block(int32_t *out, uint32_t n)       /* mix (fx.c), then Q15 -> 24 bit */
{
    uint32_t i;
#if FELUCCA_HEADPHONE_AUDIO
    unsigned requested = dac_target ? output_delay() : 0;
    if (requested != align_frames) {
        align_old = align_frames;
        align_frames = requested;
        if (align_old && requested) align_fade = 128;
        else align_filled = align_fade = 0;
    }
#endif
    mix_block(out, n);
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
    if (session_quiet) {
        align_filled = align_fade = 0;
        memset(out, 0, n * 2 * sizeof *out);
    }
#endif
#if FELUCCA_UAC
#if USB8_OK
    if (usb10)
        uac8_tap(usb8_main(out, n), n);                 /* MENU > USB AUDIO 10 CH: the master (MIX) or the send
                                                         * effects (FX) + the tracks (fx.c) */
    else
#endif
        uac_tap(out, n);                                /* the USB audio input: the same master output */
#endif
    if (fx_usb_fixed)                                   /* USB LEVEL FIXED: USB took the full level, the DAC */
        usb_fixed_dac(out, n);                          /* (speaker, headphones) gets MASTER's (fx.c) */
#if FELUCCA_HEADPHONE_AUDIO
    if (!BENCH_RUNNING)
#if WZ_WIFI_SESSION
        headphone_audio_tap(wz_private_mix(out, n), n);
#else
        headphone_audio_tap(out, n);
#endif
    if (align_frames) align_dac(out, n);
    int gain = dac_gain, step = (gain < dac_target) - (gain > dac_target);
#else
    const int gain = 1 << OUT_SHIFT;
#endif
    for (i = 0; i < n; i++) {
        if (i & 1u)
            scope_buf[scope_w++ & (SCOPE_N - 1u)] = (int16_t)out[2u * i];
#if FELUCCA_HEADPHONE_AUDIO
        /* audio_block renders CTL frames. A route change takes 128 frames
         * (~2.9 ms); at steady gain step is zero for the entire block. */
        _Static_assert((1u << OUT_SHIFT) % CTL == 0, "gain ramp ends at a block boundary");
        gain += step;
#endif
        out[2u * i] *= gain;
        out[2u * i + 1u] *= gain;
    }
#if FELUCCA_HEADPHONE_AUDIO
    dac_gain = gain;
#endif
    AP_MARK(AP_IO);
}

/* overload: a half that took > 85 % of its time (owner 2026-11-03; 95 % from 0.16.0 let rare spikes past 100 %) sheds one voice before the next one: a LOW track's oldest
 * sounding drum voice first, else the oldest (drum_shed, the declick tail); song.sheds counts them (the top bar's CPU
 * icon, the console). */
static volatile uint8_t shed_req;
#if FELUCCA_HEADPHONE_AUDIO
#ifndef HP_SHED_PCT
/* While the headphone encoder streams, the overload sheds above this share of a half instead. The encoder's interrupt
 * takes about 12 % of a half (two 128-sample SBC frames at about 350 us: 16 frames ran 5.7 ms on unit A), and the BT
 * tasks only get what the render, the encoder and TIMER5 leave. With a heavy project rendering 72 % on average and
 * 6.3-6.6 ms peaks (over 100 % of the 5.8 ms half), single SDK task runs stretched to 200-450 ms and the headset's
 * pulls stopped for 0.4-0.6 s (2026-12-09, unit A, Pixel Buds Pro). WZ_HP_SHED_PCT builds another value. */
#define HP_SHED_PCT 70u
#endif
#ifndef HP_SHED_STREAMING
#define HP_SHED_STREAMING() headphone_audio_active()
#endif
#define SHED_PCT (HP_SHED_STREAMING() ? (uint32_t)(HP_SHED_PCT) : 85u)
#else
#define SHED_PCT 85u
#endif

static void shed_voice(void)
{
    drum_shed();
    song.sheds++;
}

#if FELUCCA_BLE
#if BLE_CONSOLE || WZ_WIFI_SESSION
static uint32_t audio_t0_prev;
static volatile uint32_t audio_gap_max;         /* longest gap between DMA halves in TIMER4 ticks */
#endif
#define BT_FML_HEARD_AUDIO 1
static uint32_t bt_fml_heard;                      /* the tick the block being rendered is heard at (bt_fml.c: FM-Link) */
#endif
void fm1_alnk0_irq(void)                       /* via isr_alnk0 (hal/fm1_isr.S) */
{
    uint8_t p;
    uint32_t t0, t1;
    felucca_dbg.in_audio = 1;                   /* (upstream 1.0) first: TIMER5 nests from here on (main.c) */
#if FELUCCA_HEADPHONE_AUDIO && FELUCCA_BLE && defined(__PI32V2__)
    if (!(felucca_dbg.halves & 63u)) {          /* ~2.7 samples/s while audio can preempt the stalled code */
        wz_wdt.pc = fm1_interrupted_pc();
        wz_wdt.frame = felucca_dbg.ui_frames;
    }
#endif
    p = fm1_audio_pending();
    t0 = fm1_ticks();
#if FELUCCA_BLE && (BLE_CONSOLE || WZ_WIFI_SESSION)
    if (p & FM1_AUDIO_HALF) {                   /* (held off: a gap longer than a half) */
        if (audio_t0_prev && t0 - audio_t0_prev > audio_gap_max)
            audio_gap_max = t0 - audio_t0_prev;
        audio_t0_prev = t0;
    }
#endif
    t5_nested_ticks = 0;
    fm1_audio_ack_aux(p);
    if (p & FM1_AUDIO_HALF) {
        uint32_t half = fm1_audio_free_half(), b, us;
#if FELUCCA_HEADPHONE_AUDIO
        /* Acknowledge the half we just selected. A DMA edge during rendering
         * then stays pending for the next ISR, including a late return. */
        fm1_audio_ack_half();
        update_dac_route();
#endif
        int32_t *o = &abuf[half * HALF_WORDS], *r = BENCH_RUNNING ? bench.out : o;   /* BENCH LIVE: not heard */
        uint32_t rest = BENCH_RUNNING && bench_rest();     /* BENCH (bench.c): HOLD, or a rest after a heavy half */
        if (shed_req) {
            shed_req = 0;
            shed_voice();
        }
        mout_half(t0);                                  /* midi_out.c: SYNC's Clocks are timed from this IRQ */
#if FELUCCA_UAC
#if USB8_OK
        if (usb10)
            uac8_render_start();                        /* MENU > USB AUDIO 10 CH */
        else
#endif
            uac_render_start();
#endif
        if (!rest) {
#if FELUCCA_AUDIO_PROFILE
            if (audio_profile.on)
                audio_profile_begin();
#endif
            for (b = 0; b < HALF_FRAMES; b += CTL) {
#if FELUCCA_BLE
                bt_fml_heard = t0 + (HALF_FRAMES + b) * 544u;   /* (the free half plays after the one playing:
                                                     * 544 TIMER4 ticks a sample, fmlink.c FML_TPS) */
#endif
                audio_block(r + 2u * b, CTL);
            }
        }
        if (BENCH_RUNNING)
            bench_mute(o);                              /* the DAC: silence */
#if !FELUCCA_HEADPHONE_AUDIO
        fm1_audio_ack_half();
#endif
        audio_halves++;
        t1 = fm1_ticks();
        mout_half_done(t1);                             /* .. and the render's end (USB sends again after it) */
        us = (t1 - t0 - t5_nested_ticks) / FM1_TICKS_PER_US;   /* the render alone */
        if (us > audio_max_us)
            audio_max_us = us;
        if (BENCH_RUNNING) {                               /* BENCH: timed, never shed */
            if (!rest)
                bench_time(us, fm1_audio_free_half() != half);
        } else if (us * 100u > (HALF_FRAMES * 1000000u / FS) * SHED_PCT) {
            shed_req = 1;
        }
        {                                             /* (upstream 1.0) the IIR keeps its remainder: no low bias */
            uint32_t load = song.cpu_q8 * 15u + (us * 256u) / (HALF_FRAMES * 1000000u / FS) + song.cpu_rem;
            song.cpu_q8 = load / 16u;
            song.cpu_rem = load % 16u;
        }
        uint32_t late = fm1_audio_free_half() != half;
        if (late)
            felucca_dbg.late++;                         /* the DMA moved on while we rendered */
#if FELUCCA_AUDIO_PROFILE
        if (!rest && audio_profile.on)
            audio_profile_finish(us, late);
#endif
        felucca_dbg.halves++;
        felucca_dbg.last_us = us;
        if (us > felucca_dbg.max_us)
            felucca_dbg.max_us = us;
        felucca_dbg.cpu_q8 = song.cpu_q8;
    }
    core_audio_isr_ticks += fm1_ticks() - t0;
    felucca_dbg.in_audio = 0;
}
extern void isr_alnk0(void);

static void audio_init(void)                   /* hal/fm1_audio.h */
{
    uint32_t i;
#if FELUCCA_HEADPHONE_AUDIO && FELUCCA_BLE && defined(__PI32V2__)
    watchdog_capture_boot();
#endif
    dsp_lut_init();
#if FELUCCA_HEADPHONE_AUDIO
    bt_st_load();
    dac_gain = dac_target = speaker_mode() == SPEAKER_DIGITAL_ONLY ? 0 : 1 << OUT_SHIFT;
#endif
    for (i = 0; i < 2u * HALF_WORDS; i++)
        abuf[i] = 0;
    fm1_audio_init(abuf, HALF_WORDS, isr_alnk0, 3);
}

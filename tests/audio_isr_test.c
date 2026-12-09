/* The audio ISR (audio.c) with stub ALNK0 / TIMER4 registers: felucca_dbg.in_audio is set before anything else
 * (TIMER5 nests into the ISR from there on and must not run its owed USB / UART polls in it, main.c, upstream
 * 1.0), and the render time excludes the ticks the nested TIMER5 spent. */
#if FELUCCA_HEADPHONE_AUDIO && !defined(FELUCCA_UAC)
#define FELUCCA_UAC 1 /* Exercise all three output paths in the headphone build. */
#endif
#include "drum_host.h"
#define FM1_AUDIO_HALF 0x80u
#define FM1_TICKS_PER_US 24u
static volatile uint32_t *in_audio_p;           /* &felucca_dbg.in_audio (declared in audio.c) */
static uint32_t in_audio_at_pending = 99, in_audio_at_t0 = 99, host_t, ticks_calls, nested_add, render_us = 1000;
static volatile uint32_t *nested_p;
static uint8_t dma_test, dma_pending, dma_half;
static uint32_t dma_acks;
#if FELUCCA_HEADPHONE_AUDIO
static uint8_t dma_next, dma_bad;
static uint32_t dma_blocks;
static int32_t *dma_expected;
static int route_tone, jack_in, play_speaker, headset_open;
static int fm1_audio_jack_in(void) { return jack_in; }
static unsigned test_delay;
static unsigned output_delay(void) { return test_delay; }
static unsigned saved_speaker;
static void bt_st_load(void) { play_speaker = saved_speaker; }
static unsigned speaker_mode(void) { return play_speaker; }
unsigned headphone_radio_has_media(void) { return headset_open; }
#endif
#if FELUCCA_HEADPHONE_AUDIO
static int test_streaming;                       /* the encoder streaming, for the overload's threshold */
#define HP_SHED_STREAMING() test_streaming
#endif
static uint8_t fm1_audio_pending(void)
{
    in_audio_at_pending = *in_audio_p;
    return dma_test ? dma_pending : FM1_AUDIO_HALF;
}
static uint32_t fm1_ticks(void)
{
    if (ticks_calls++ == 0)
        in_audio_at_t0 = *in_audio_p;
    else
        *nested_p += nested_add;                  /* the nested TIMER5 ran during the render */
    return host_t += 24u * render_us;             /* 1 ms between the two reads (render_us) */
}
static void fm1_audio_ack_aux(uint8_t p) { dma_pending &= ~(p & 0x70u); }
static uint32_t fm1_audio_free_half(void) { return dma_half; }
static void fm1_audio_ack_half(void)
{
    dma_pending &= ~FM1_AUDIO_HALF;
    ++dma_acks;
}
static void fm1_audio_init(int32_t *b, uint32_t n, void (*f)(void), int pri) { (void)b; (void)n; (void)f; (void)pri; }
void isr_alnk0(void) {}
#if FELUCCA_HEADPHONE_AUDIO
static void mix_with_dma_edge(int32_t *out, uint32_t n)
{
    if (route_tone) {
        for (unsigned i = 0; i < n; ++i) {
            out[2*i] = 4000;
            out[2*i+1] = -8000;
        }
        return;
    }
    if (dma_test && dma_blocks++ == 0) {
        dma_bad |= dma_pending != 0 || out != dma_expected;
        for (unsigned edge = 0; edge < dma_next; ++edge) {
            dma_half ^= 1u;
            dma_pending = FM1_AUDIO_HALF | 0x20u;
        }
    }
    mix_block(out, n);
}
#define mix_block mix_with_dma_edge
#endif
#include "../firmware/src/audio.c"
#undef mix_block

static int nonzero_half(void)
{
    uint32_t i;
    for (i = 0; i < HALF_WORDS; i++)
        if (abuf[i])
            return 1;
    return 0;
}

static void bench_isr_case(void)                     /* a loud kit, every track hit each half */
{
    uint32_t i;
    for (i = 0; i < NTRK; i++)
        drum_hit(&trk[i], 127);
}

/* BENCH (bench.c): HOLD renders nothing and outputs silence; LIVE renders (timed, counted, never shed) into
 * its own buffer, the DAC gets silence; a half above 80 % of its time is followed by one not rendered */
static int bench_isr(void)
{
    int fail = 0;
    uint32_t db, i;
    host_init();
    nested_add = 0;
    render_us = 1000;
    memset(&bench, 0, sizeof bench);
    bench.mode = BENCH_HOLD;
    for (i = 0; i < HALF_WORDS; i++)
        abuf[i] = 12345;
    bench_isr_case();
    db = dblock;
    ticks_calls = 0;
    fm1_alnk0_irq();
    if (dblock != db || nonzero_half() || bench.halves || bench.held != 1u) {
        printf("bench HOLD: rendered %u blocks, output %s, %u halves counted, %u held\n", dblock - db,
               nonzero_half() ? "not silent" : "silent", bench.halves, bench.held);
        fail = 1;
    }
    bench.mode = BENCH_LIVE;
    render_us = 5600;                                /* 96 % of the half: shedding would start */
    shed_req = 0;
    bench_isr_case();
    ticks_calls = 0;
    fm1_alnk0_irq();
    if (dblock == db || nonzero_half() || bench.halves != 1u || bench.sum_us != 5600u || bench.max_us != 5600u ||
        shed_req || !bench.rest) {
        printf("bench LIVE: blocks %u, output %s, halves %u, sum %u, max %u, shed %u, rest %u\n", dblock - db,
               nonzero_half() ? "not silent" : "silent", bench.halves, bench.sum_us, bench.max_us, shed_req,
               bench.rest);
        fail = 1;
    }
    db = dblock;
    ticks_calls = 0;
    fm1_alnk0_irq();                                 /* the rest after a heavy half */
    if (dblock != db || bench.halves != 1u || bench.rest || nonzero_half()) {
        printf("bench rest: blocks %u, halves %u, rest %u\n", dblock - db, bench.halves, bench.rest);
        fail = 1;
    }
    render_us = 1000;
    ticks_calls = 0;
    fm1_alnk0_irq();
    if (dblock == db || bench.halves != 2u || bench.sum_us != 6600u || bench.max_us != 5600u || bench.rest) {
        printf("bench LIVE light: halves %u, sum %u, max %u, rest %u\n", bench.halves, bench.sum_us, bench.max_us,
               bench.rest);
        fail = 1;
    }
    bench.mode = BENCH_OFF;
    if (!fail)
        printf("audio ISR: BENCH hold silent, live timed and muted, no shedding, a rest after a heavy half ok\n");
    return fail;
}

/* overload: a half that took more than 85 % of its time (5804 us at 256 frames, 44.1 kHz: above 4933.4 us) asks
 * for one voice to be shed before the next half (owner 2026-11-03: 95 % let rare spikes past 100 %); 80 % and 85 %
 * exactly do not */
static int shed_threshold(void)
{
    static const uint32_t US[4] = {4643, 4933, 4934, 5514};   /* 80 %, 85 % (4933.4 not reached), above, 95 % */
    static const uint8_t WANT[4] = {0, 0, 1, 1};
    uint32_t i, s0;
    int fail = 0;
    host_init();
    nested_add = 0;
    memset(&bench, 0, sizeof bench);
    for (i = 0; i < 4u; i++) {
        render_us = US[i];
        shed_req = 0;
        ticks_calls = 0;
        fm1_alnk0_irq();
        if (shed_req != WANT[i]) {
            printf("audio ISR: a %u us half: shed %u, want %u (85 %% of 5804 us)\n", US[i], shed_req, WANT[i]);
            fail = 1;
        }
    }
    s0 = song.sheds;
    render_us = 1000;
    ticks_calls = 0;
    fm1_alnk0_irq();                                 /* the next half sheds (and counts it: the top bar's icon) */
    if (shed_req || song.sheds != s0 + 1u) {
        printf("audio ISR: the half after a heavy one: shed %u, sheds %u (was %u)\n", shed_req, song.sheds, s0);
        fail = 1;
    }
    if (!fail)
        printf("audio ISR: sheds above 85 %% of a half (4934 us), not at 80 %% or 85 %%; counted ok\n");
#if FELUCCA_HEADPHONE_AUDIO
    /* While the headphones stream: above 70 % (4062.8 us), so the encoder and the BT tasks keep their share
     * (2026-12-09: 6.3-6.6 ms renders, SDK runs of 200-450 ms, pulls stopped for 0.6 s). */
    static const uint32_t HP_US[3] = {4062, 4063, 4643};
    static const uint8_t HP_WANT[3] = {0, 1, 1};
    int hp_fail = 0;
    test_streaming = 1;
    for (i = 0; i < 3u; i++) {
        render_us = HP_US[i];
        shed_req = 0;
        ticks_calls = 0;
        fm1_alnk0_irq();
        if (shed_req != HP_WANT[i]) {
            printf("audio ISR: streaming, a %u us half: shed %u, want %u (70 %% of 5804 us)\n", HP_US[i], shed_req,
                   HP_WANT[i]);
            hp_fail = 1;
        }
    }
    test_streaming = 0;
    render_us = 1000;
    ticks_calls = 0;
    fm1_alnk0_irq();                                 /* the pending shed runs */
    shed_req = 0;
    if (!hp_fail)
        printf("audio ISR: while streaming, sheds above 70 %% of a half (4063 us), not at 4062 us ok\n");
    fail |= hp_fail;
#endif
    return fail;
}

#if FELUCCA_HEADPHONE_AUDIO
#include "headphone_audio_cases.h"

static void check_dac_half(int from, int to)
{
#if FELUCCA_UAC
    usb.config = uac.alt = uac.flowing = uac.go = 1;
    ua_w = ua_r = 0;
#endif
    ticks_calls = 0;
    fm1_alnk0_irq();
    int gain = from;
    for (unsigned i = 0; i < HALF_FRAMES; ++i) {
        gain += (gain < to) - (gain > to);
        assert(abuf[2*i] == 1000 * gain && abuf[2*i+1] == -2000 * gain);
#if FELUCCA_UAC
        assert(ua_ring[i] == ((uint32_t)(uint16_t)-8000 << 16 | 4000u));
#endif
    }
}

static void test_alignment(void)
{
    int32_t out[2*CTL];
    /* Non-block-aligned stereo impulse at both limits and through ring wrap. */
    for (unsigned ms = 5; ms <= 300; ms += 5) {
        align_frames = (FS * ms + 500u) / 1000u;
        align_filled = 0;
        for (unsigned i = 0; i < 2 * ALIGN_CAP; ++i) {
            int32_t v = (int32_t)i - 16384;
            out[0] = v;
            out[1] = -v;
            align_dac(out, 1);
            int32_t expected = i < align_frames ? 0 : v - (int32_t)align_frames;
            assert(out[0] == expected && out[1] == -expected);
        }
    }
    /* Changing FX modes cannot clear the DAC queue. Returning the memory to
     * the echo must clear it before any monitor audio can leak to the mix. */
    int32_t dry[CTL] = {0}, wet[CTL] = {0};
    dly_buf[DLY_LEN-1] = 1234;
    for (int mode = 0; mode <= 1; ++mode) {
        song.g[G_DMODE] = mode;
        for (int i = 0; i < 32; ++i) fx_buses(dry, dry, dry, wet, CTL);
        assert(dly_buf[DLY_LEN-1] == 1234);
    }
    align_frames = song.g[G_DMODE] = 0;
    for (int i = 0; i < 16; ++i) fx_buses(dry, dry, dry, wet, CTL);
    assert(!dly_buf[DLY_LEN-1] && !dpp.clr && !dpp.mode);
    test_delay = 221;
    route_tone = 1;
    dac_gain = dac_target = 128;
    for (unsigned i = 0; i < 256; i += CTL) {
        audio_block(out, CTL);
        for (unsigned j = 0; j < CTL; ++j) {
            assert(out[2*j] == (i+j < 221 ? 0 : 4000 * 128));
            assert(out[2*j+1] == (i+j < 221 ? 0 : -8000 * 128));
        }
    }
    test_delay = 13230;
    for (unsigned i = 0; i < 128; i += CTL) {
        audio_block(out, CTL);
        assert(out[0] == (int)(4000 * (128 - i)));
    }
    assert(!align_fade);
    mute_local_dac();
    assert(!align_filled);
    test_delay = route_tone = 0;
    dac_gain = dac_target = 128;
    puts("DAC sync: 5-300 ms stereo, wrap, echo isolation and mute passed");
}

static void test_speaker_routing(void)
{
    route_tone = fx_usb_fixed = 1;
    song.master_q12 = MASTER_FULL / 4;
    dma_half = 0;
    check_dac_half(128, 128);
    headset_open = 1;
    check_dac_half(128, 0);
    check_dac_half(0, 0);
    play_speaker = 1;
    check_dac_half(0, 128);
    play_speaker = 0;
    check_dac_half(128, 0);
    jack_in = 1;
    check_dac_half(0, 0);
    jack_in = 0;
    check_dac_half(0, 0);
    jack_in = 1;
    for (unsigned i = 1; i < JACK_HALVES; ++i)
        check_dac_half(0, 0);
    check_dac_half(0, 128);
    jack_in = 0;
    check_dac_half(128, 0);
    headset_open = 0;
    check_dac_half(0, 128);
    /* Select digital only with two non-silent halves already in flight. */
    memset(abuf, 1, sizeof abuf);
    play_speaker = SPEAKER_DIGITAL_ONLY;
    mute_local_dac();
    for (unsigned i = 0; i < 2u * HALF_WORDS; ++i) assert(!abuf[i]);
    check_dac_half(0, 0);
    /* Cold boot with no receiver, connect, then disconnect with a plugged jack. */
    play_speaker = SPEAKER_MUTE_WITH_BT;
    saved_speaker = SPEAKER_DIGITAL_ONLY;
    dac_gain = dac_target = 128;
    audio_init();
    check_dac_half(0, 0);
    headset_open = jack_in = 1;
    for (unsigned i = 0; i <= JACK_HALVES; ++i) check_dac_half(0, 0);
    headset_open = 0;
    check_dac_half(0, 0);
    jack_in = 0;
    check_dac_half(0, 0);
    /* Keep this mode for the subsequent end-to-end SBC encode/decode test. */
    route_tone = fx_usb_fixed = 0;
#if FELUCCA_UAC
    usb.config = uac.alt = uac.flowing = uac.go = 0;
#endif
}

static int pending_during_render(void)
{
    unsigned halves = audio_halves, acks = dma_acks, late = felucca_dbg.late;
    dma_test = 1;
    dma_pending = FM1_AUDIO_HALF | 0x40u;
    for (unsigned i = 0; i < 33; ++i) {
        if (!(dma_pending & FM1_AUDIO_HALF)) break;
        dma_expected = &abuf[(i & 1u) * HALF_WORDS];
        dma_next = i < 32;               /* another half becomes free before this ISR returns */
        dma_blocks = ticks_calls = 0;
        fm1_alnk0_irq();
        dma_bad |= dma_blocks != HALF_FRAMES / CTL;
    }
    if (dma_bad || dma_pending || audio_halves - halves != 33 || dma_acks - acks != 33 ||
        felucca_dbg.late - late != 32) {
        puts("FAIL: audio ISR lost or duplicated a pending half, or rendered the wrong buffer");
        return 1;
    }
    dma_pending = FM1_AUDIO_HALF;
    dma_next = 2;                         /* two missed edges coalesce to one pending bit */
    dma_blocks = ticks_calls = 0;
    fm1_alnk0_irq();
    dma_next = 0;
    dma_blocks = ticks_calls = 0;
    fm1_alnk0_irq();
    dma_pending |= 0x10u;                 /* aux-only entry after all audio edges were drained */
    fm1_alnk0_irq();
    dma_test = 0;
    if (dma_bad || dma_pending || audio_halves - halves != 35 || dma_acks - acks != 35) {
        puts("FAIL: coalesced DMA edges did not settle to idle");
        return 1;
    }
    puts("audio ISR: 33 alternating halves rendered once; coalesced DMA edges drained to idle");
    return 0;
}
#endif

int main(void)
{
    int fail = 0;
    in_audio_p = &felucca_dbg.in_audio;
    nested_p = &t5_nested_ticks;
    host_init();
    nested_add = 0;
    fm1_alnk0_irq();
    if (in_audio_at_pending != 1u || in_audio_at_t0 != 1u) {
        printf("audio ISR: in_audio %u at the pending read, %u at t0: must be 1 first (TIMER5 nests from there)\n",
               in_audio_at_pending, in_audio_at_t0);
        fail = 1;
    }
    if (felucca_dbg.in_audio != 0u) {
        printf("audio ISR: in_audio left set\n");
        fail = 1;
    }
    if (felucca_dbg.last_us != 1000u) {
        printf("audio ISR: render %u us, want 1000\n", felucca_dbg.last_us);
        fail = 1;
    }
    ticks_calls = 0;
    nested_add = 24u * 300u;                       /* 300 us of nested scans */
    fm1_alnk0_irq();
    if (felucca_dbg.last_us != 700u) {
        printf("audio ISR: render with 300 us nested %u us, want 700\n", felucca_dbg.last_us);
        fail = 1;
    }
    if (!fail)
        printf("audio ISR: in_audio first, nested TIMER5 time excluded ok\n");
#if FELUCCA_COMPACT_DIAGNOSTICS
    bench.mode = BENCH_HOLD;
    bench_isr_case();
    fm1_alnk0_irq();
    if (!nonzero_half()) {
        fprintf(stderr, "Performance build did not render the local kit\n");
        fail = 1;
    }
    bench.mode = BENCH_OFF;
#else
    fail |= bench_isr();
#endif
    fail |= shed_threshold();
#if FELUCCA_HEADPHONE_AUDIO
    fail |= pending_during_render();
    test_alignment();
    test_speaker_routing();
    test_headphone_audio();
#endif
    return fail;
}

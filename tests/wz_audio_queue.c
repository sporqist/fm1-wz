/* SPDX-License-Identifier: GPL-3.0-only */
/* Host-only. Compare alternative startup thresholds without changing the
 * packet format or making an RF or acoustic timing claim. The link replay
 * (link()) models the controller's byte buffer and a radio of limited
 * throughput with pull gaps; it is a queue model, not an RF model. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#define WZ_WIFI_SESSION 1
static uint32_t now, test_ticks;
#define HP_TEST_TICKS() (test_ticks += 24u)
#include "../firmware/src/ble/headphone_audio.c"
uint32_t core_ms(void) { return now; }
void stack_run_loop_resume(void) {}

static int32_t mix[512];
static uint8_t cfg[] = {0, 0, 0, 0, SBC_FREQ_44K1, 3, 1, SBC_MODE_JOINT_STEREO, 0, 53};
static uint8_t packet[512];
static unsigned v[HP_COUNT];
static void half(void)
{
    for (unsigned i = 0; i < 256; i += HP_TAP)
        headphone_audio_tap(mix + 2 * i, HP_TAP);
}
static int pull(void)
{
    int size;
    int got = a2dp_sbc_encoder_get_data(packet, sizeof packet, &size);
    /* Four frames per packet always; a rate-matched packet has smaller frames. */
    assert(size <= 119 && size >= 65 && (got == 4 * size || got == 0) && (got || size == 119));
    return got;
}

static void outage(int audible)
{
    now = UINT32_MAX - 1000u;
    assert(!a2dp_sbc_encoder_init(cfg));
    memset(mix, 0, sizeof mix);
    if (audible) for (unsigned i = 1; i < 512; i += 2) mix[i] = -200;
    assert(!pull());
    for (unsigned i = 0; i < 800; ++i) {
        now += 6;
        half();
        headphone_audio_service();
        if (i == 1 || i == 3) assert(pull());
        if (i < 670 || !audible) assert(!hp_audio_stuck());
        hp_audio_stats(v);
        /* The queue is capped in time; the PCM ring never overflows. */
        assert(v[HP_QUEUE_MS] <= 253 && v[HP_PCM] <= 1792);
    }
    hp_audio_stats(v);
    /* A receiver that stops pulling costs whole packets (one splice each),
     * never rejected taps, and the queued audio stays at most 250 ms old. */
    assert(!v[HP_DROP] && !v[HP_DROP_EVENTS] && v[HP_PCM_MAX] <= 1792 && v[HP_SBC_MAX] <= 8192);
    assert(v[HP_FULL] && v[HP_SHED_EVENTS] && v[HP_SHED] == v[HP_SHED_EVENTS] * 512);
    printf("outage: qmax %u bpmin %u shed %u full %u\n", v[HP_QUEUE_MAX_MS], v[HP_BITPOOL_MIN],
           v[HP_SHED_EVENTS], v[HP_FULL]);
    assert(v[HP_QUEUE_MAX_MS] <= 253 && v[HP_BITPOOL_MIN] >= 26 && v[HP_BITPOOL_MIN] < 53);
    assert(v[HP_SOURCE] == (unsigned)audible && hp_audio_stuck() == (unsigned)audible);
    assert(v[HP_GAP] == 6 && v[HP_PULL] == 4776 && v[HP_AGE] <= 260);
    assert(v[HP_EMPTY] == 1 && v[HP_ENCODE] == 1);
    if (audible) {
        now += 501;
        assert(!hp_audio_stuck()); /* stale source evidence */
        half();
        headphone_audio_service();
        assert(hp_audio_stuck());
        assert(pull() && !hp_audio_stuck());
    }
    assert(!a2dp_sbc_encoder_init(NULL) && !hp_audio_stuck());
    assert(!a2dp_sbc_encoder_init(cfg));
    hp_audio_stats(v);
    assert(!v[HP_LAST_DROP] && v[HP_LAST_FULL] && !v[HP_DROP] && !v[HP_SOURCE] && !v[HP_SHED]);
    assert(v[HP_LAST_PULL] == (audible ? 5277u : 4776u) && v[HP_BITPOOL] == 53);
}

static void quiet(void)
{
    memset(mix, 0, sizeof mix);
    assert(!a2dp_sbc_encoder_init(cfg));
    for (unsigned h = 0; h < 1024; h++) {
        now += 6;
        half();
        headphone_audio_service();
        if (h % 2) assert(pull());
        assert(!hp_audio_stuck() && hp_audio_input() == 1);
    }
    assert(!pcm_dropped && packets == 512);
    cfg[9] = 10; /* A small frame can overrun the bounded timestamp history. */
    assert(!a2dp_sbc_encoder_init(cfg));
    for (unsigned i = 0; i < 18; ++i) {
        now += 6;
        half();
        headphone_audio_service();
    }
    hp_audio_stats(v);
    /* Past the 32-frame stamp history the age is the queued duration. */
    assert(v[HP_AGE] == v[HP_QUEUE_MS] + v[HP_PCM] * 1000u / 44100u && v[HP_AGE] >= 90);
    int size;
    assert(a2dp_sbc_encoder_get_data(packet, sizeof packet, &size) > 0);
    hp_audio_stats(v);
    assert(v[HP_AGE] == 60);
    cfg[9] = 53;
    assert(!a2dp_sbc_encoder_init(NULL) && !hp_audio_input());
}

enum { STEADY, JITTER, RADIO, HALVES = 1024 };
struct run { unsigned start, late, drops, age, full, hash, delivered, shed, bitpool_min; };
static struct run simulate(unsigned extra, int workload)
{
    struct run r = {.hash = 2166136261u};
    now = 0;
    assert(!a2dp_sbc_encoder_init(cfg));
    /* Admit an extra startup packet only if another full half can still
     * be encoded. There is no adaptive threshold in the release. */
    assert(extra <= 2 && (1 + extra) * 476 + 2 * 119 <= ENCODED_BYTES);
    for (unsigned h = 1; h <= HALVES + 20; h++) {
        now = h * 256000u / 44100u;
        if (h <= HALVES) {
            for (unsigned k = 0; k < 512; k++) mix[k] = (int)((h * 317 + k) % 20000) - 10000;
            half();
        }
        /* A delayed encoder can still be polled by a ready sink. */
        if (workload != JITTER || h < 64 || h % 128 >= 4) headphone_audio_service();
        if (h % 2 || (workload == RADIO && h >= 200 && h < 240)) continue;
        hp_audio_stats(v);
        if (!r.start && v[HP_SBC] < (1 + extra) * 476) continue;
        if (v[HP_AGE] > r.age) r.age = v[HP_AGE];
        int got = pull();
        if (!got) {
            if (h <= HALVES) r.late++;
            continue;
        }
        if (!r.start) r.start = h;
        r.delivered += 512;
        for (int i = 0; i < got; i++) r.hash = (r.hash ^ packet[i]) * 16777619u;
    }
    hp_audio_stats(v);
    r.drops = v[HP_DROP];
    r.full = v[HP_FULL];
    r.shed = v[HP_SHED];
    r.bitpool_min = v[HP_BITPOOL_MIN];
    return r;
}

#if HP_EXTRA_START
/* The firmware's own startup threshold: no pull before 1 + HP_EXTRA_START
 * packets, then every pull on time, the extra packets still queued. */
static void extra_start(void)
{
    now = 0;
    assert(!a2dp_sbc_encoder_init(cfg));
    unsigned h, start = 0;
    for (h = 1; h <= 400; h++) {
        now = h * 256000u / 44100u;
        for (unsigned k = 0; k < 512; k++) mix[k] = (int)((h * 317 + k) % 20000) - 10000;
        half();
        headphone_audio_service();
        if (h % 2) continue;
        hp_audio_stats(v);
        unsigned queued = v[HP_SBC];
        int got = pull();
        if (!start) {
            assert(!got == (queued < (1 + HP_EXTRA_START) * 476u));
            if (got) start = h;
        } else {
            assert(got && queued >= (1 + HP_EXTRA_START) * 476u);
        }
    }
    hp_audio_stats(v);
    assert(start == 2 * (1 + HP_EXTRA_START) && !v[HP_DROP] && !v[HP_FULL]);
    printf("extra_start %u: first packet after %u PCM frames\n", HP_EXTRA_START, start * 256);
}
#endif

/* Replay a radio that stops pulling for gap_ms every period_ms and
 * otherwise moves `percent` of the full-bitrate stream (bitpool 53: four
 * 119-byte frames, 14 media and 4 L2CAP header bytes, 86.13 packets/s).
 * The SDK pulls while its controller buffer has 1,001 bytes free
 * (a2dp_source.c __source_send_media_packet); the buffer drains at the link
 * rate. Every delivered packet is decoded. With no splice the decoded
 * stream stays aligned to the input, block by block. */
enum { LINK_MS = 30000, LINK_FRAMES = LINK_MS * 441 / 10 + 512, CTRL_BUF = 3072, CTRL_GATE = 1001 };
static int16_t link_in[2 * LINK_FRAMES], link_out[2 * LINK_FRAMES];
struct link_result { unsigned drops, drop_events, shed, queue_max, bitpool_min, low_pct, delivered, clicks, d2max;
                     double snr_min; };
/* The main loop held by other work (the BT stack's slice, the session, the display): no encoder service and no
 * SDK pull for stall_ms every stall_period ms; between stalls the encoder runs every service_ms. */
static unsigned stall_ms, stall_period, service_ms = 4, stall_pulls;
/* stall_pulls: the SDK keeps pulling while the encoder waits (the BT stack's own slice holds the loop). */
static struct link_result link(const char *name, unsigned percent, unsigned gap_ms, unsigned period_ms)
{
    struct link_result r = {0};
    sbc_t decoder;
    struct sbc_frame parsed;
    uint8_t packet_buf[640];
    unsigned rendered = 0, decoded = 0, halves = 0, buf = 0;
    uint64_t drain = 0; /* link credit in bytes x 1000 */
    const uint64_t per_ms = (uint64_t)percent * 494u * 86133u / 100u / 1000u; /* bytes x 1000 per ms */
    sbc_reset(&decoder);
    now = 0;
    assert(!a2dp_sbc_encoder_init(cfg));
    for (now = 1; now <= LINK_MS + 500; ++now) {
        /* The DAC: one 256-frame half whenever its time has come. */
        while (rendered < LINK_FRAMES - 512 && now < LINK_MS && (halves + 1) * 256000u <= now * 44100u) {
            for (unsigned k = 0; k < 256; ++k) {
                unsigned n = rendered + k;
                link_in[2 * n] = (int16_t)(9000 * sin(2 * M_PI * 441.0 * n / 44100.0));
                link_in[2 * n + 1] = (int16_t)(7000 * sin(2 * M_PI * 1033.0 * n / 44100.0 + 1.0));
                mix[2 * k] = link_in[2 * n];
                mix[2 * k + 1] = link_in[2 * n + 1];
            }
            half();
            rendered += 256;
            ++halves;
        }
        int held = stall_period && now > 1000 && now % stall_period < stall_ms;
        if (!held && now % service_ms == 0)
            headphone_audio_service();
#ifdef LINK_TRACE
        if (now % 50 == 0 && percent == LINK_TRACE)
            fprintf(stderr, "%u: q %u bp %u packets %u buf %u\n", now, queued_ms(), format.bitpool, packets, buf);
#endif
        /* The radio: stopped during a gap, else draining at the link rate. */
        int gap = now > 1000 && now % period_ms < gap_ms;
        if (!gap) {
            drain += per_ms;
            unsigned bytes = (unsigned)(drain / 1000u);
            drain %= 1000u;
            buf = buf > bytes ? buf - bytes : 0;
            if (!buf) drain = 0; /* an idle radio banks no credit */
        }
        while ((!held || stall_pulls) && CTRL_BUF - buf >= CTRL_GATE) {
            int size, n = a2dp_sbc_encoder_get_data(packet_buf, sizeof packet_buf, &size);
            if (n <= 0) break;
            assert(size >= 20 && size <= 119 && n == (int)group * size); /* constant RTP step: one frame count */
            buf += (unsigned)n + 18u;
            for (int at = 0; at < n; at += size) {
                assert(decoded + 128 <= LINK_FRAMES);
                assert(!sbc_decode(&decoder, packet_buf + at, (unsigned)size, &parsed, link_out + 2 * decoded, 2,
                                   link_out + 2 * decoded + 1, 2));
                assert(parsed.bitpool >= cfg[9] / 2 && parsed.bitpool <= cfg[9] &&
                       sbc_get_frame_size(&parsed) == (unsigned)size);
                decoded += 128;
            }
        }
    }
    hp_audio_stats(v);
    r.drops = v[HP_DROP];
    r.drop_events = v[HP_DROP_EVENTS];
    r.shed = v[HP_SHED];
    r.queue_max = v[HP_QUEUE_MAX_MS];
    r.bitpool_min = v[HP_BITPOOL_MIN];
    r.low_pct = (unsigned)(100u * v[HP_LOW_FRAMES] / (decoded / 128u + 1u));
    r.delivered = decoded;
    /* Codec delay: the best match within 0..400 samples on one second. */
    unsigned delay = 0;
    double best = -1;
    for (unsigned d = 0; d <= 400; ++d) {
        double c = 0;
        for (unsigned n = 44100; n < 88200; ++n)
            c += (double)link_out[2 * n] * link_in[2 * (n - d)];
        if (c > best) best = c, delay = d;
    }
    r.snr_min = 1e9;
    for (unsigned b = 4; (b + 1) * 512 <= decoded; ++b) {
        double sig = 0, err = 0;
        for (unsigned n = b * 512; n < (b + 1) * 512; ++n)
            for (unsigned ch = 0; ch < 2; ++ch) {
                double x = link_in[2 * (n - delay) + ch], y = link_out[2 * n + ch];
                sig += x * x;
                err += (x - y) * (x - y);
            }
        double snr = 10 * log10(sig / (err + 1));
        if (snr < r.snr_min) r.snr_min = snr;
    }
    /* Clicks: the decoded waveform's second difference. The two test tones
     * stay under about 160 per sample plus codec noise; a splice's step is
     * up to 32,000. Events closer than 64 frames count once. */
    unsigned last_click = 0;
    for (unsigned n = 44101; n + 1 < decoded; ++n)
        for (unsigned ch = 0; ch < 2; ++ch) {
            int d2 = link_out[2 * (n + 1) + ch] - 2 * link_out[2 * n + ch] + link_out[2 * (n - 1) + ch];
            unsigned a = (unsigned)(d2 < 0 ? -d2 : d2);
            if (a > r.d2max) r.d2max = a;
            if (a > 1500 && n - last_click >= 64) { ++r.clicks; last_click = n; }
        }
    printf("link %-9s %3u%% gap %3u/%5u ms stall %2u/%4u ms: delivered %u of %u frames, drops %u (%u events) "
           "shed %u, queue max %u ms, bitpool min %u (%u%% of frames lowered), worst 512-frame SNR %.1f dB "
           "(delay %u), clicks %u (max |d2| %u)\n",
           name, percent, gap_ms, period_ms, stall_ms, stall_period, decoded, rendered, r.drops, r.drop_events,
           r.shed, r.queue_max, r.bitpool_min, r.low_pct, r.snr_min, delay, r.clicks, r.d2max);
    fflush(stdout);
    /* Everything encoded but the last queued packets reached the sink. */
    assert(rendered - decoded <= 4096 + r.drops);
    assert(!a2dp_sbc_encoder_init(NULL));
    return r;
}

static void links(void)
{
    /* A good link: 150 ms pull gaps every second, then a fast catch-up. */
    struct link_result r = link("good", 200, 150, 1000);
    assert(!r.drops && !r.shed && r.queue_max <= 120 && r.snr_min > 20 && r.bitpool_min >= 35 && r.low_pct <= 15);
    /* Measured A (no Wi-Fi session): 83 to 90 packets/s, so barely more than
     * the stream when it moves; pull gaps of 150 ms. A fixed bitpool cannot
     * drain one gap before the next. */
    r = link("marginal", 104, 150, 1500);
    assert(!r.drops && !r.shed && r.queue_max <= 250 && r.snr_min > 15 && r.bitpool_min < 53);
    /* Measured B (busy Wi-Fi session): 52 of the 86 packets/s needed. */
    r = link("starved", 65, 150, 3000);
    assert(!r.drops && !r.shed && r.queue_max <= 250 && r.snr_min > 15);
    /* No gaps, full rate: the stream is untouched. */
    r = link("clean", 150, 0, 1000);
    assert(!r.drops && !r.shed && r.bitpool_min == 53 && !r.low_pct && r.queue_max <= 30);
    assert(!r.clicks);
    /* Measured B in a live session (2026-12-09, Pixel Buds Pro): the sink waited for the encoder (2-17 ms queued,
     * ~136 early polls/s) while main-loop gaps reached 57-81 ms against the PCM ring's 46 ms. Model: a fast link,
     * the encoder every 8 ms, the main loop (encoder and SDK pulls) held for 64 ms once a second, then 3 times. */
    stall_ms = 64, stall_period = 1000, service_ms = 8;
    struct link_result held = link("held", 200, 0, 1000);
    stall_period = 333;
    struct link_result held3 = link("held3", 200, 0, 1000);
    /* The same with the Pixel Buds Pro's negotiated bitpool 37, the SDK still pulling while the BT stack's slice
     * holds the encoder (radio slice max 58 ms), and one 270 ms pull gap every 10 s (pull max 267 ms). */
    cfg[9] = 37, stall_pulls = 1, stall_ms = 58;
    struct link_result buds = link("buds", 200, 270, 10000);
    /* And a slower link (80 % of the bitpool-53 stream, about 110 % of this one: Wi-Fi takes airtime) with a 270 ms pull gap every 5 s. */
    struct link_result slow = link("buds-slow", 80, 270, 5000);
    stall_ms = stall_period = stall_pulls = 0, service_ms = 4, cfg[9] = 53;
    /* A held encoder still loses the frames past the ring (one rejected 32-frame block per event), but each splice
     * is crossfaded: no step in the decoded waveform. The bitpool stays at its maximum while the sink waits. */
    assert(held.drop_events && held3.drop_events > held.drop_events && buds.drop_events && slow.drop_events);
    assert(!held.clicks && !held3.clicks && !buds.clicks && !slow.clicks);
    assert(held.d2max < 1500 && held3.d2max < 1500 && buds.d2max < 1500 && slow.d2max < 1500);
    assert(held.bitpool_min == 53 && held3.bitpool_min == 53 && buds.bitpool_min == 37 && !buds.shed);
    assert(slow.bitpool_min >= 26 && slow.low_pct <= 6 && !slow.shed);
}

#if HP_SWI
/* The encoder in its software interrupt (HP_SWI=1), on one modelled CPU in 50 us steps. Priorities as on the
 * device: the audio render first (each DMA half renders when due, or when the previous render ends; its 32-frame taps
 * land when it ends), then the encoder interrupt (pended by the tap, a pull and the main loop; ENCODE_US of CPU per
 * SBC frame), then the main loop, which pulls packets while the controller has room and runs the old service points.
 * The radio slice holds the main loop (no pull, no service) for slice_ms every period_ms; the encoder still runs. */
enum { STEP_US = 50, ENCODE_US = 300 };
static unsigned swi_pending;
void fm1_swi_pend(void) { swi_pending = 1; }
volatile uint32_t core_audio_isr_ticks;
struct swi_result { unsigned drop_events, shed, queue_max, bitpool_min, gap, delivered, rendered, runs, clicks; };
static struct swi_result swi_link(const char *name, unsigned heavy_us, unsigned light_us, unsigned slice_ms,
                                  unsigned period_ms, unsigned percent)
{
    struct swi_result r = {0};
    sbc_t decoder;
    struct sbc_frame parsed;
    uint8_t buf_packet[640];
    static int16_t out[2 * (LINK_FRAMES + 512)];
    unsigned half_no = 0, buf = 0, decoded = 0, rendering = 0, render_left = 0, encode_left = 0;
    uint64_t drain = 0;
    const uint64_t per_step = (uint64_t)percent * 494u * 86133u / 100u / 1000u * STEP_US / 1000u;
    sbc_reset(&decoder);
    now = 0;
    swi_pending = 0;
    assert(!a2dp_sbc_encoder_init(cfg));
    for (uint64_t t = 0; t < (uint64_t)LINK_MS * 1000u; t += STEP_US) {
        now = (uint32_t)(t / 1000u);
        unsigned cpu = STEP_US;
        /* The render: the next half starts once its DMA edge has come and the previous render has ended. */
        if (!rendering && (uint64_t)half_no * 256000000u / 44100u <= t) {
            rendering = 1;
            render_left = half_no % 4 == 3 ? heavy_us : light_us;
        }
        if (rendering) {
            unsigned use = render_left < cpu ? render_left : cpu;
            render_left -= use, cpu -= use;
            if (!render_left) {
                for (unsigned k = 0; k < 256; ++k) {
                    unsigned n = half_no * 256 + k;
                    mix[2 * k] = (int16_t)(9000 * sin(2 * M_PI * 441.0 * n / 44100.0));
                    mix[2 * k + 1] = (int16_t)(7000 * sin(2 * M_PI * 1033.0 * n / 44100.0 + 1.0));
                }
                half();
                rendering = 0, ++half_no;
            }
        }
        /* The encoder interrupt: it runs (state at once, its CPU time after) whenever no render holds the CPU. */
        if (cpu && !encode_left && swi_pending) {
            unsigned before = frames_written;
            swi_pending = 0;
            headphone_audio_swi(0);
            encode_left = (frames_written - before) * ENCODE_US;
        }
        if (cpu && encode_left) {
            unsigned use = encode_left < cpu ? encode_left : cpu;
            encode_left -= use, cpu -= use;
        }
        /* The main loop: held through a radio slice, else the SDK pulls and the service points pend the encoder. */
        int held = now > 1000 && now % period_ms < slice_ms;
        if (cpu && !held) {
            if (t % 1000u == 0) headphone_audio_service();
            while (CTRL_BUF - buf >= CTRL_GATE) {
                int size, n = a2dp_sbc_encoder_get_data(buf_packet, sizeof buf_packet, &size);
                if (n <= 0) break;
                buf += (unsigned)n + 18u;
                for (int at = 0; at < n; at += size) {
                    assert(decoded + 128 <= LINK_FRAMES + 512);
                    assert(!sbc_decode(&decoder, buf_packet + at, (unsigned)size, &parsed, out + 2 * decoded, 2,
                                       out + 2 * decoded + 1, 2));
                    decoded += 128;
                }
            }
        }
        /* The radio drains the controller at the link rate, whatever the CPU does. */
        drain += per_step;
        unsigned bytes = (unsigned)(drain / 1000u);
        drain %= 1000u;
        buf = buf > bytes ? buf - bytes : 0;
        if (!buf) drain = 0;
    }
    hp_audio_stats(v);
    uint32_t w[HP_SWI_N];
    hp_swi_diag(w);
    r.drop_events = v[HP_DROP_EVENTS], r.shed = v[HP_SHED], r.queue_max = v[HP_QUEUE_MAX_MS];
    r.bitpool_min = v[HP_BITPOOL_MIN], r.gap = v[HP_GAP], r.delivered = decoded, r.rendered = half_no * 256;
    r.runs = w[0];
    unsigned last = 0;
    for (unsigned n = 44101; n + 1 < decoded; ++n)
        for (unsigned ch = 0; ch < 2; ++ch) {
            int d2 = out[2 * (n + 1) + ch] - 2 * out[2 * n + ch] + out[2 * (n - 1) + ch];
            if ((d2 < 0 ? -d2 : d2) > 1500 && n - last >= 64) { ++r.clicks; last = n; }
        }
    printf("swi %-10s render %u/%u us, slice %3u/%4u ms, link %3u%%: drops %u events, shed %u f, queue max %u ms, "
           "bitpool min %u, encoder gap %u ms, %u interrupt runs, delivered %u of %u frames, clicks %u\n",
           name, heavy_us, light_us, slice_ms, period_ms, percent, r.drop_events, r.shed, r.queue_max,
           r.bitpool_min, r.gap, r.runs, r.delivered, r.rendered, r.clicks);
    fflush(stdout);
    assert(!a2dp_sbc_encoder_init(NULL));
    return r;
}

static void swi_links(void)
{
    /* Measured on unit A (heavy 8-track project, 2026-12-09): render up to 6.2 ms per 5.8 ms half at 74 % load,
     * radio slices up to 81 ms. The main-loop encoder lost 2,668 taps there (and in "held3" / "buds" above). */
    struct swi_result a = swi_link("heavy", 6200, 4000, 81, 333, 200);
    /* The same at the Pixel Buds Pro's bitpool 37 and with a radio at 110 % of that stream. */
    cfg[9] = 37;
    struct swi_result b = swi_link("buds", 6200, 4000, 81, 333, 80);
    /* Every half 4.8 ms (83 %): with the encoder about 93 % of the CPU, the main loop 0.4 ms a half. */
    struct swi_result c = swi_link("render83", 4800, 4800, 81, 333, 200);
    cfg[9] = 53;
    assert(!a.drop_events && !b.drop_events && !c.drop_events);
    assert(!a.shed && !b.shed && !c.shed && !a.clicks && !b.clicks && !c.clicks);
    assert(a.gap <= 20 && b.gap <= 20 && c.gap <= 20);         /* a few renders, never a radio slice */
    assert(a.rendered - a.delivered <= 4096 && b.rendered - b.delivered <= 4096 && c.rendered - c.delivered <= 4096);
}
#endif

int main(void)
{
#if HP_SWI
    swi_links();
    return 0;
#endif
#if HP_EXTRA_START
    extra_start();
    return 0;
#endif
    quiet();
    outage(0);
    outage(1);
    struct run baseline = simulate(0, STEADY);
    unsigned extra = 0;
    const int scenario[] = {STEADY, JITTER, JITTER, JITTER, RADIO, STEADY, STEADY};
    puts("workload extra start_frames missed_slots dropped_pcm max_age_ms delivered_pcm");
    for (unsigned i = 0; i < sizeof scenario / sizeof *scenario; i++) {
        int work = scenario[i];
        struct run r = simulate(extra, work);
        printf("%s %u %u %u %u %u %u\n", work == JITTER ? "jitter" : work == RADIO ? "radio" : "steady",
               extra, r.start * 256, r.late, r.drops, r.age, r.delivered);
        if (work != RADIO) {
            assert(!r.drops && r.hash == baseline.hash && r.delivered == HALVES * 256u);
            assert(r.start == (extra + 1) * 2);
            assert(r.late == (work == STEADY ? 0 : 2 - extra));
        } else {
            /* A 232 ms absent sink, then no faster catch-up: 2048-byte ring
             * rejected 6,784 PCM frames. Now the queue holds the outage. */
            printf("radio: shed %u full %u bitpool_min %u age %u\n", r.shed, r.full, r.bitpool_min, r.age);
            fflush(stdout);
            /* With two extra startup packets the standing queue (outage plus
             * 23 ms) passes the 250 ms cap: two whole packets go, not 7,808
             * frames in 32-frame pieces as before. */
            assert(!r.drops && (extra ? r.shed <= 1024 : !r.shed) && r.full == r.shed / 512);
        }
        if (!r.full && !r.drops) {
            if (r.late && extra < 2) ++extra;
            else if (work == STEADY && extra) --extra;
        }
    }
    assert(extra == 0);
    links();
}

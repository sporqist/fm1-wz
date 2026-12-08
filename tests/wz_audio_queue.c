/* SPDX-License-Identifier: GPL-3.0-only */
/* Host-only. Compare alternative startup thresholds without changing the
 * packet format or making an RF or acoustic timing claim. */
#include <assert.h>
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
    assert(size == 119 && (got == 476 || got == 0));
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
    }
    hp_audio_stats(v);
    assert(v[HP_PCM_MAX] == 2048 && v[HP_SBC_MAX] == 2023 && v[HP_FULL] && v[HP_DROP]);
    assert(v[HP_SOURCE] == (unsigned)audible && hp_audio_stuck() == (unsigned)audible);
    assert(v[HP_GAP] == 6 && v[HP_PULL] == 4776 && v[HP_AGE] == 4770);
    assert(v[HP_EMPTY] == 1 && v[HP_ENCODE] == 1);
    unsigned drops = v[HP_DROP];
    if (audible) {
        now += 501;
        assert(!hp_audio_stuck()); /* stale source evidence */
        half();
        assert(hp_audio_stuck());
        assert(pull() && !hp_audio_stuck());
        drops += 256;
    }
    assert(!a2dp_sbc_encoder_init(NULL) && !hp_audio_stuck());
    assert(!a2dp_sbc_encoder_init(cfg));
    hp_audio_stats(v);
    assert(v[HP_LAST_DROP] == drops && v[HP_LAST_FULL] && !v[HP_DROP] && !v[HP_SOURCE]);
    assert(v[HP_LAST_PULL] == (audible ? 5277u : 4776u));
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
    assert(v[HP_AGE] == ~0u);
    int size;
    assert(a2dp_sbc_encoder_get_data(packet, sizeof packet, &size) > 0);
    hp_audio_stats(v);
    assert(v[HP_AGE] == 60);
    cfg[9] = 53;
    assert(!a2dp_sbc_encoder_init(NULL) && !hp_audio_input());
}

enum { STEADY, JITTER, RADIO, HALVES = 1024 };
struct run { unsigned start, late, drops, age, full, hash, delivered; };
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
        if (!pull()) {
            if (h <= HALVES) r.late++;
            continue;
        }
        if (!r.start) r.start = h;
        r.delivered += 512;
        for (unsigned i = 0; i < 476; i++) r.hash = (r.hash ^ packet[i]) * 16777619u;
    }
    hp_audio_stats(v);
    r.drops = v[HP_DROP];
    r.full = v[HP_FULL];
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

int main(void)
{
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
            assert(r.drops && r.full);
            struct run fixed = simulate(0, RADIO);
            assert(fixed.drops && r.drops >= fixed.drops);
            printf("radio 0 %u %u %u %u %u\n", fixed.start * 256, fixed.late,
                   fixed.drops, fixed.age, fixed.delivered);
        }
        if (!r.full && !r.drops) {
            if (r.late && extra < 2) ++extra;
            else if (work == STEADY && extra) --extra;
        }
    }
    assert(extra == 0);
}

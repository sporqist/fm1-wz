/* SPDX-License-Identifier: GPL-3.0-only */
/* Real stereo bus, detector and meter. No radio, speakers or flash. */
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#include <assert.h>
#define FELUCCA_HEADPHONE_AUDIO 1
#include "drum_host.h"

static void restart(unsigned guard)
{
    host_init_live();
    fx_lowcut = fx_usb_fixed = 0;
    master_guard_set(guard);
    (void)master_meter_take();
}

static void sample(int32_t l, int32_t r)
{
    mix_l[0] = l;
    mix_r[0] = r;
    master_block(mixo, 1);
}

static void peaks(void)
{
    restart(0);
    sample(1000, -500);
    sample(0, 0);
    master_meter_t m = master_meter_take();
    assert(m.l == softclip(1000) && m.r == softclip(500) && !m.reduction && !m.clip);
    m = master_meter_take();
    assert(!m.l && !m.r && !m.reduction && !m.clip);
    restart(0);
    sample(21000, 0);
    m = master_meter_take();
    assert(m.reduction && !m.clip && !m.r);
    for (int side = 0; side < 2; side++) {
        restart(0);
        sample(side ? 0 : 1000000, side ? -1000000 : 0);
        m = master_meter_take();
        assert(m.reduction && m.clip == (1u << side));
    }
    restart(0);
    sample(-1000000, 1000000);
    m = master_meter_take();
    assert(m.clip == 3 && m.l == TANH_Q15[256] && m.r == m.l);
    printf("Classic impulse peak %u, reduction %u/32768\n", m.l, m.reduction);

    restart(1);
    sample(-1000000, 1000000);
    m = master_meter_take();
    assert(!m.clip && m.l <= softclip(32000) && m.r <= softclip(32000));
    assert(abs((int)m.l - m.r) <= 1);
    printf("Guard impulse peak %u, reduction %u/32768\n", m.l, m.reduction);
}

static void attack_release(void)
{
    int32_t env[FS], classic[FS];
    for (unsigned guard = 0; guard < 2; guard++) {
        restart(guard);
        unsigned changed = 0, released = 0;
        for (unsigned i = 0; i < FS; i++) {
            /* A single loud attack over a quiet, continuous right channel. */
            int32_t pilot = i & 16 ? 4096 : -4096;
            sample(i ? 0 : 300000, pilot);
            if (!guard) {
                env[i] = lim_env;
                classic[i] = mixo[1];
            } else {
                assert(env[i] == lim_env);
                changed += mixo[1] != classic[i];
                assert(i == 0 || mixo[1] == classic[i]);
            }
            if (i) assert(lim_env <= env[i - 1]);
            if (!released && lim_env == LIM_T) released = i;
        }
        assert(released && released < FS && lim_env == LIM_T);
        if (guard) {
            assert(changed == 1);
            printf("Same detector and release to unity in %u frames, pilot changed on attack only\n", released);
        }
    }
}

static void extremes(void)
{
    uint32_t rng = 302;
    for (unsigned eq = 0; eq <= 2; eq++) {
        restart(1);
        fx_lowcut = (uint8_t)eq;
        for (unsigned i = 0; i < 50000; i++) {
            rng = rng * 1664525u + 1013904223u;
            int32_t l = (rng & 4194303u) - 2097152;
            rng = rng * 1664525u + 1013904223u;
            int32_t r = (rng & 4194303u) - 2097152;
            sample(l, r);
            assert(abs(mixo[0]) <= softclip(32000) && abs(mixo[1]) <= softclip(32000));
        }
        assert(!master_meter_take().clip);
    }
}

static uint64_t nanos(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t)) abort();
    return (uint64_t)t.tv_sec * 1000000000u + t.tv_nsec;
}

static void full_kit(unsigned guard)
{
    restart(guard);
    bench_setup(BENCH_HEAVY);
    song.master_q12 = MASTER_FULL;
    for (unsigned k = 0; k < NTRK; k++) {
        trk[k].p[P_LEVEL] = 127;
        trk[k].p[P_DIST] = 80;
    }
    int32_t left = 0, right = 0;
    uint64_t start = nanos();
    for (unsigned i = 0; i < 4 * FS / CTL; i++) {
        mix_block(mixo, CTL);
        for (unsigned j = 0; j < 2 * CTL; j += 2) {
            if (abs(mixo[j]) > left) left = abs(mixo[j]);
            if (abs(mixo[j + 1]) > right) right = abs(mixo[j + 1]);
        }
    }
    uint64_t elapsed = nanos() - start;
    master_meter_t m = master_meter_take();
    assert(m.l == left && m.r == right && left && right && m.reduction && !m.clip);
    printf("kit guard %u peak %u/%u reduction %u clip %u ns/frame %.3f\n",
           guard, m.l, m.r, m.reduction, m.clip, (double)elapsed / (4 * FS / CTL * CTL));
}

int main(void)
{
    assert(!fx_peak_guard);
    peaks();
    attack_release();
    extremes();
    for (unsigned trial = 0; trial < 5; trial++) {
        full_kit(trial & 1);
        full_kit(!(trial & 1));
    }
    return 0;
}

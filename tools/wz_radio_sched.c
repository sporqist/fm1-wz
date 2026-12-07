/* SPDX-License-Identifier: GPL-3.0-only
 * WZ26 production SBC queues under deterministic synthetic foreground
 * workloads. The DAC arrival clock is fixed. This is not an RF model. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../firmware/src/ble/headphone_audio.c"

void stack_run_loop_resume(void) {}

enum { DURATION = 10000, EDIT = 1, CLOCK = 2, BULK = 0 };
static uint8_t reference[44100 * (DURATION / 1000)]; /* reference stereo SBC payload */
struct msg { unsigned at, kind; };
struct result {
    unsigned age, batch, drops, gap, hash, delivered, count, clk_max, edit_max, bulk;
    unsigned edits[DURATION / 10];
};

static int cmp(const void *a, const void *b)
{
    return (int)*(const unsigned *)a - (int)*(const unsigned *)b;
}

static struct result simulate(unsigned priority, unsigned cap, unsigned sliced, unsigned outage)
{
    struct result r = {.hash = 2166136261u};
    struct msg q[150];
    unsigned n = 0, halves = 0, last = 0;
    uint8_t setup[] = {0, 0, 0, 0, SBC_FREQ_44K1, 3, 1, SBC_MODE_JOINT_STEREO, 0, 53};
    assert(!a2dp_sbc_encoder_init(setup));
    assert(frame_bytes == 119 && frame_samples == 128);
    for (unsigned t = 0; t < DURATION + 500; ++t) {
        /* Input is a non-silent ramp, one 256-frame DAC half at a time. */
        if (t < DURATION && (halves + 1) * 256000u <= t * 44100u) {
            int32_t pcm[512];
            for (unsigned i = 0; i < 512; ++i)
                pcm[i] = (int)((halves * 512u + i) % 8192) - 4096;
            headphone_audio_tap(pcm, 256);
            ++halves;
        }
        if (t < DURATION) {
            assert(n + 42 <= 150);
            if (t % 100 == 0) {
                for (unsigned i = 0; i < 40; ++i) q[n++] = (struct msg){t, BULK};
                q[n++] = (struct msg){t, CLOCK};
            }
            if (t % 10 == 0) q[n++] = (struct msg){t, EDIT};
        }
        unsigned depth = pcm_write - pcm_read;
        if (depth > r.age) r.age = depth;
        /* Each second spend the same 42 ms of foreground work all at
         * once, or in 2 ms chunks with a service opportunity in between. */
        unsigned phase_ms = t % 1000;
        if (t < DURATION && (sliced ? phase_ms < 63 && phase_ms % 3 != 2 : phase_ms < 42))
            continue;
        unsigned before = pcm_read;
        if (cap) {
            unsigned snapshot = pcm_write;
            for (unsigned i = 0; i < cap && encode_one(snapshot); ++i) {}
        } else {
            headphone_audio_service();
        }
        unsigned batch = (pcm_read - before) / frame_samples;
        if (batch > r.batch) r.batch = batch;
        /* A separate stalled sink can still lose audio under any policy. */
        if (t >= 4000 && t < 4000 + outage) continue;
        uint8_t packet[512];
        int bytes;
        int size = a2dp_sbc_encoder_get_data(packet, sizeof packet, &bytes);
        if (size) {
            assert(size == 476 && bytes == 119);
            assert(r.delivered + size <= sizeof reference);
            if (!priority) memcpy(reference + r.delivered, packet, size);
            else if (!outage) assert(!memcmp(reference + r.delivered, packet, size));
            if (t - last > r.gap) r.gap = t - last;
            last = t;
            for (int i = 0; i < size; ++i)
                r.hash = (r.hash ^ packet[i]) * 16777619u;
            r.delivered += size;
        }
        /* One simulated datagram opportunity per millisecond. */
        if (n) {
            unsigned k = 0;
            if (priority)
                for (unsigned i = 1; i < n; ++i)
                    if (q[i].kind > q[k].kind) k = i;
            unsigned wait = t - q[k].at;
            if (q[k].kind == EDIT) {
                r.edits[r.count++] = wait;
                if (wait > r.edit_max) r.edit_max = wait;
            } else if (q[k].kind == CLOCK) {
                if (wait > r.clk_max) r.clk_max = wait;
            } else ++r.bulk;
            for (unsigned i = k + 1; i < n; ++i) q[i - 1] = q[i];
            --n;
        }
    }
    assert(!n && r.bulk == 4000 && r.count == 1000);
    if (!outage) assert(r.delivered == halves / 2 * 476);
    qsort(r.edits, r.count, sizeof *r.edits, cmp);
    r.drops = pcm_dropped;
    printf("%s batch=%u slice=%u stall=%u ms: clock max=%u edit p95/max=%u/%u ms "
           "PCM peak=%u frames max batch=%u SBC pull gap=%u ms dropped=%u frames bytes=%u hash=%08x\n",
           priority ? "priority" : "FIFO", cap, sliced, outage, r.clk_max, r.edits[949],
           r.edit_max, r.age, r.batch, r.gap, r.drops, r.delivered, r.hash);
    return r;
}

int main(void)
{
    struct result a = simulate(0, 0, 0, 0), b = simulate(1, 0, 0, 0);
    struct result c = simulate(1, 4, 0, 0), d = simulate(1, 4, 1, 0);
    struct result e = simulate(1, 4, 1, 150);
    assert(!a.drops && !b.drops && !c.drops && !d.drops && e.drops);
    assert(a.hash == b.hash && b.hash == c.hash && c.hash == d.hash);
    assert(a.delivered && a.delivered == b.delivered && b.delivered == c.delivered && c.delivered == d.delivered);
    assert(b.clk_max < a.clk_max && c.batch <= 4 && c.batch < b.batch && d.gap < c.gap);
    return 0;
}

/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <time.h>
#include "wz_bulk_device.c"

#if WZ_WIFI_SESSION
int sound_open(void) { return so.open; }
int sound_known(void) { return so.known; }
int sound_preview(void) { return so.preview; }
int sound_ready(void) { return so.known && !so.first && !so.action && !so.applying && !so.listen; }
int sound_cursor(void) { return so.cursor; }
int sound_entry(void) { return so.active; }
int sound_filter(void) { return so.filter; }
int sound_edit(void) { return so.edited; }
int sound_pending(void) { return staging.state; }
int sound_armed(void) { return so.confirm != 0; }
int sound_stamp(void) { return (int)so.list.source; }
int sound_snapshot(void) { return (int)so.original; }
int sound_private(void) { return audition_left != 0; }
const char *sound_notice(void) { return so.notice ? so.notice : ""; }
unsigned sound_bank(void) { return proj_hash(&upr, sizeof upr); }
unsigned sound_model(unsigned k) { return trk[k].p[P_MODEL]; }
int sound_capacity(void)
{
    for (unsigned i = 0; i < NTRK; ++i) drum_hit(&trk[i], 110);
    int refused = !wz_audition(TSEL->p);
    for (unsigned i = 0; i < NTRK; ++i) drum_cut(&trk[i]);
    return refused;
}
unsigned sound_step(int dir) { return preset_step(TSEL, TSEL->pre, dir); }
void sound_seed(unsigned track, unsigned slot)
{
    assert(!preset_user_save(slot, &trk[track]));
}
int sound_slot(void) { return smp_slot_of(TSEL->p[P_E4], TSEL->p[P_E5]); }
void sound_sample(void)
{
    drum_set_model(TSEL, DM_SMPL);
    TSEL->p[P_E4] = 0;
    TSEL->p[P_E5] = SMP_SLOT_V(0);
}
void sound_patch(unsigned k)
{
    int16_t value = (int16_t)(motion_rest(k, P_E0) ^ 1);
    *motion_slot(&trk[k], P_E0) = trk[k].p[P_E0] = value;
    if (mo.base_ok & (1u << k)) mo.base[k][P_E0] = value;
    preset_touch(&trk[k]);
}
unsigned sound_hash(unsigned k) { return wz_sound_stamp(k, PRE_NONE); }
void sound_load(unsigned q8) { song.cpu_q8 = q8; }
void sound_master(unsigned gain) { song.master_q12 = gain; }
int sound_tap(void)
{
    int32_t mix[2 * CTL], master[2 * CTL];
    for (unsigned i = 0; i < CTL * 2; ++i) mix[i] = (int)i - 31;
    memcpy(master, mix, sizeof mix);
    const int32_t *stream = wz_private_mix(mix, CTL);
    assert(!memcmp(mix, master, sizeof mix));
    return !!memcmp(stream, mix, sizeof mix);
}

static uint64_t sound_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return (uint64_t)t.tv_sec * 1000000000u + t.tv_nsec;
}

/* Replay the same active voice, with and without room for a tail. */
void sound_transition(unsigned which, unsigned busy, uint32_t *stats)
{
    static const unsigned model[] = {DM_KTRX, DM_ACID, DM_SMPL};
    int32_t pcm[CTL];
    track_t *t = TSEL;
    song.cpu_q8 = busy ? 240 : 32;
    unsigned gap = 0, peak = 0, overlap = 0, worst = 0, attack = 0;
    uint64_t total = 0;
    for (unsigned rep = 0; rep < 256; ++rep) {
        drum_cut(t);
        t->dtail = 0;
        drum_set_model(t, model[which]);
        if (which == 2) sound_sample();
        drum_hit(t, 99);
        track_render(t, pcm, CTL);
        int32_t last = pcm[CTL - 1];
        uint64_t then = sound_ns();
        wz_transition(t);
        overlap += !!wz_tail.track;
        drum_cut(t);
        drum_set_model(t, DM_SDTRX);
        drum_hit(t, 100);
        track_render(t, pcm, CTL);
        unsigned dt = (unsigned)(sound_ns() - then);
        total += dt;
        if (dt > worst) worst = dt;
        assert(!wz_tail.track);
        attack += t->v[0].active;
        for (unsigned i = 0; i < CTL; ++i) {
            unsigned edge = (unsigned)abs(pcm[i] - last);
            if (edge > peak) peak = edge;
            if (i == 0) gap += edge;
            last = pcm[i];
        }
    }
    stats[0] = overlap;
    stats[1] = gap / 256;
    stats[2] = peak;
    stats[3] = (unsigned)(total / 256);
    stats[4] = worst;
    stats[5] = attack;
}
#endif

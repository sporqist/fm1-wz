/* SPDX-License-Identifier: GPL-3.0-only */
/* Real lock playback, manifest selection, guest mapping and project import. */
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
#define SESSION_WIRE_CLOCK 1
#include <assert.h>
#if WZ_WIFI_SESSION
#include "wifi/panel.c"
#else
#include "session_device.c"
#endif

static void setup(void)
{
    device_init(0, NULL);
    replica_test_no_sample_tracks();
    memset(&mo.b, 0, sizeof mo.b);
    drum_set_model(&trk[0], DM_SMPL);
    trk[0].p[P_E4] = 0;
    for (unsigned s = 0; s < LS_N; ++s) trk[0].p[LS_ID[s][LS_DEST]] = 0;
    trk[0].step[7].on = 0;
}

static void dormant(void)
{
    setup();
    assert(!rp_uses_sample(0)); /* silent layer alone is not a live dependency */
    lk_put(&mo.b, lk_key(0, 7, P_E4), SMP_NSETS + 1, 1);
    assert(rp_uses_sample(1));
    assert(!rp_track_uses_set(0, SMP_NSETS + 1, 0, &mo.b, DM_TOM));
    trk[0].step[7].on = 1;
    motion_step(&trk[0], 7, MS_ALL);
    assert(trk[0].p[P_E4] == SMP_NSETS + 1);
    lock_release(0);
    lk_put(&mo.b, lk_key(1, 7, P_LLEVEL), 20, 1);
    trk[1].step[7].on = 0;
    assert(rp_uses_sample(0));
    lk_put(&mo.b, lk_key(0, 8, P_E4), SMP_NSETS + 2, 0);
    assert(!motion_on(0) && rp_uses_sample(2));
    mo.b.on |= 1;
    motion_step(&trk[0], 8, MS_ALL);
    assert(trk[0].p[P_E4] == SMP_NSETS + 2);
    motion_end();
}

static void modulation(void)
{
    setup();
    track_t *t = &trk[0];
    /* Compare against the actual DSP, including truncation of negative depths. */
    for (unsigned s = 0; s < LS_N; ++s) {
        unsigned dest = LS_ID[s][LS_DEST], depth = LS_ID[s][LS_DEPTH];
        t->p[dest] = 5;
        t->p[LS_ID[s][LS_SRC]] = 0;
        for (int base = 0; base < SMP_NALL; ++base) {
            t->p[P_E4] = base;
            for (int d = -64; d <= 64; ++d) {
                t->p[depth] = d;
                for (int sign = -1; sign <= 1; sign += 2) {
                    int32_t acc[LS_N] = {0};
                    t->lfo[0].out = sign * 32767;
                    t->lnum = 0;
                    lfo_slot(t, s, acc);
                    assert(t->lnum == 1 && t->lpid[0] == P_E4);
                    int set = clamp(base + acc[0], 0, SMP_NALL - 1);
                    if (set >= SMP_NSETS) assert(rp_uses_sample(set - SMP_NSETS));
                }
            }
        }
        t->lnum = 0;
        t->p[P_E4] = t->p[depth] = 0;
        assert(!rp_uses_sample(2));
        lk_put(&mo.b, lk_key(0, 7, depth), -64, s & 1);
        assert(rp_uses_sample(2));
        lk_clear_track(&mo.b, 0, LK_BOTH);
        t->p[dest] = 0;
    }
}

static void remap(unsigned logical, unsigned physical, int raw)
{
    setup();
    int set = SMP_NSETS + logical, target = SMP_NSETS + physical;
    unsigned personal = 0x42;
    replica_test_sample_install(logical, personal);
    replica_test_sample_install(physical, 0x29);
    uint32_t own = rp_sample_hash(logical), wanted = rp_sample_hash(physical);
    replica.length = rp_sample_length(physical);
    replica.hash = wanted;
    assert(own && wanted && own != wanted && rp_find_sample(logical));
    assert(smp_find(set, 60) == (0x8000u | (physical << 5)));

    project_t p = {0};
    p.t[0].p[P_MODEL] = DM_SMPL;
    p.t[1].p[P_MODEL] = DM_TOM;
    p.t[1].p[P_E4] = set;
    lk_put(&mo.b, lk_key(0, 7, P_E4), raw, 1);
    lk_put(&mo.b, lk_key(0, 8, P_E4), raw, 0);
    lk_put(&mo.b, lk_key(1, 7, P_E4), raw, 1);
    lk_seal(&mo.b, 0);
    assert(lk_valid(&mo.b, 0));
    trk[0].step[7].on = 1;
    motion_step(&trk[0], 7, MS_ALL);
    assert(trk[0].p[P_E4] == set);
    lock_release(0);
    assert(sf_dep_key(&p, &mo.b, logical, 0, 1) == SF_RELOCATE + logical);
    ws.mode = WS_EDIT;
    sf.importing = 1;
    assert(sf_match(SF_RELOCATE + logical, wanted));
    assert(sf.map[logical] == physical);
    assert(!sf_match(logical, wanted)); /* absolute dependencies may not move */
    p.t[0].p[P_LSET] = p.t[0].p[P_E4] = set;
    sf_remap_import(&p, &mo.b);
    assert(p.t[0].p[P_LSET] == target && p.t[0].p[P_E4] == target);
    assert(mo.b.val[0] == target && mo.b.val[1] == target);
    assert(p.t[1].p[P_E4] == set && mo.b.val[2] == raw);
    assert(rp_sample_hash(logical) == own);
    p.t[0].p[P_LFO1 + LF_DEST] = 5;
    assert(sf_sample_needed(&p, &mo.b, set, 0) == 2);
    p.t[0].p[P_LFO1 + LF_DEST] = 0;
    p.pre[0] = preset_rec_enc(PRE_NFACT);
    upr.s[0].model = DM_SMPL;
    assert(sf_sample_needed(&p, &mo.b, set, 0) == 2);
}

int main(void)
{
    dormant();
    modulation();
    remap(0, 2, SMP_NSETS);
    remap(2, 0, 127); /* legal lock from a different model, clamped on playback */
    puts("sample dependencies: dormant locks, motion, layer, 4128 LFO cases, bidirectional remap and presets OK");
}

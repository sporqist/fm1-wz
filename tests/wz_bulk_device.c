/* SPDX-License-Identifier: GPL-3.0-only */
static unsigned bulk_random;
#define WZ_PAIR_RANDOM() (++bulk_random * 37u)
#include "wz_pair_device.c"

unsigned bulk_position(void) { return RP_PARTS; }
unsigned bulk_cookie(void) { return replica.cookie; }
unsigned bulk_epoch(void) { return live.epoch; }
unsigned bulk_offset(void) { return replica.offset; }
unsigned bulk_part(void) { return replica.part; }

#if WZ_WIFI_SESSION
#include <assert.h>

void bulk_large_sample(void)
{
    smp_user_hdr_t *h = (smp_user_hdr_t *)(void *)(hflash + SMP_USER_BASE);
    uint8_t *p = (uint8_t *)h + SMP_USER_DATA;
    h->data_len = 65536 + 513;
    assert(h->data_len + SMP_USER_DATA <= smp_user_size(0));
    for (unsigned i = 0; i < h->data_len; ++i) p[i] = (uint8_t)(i * 71u + i / 83u);
    h->crc = st_crc32(p, h->data_len);
    h->zone[0].n = 2 * h->data_len;
    h->zone[0].le = h->zone[0].n - 1;
    smp_user_scan(0);
}

void bulk_codec_check(void)
{
    uint8_t src[RP_EXPAND + 1], dst[RP_EXPAND + 2], wire[200];
    unsigned raw = 0, packed = 0;
    for (unsigned scale = 0; scale < 5; ++scale) {
        for (unsigned i = 0; i < sizeof src; ++i)
            src[i] = scale && i % scale == 0 ? (uint8_t)(i * 59u + 1) : 0;
        for (unsigned left = 1; left <= sizeof src; ++left) {
            uint8_t head[8] = { RP_DATA, WZ_BULK };
            rp_bulk_send(head, 0, 0, src, left);
            unsigned n = device_take(wire);
            assert(n > 8 && n <= 200);
            if (wire[1] & RP_PACKED) {
                memset(dst, 0x55, sizeof dst);
                unsigned count = rp_bulk_unpack(wire + 8, n - 8, dst, left);
                assert(count > WZ_FILE_BYTES && count <= left && count <= RP_EXPAND);
                assert(!memcmp(src, dst, count) && dst[count] == 0x55);
                assert(!rp_bulk_unpack(wire + 8, n - 9, dst, left));
                assert(!rp_bulk_unpack(wire + 8, n - 8, dst, count - 1));
                packed++;
            } else {
                assert(n == 8 + (left < WZ_FILE_BYTES ? left : WZ_FILE_BYTES));
                assert(!memcmp(src, wire + 8, n - 8));
                raw++;
            }
        }
    }
    assert(raw && packed);
}
#endif

#if WZ_WIFI_SESSION
/* SESSION > LEAVE, confirmed (wz_panel.c WZ_LEAVE): 1 if it left, 0 if refused (a save in progress). */
int device_leave(void)
{
    uint8_t before = ws.mode;
    wz_quit(0);
    return before && !ws.mode;
}
unsigned bulk_ready(void) { return replica.ready; }
#endif

/* A kit unlike the default and unlike the other unit's: another model on every track, from its first preset with
 * every EDIT knob moved. Track 7 keeps its SAMPLE (replica_test_kit_sample). */
void bulk_kit(unsigned seed)
{
    static const uint8_t model[7] = {DM_KTRX, DM_SDEFM, DM_FM, DM_HMETL, DM_MEMB, DM_B2TRX, DM_CYTRX};
    for (unsigned k = 0; k < 7; ++k) {
        track_t *t = &trk[k];
        drum_set_model(t, model[(k + seed) % 7]);
        for (unsigned i = 0; i < 8; ++i) {
            const param_desc_t *d = model_edit(&DMODELS[t->model], i);
            t->p[P_E0 + i] = (int16_t)(d->min + (int)((seed * 7 + k * 5 + i * 3) % (unsigned)(d->max - d->min + 1)));
        }
        t->p[P_LEVEL] = (int16_t)(50 + k);
    }
}
/* What track k sounds with: the model its voices start with and every knob. */
unsigned bulk_sound(unsigned k)
{
    const track_t *t = &trk[k];
    uint32_t h = t->model;
    for (unsigned i = 0; i < P_COUNT; ++i) h = (h ^ (uint16_t)t->p[i]) * 16777619u;
    return h;
}
/* Track k struck once (velocity 100, C4) from silence with voice age 0, n samples of it into out; the track is put
 * back as it was. The same sound renders the same samples on either unit. */
void bulk_hit_pcm(unsigned k, int32_t *out, unsigned n)
{
    static track_t saved;
    track_t *t = &trk[k];
    uint32_t age = dvage;
    saved = *t;
    drum_cut(t);
    t->dtail = 0;
    dvage = 0;
    drum_play(t, 100, 0);
    for (unsigned at = 0; at < n; at += CTL) track_render(t, out + at, n - at < CTL ? n - at : CTL);
    *t = saved;
    dvage = age;
}

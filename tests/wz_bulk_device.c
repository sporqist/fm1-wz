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

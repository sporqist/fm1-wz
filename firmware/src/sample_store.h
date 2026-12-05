/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef FM1_SAMPLE_STORE_H
#define FM1_SAMPLE_STORE_H
static uint32_t eds_base(uint32_t k) { return SMP_USER_BASE + k * SMP_USER_SIZE; }
static uint32_t eds_max(uint32_t k) { return smp_user_size(k) - SMP_USER_DATA; }
/* [off, off + n) inside slot k: the only flash this file erases or programs */
static int eds_in_slot(uint32_t k, uint32_t off, uint32_t n)
{
    uint32_t b, e;
    if (k >= SMP_USER_SLOTS)
        return 0;
    b = eds_base(k);
    e = b + smp_user_size(k);
    return off >= b && off < e && n && n <= e - off;
}
static int eds_erase(uint32_t k, uint32_t off)
{
    if ((off & 0xFFFu) || !eds_in_slot(k, off, 0x1000u))
        return -9;
    return st_erase(off);
}
static int eds_prog(uint32_t k, uint32_t off, const void *p, uint32_t n)
{
    if (!eds_in_slot(k, off, n))
        return -9;
    return st_prog(off, p, n);
}

/* 80 bytes at a sector's +0xF00 that the loader / boot ROM could take for an update record: their u16 at 0 is not
 * 0 and is the CRC-16 (poly 0x1021, init 0) of bytes 2..79 (ldr_core.c also wants 0x5441 at 6: not asked here) */
static int eds_record(const uint8_t *w)
{
    uint32_t c = 0, i, j, v = (uint32_t)w[0] | (uint32_t)w[1] << 8;
    for (i = 2; i < 80u; i++) {
        c ^= (uint32_t)w[i] << 8;
        for (j = 0; j < 8u; j++)
            c = c & 0x8000u ? (c << 1) ^ 0x1021u : c << 1;
        c &= 0xFFFFu;
    }
    return v && v == c;
}

/* slot k's voices end (its zones read 0 samples) and nothing reads its flash until it is scanned again */
static void eds_silence(uint32_t k)
{
    uint32_t i;
    fm1_irq_off();
    usr_nz[k] = 0;
    for (i = 0; i < 16u; i++)
        usr_zone[k][i].n = 0;
    smp_user_gen++;
    fm1_irq_on();
}
static void eds_rescan(uint32_t k)
{
    fm1_irq_off();
    smp_user_scan(k);
    fm1_irq_on();
}

/* a header the device plays (eng_sample.c smp_user_scan's checks), for slot k, data length len, CRC crc */
static int eds_hdr_ok(const smp_user_hdr_t *h, uint32_t k, uint32_t len, uint32_t crc)
{
    uint32_t i, sz = smp_user_size(k);
    if (h->magic != SMP_USER_MAGIC || h->version != 1 || !h->nz || h->nz > 16u || h->data_len != len ||
        h->data_len > sz - SMP_USER_DATA || h->crc != crc)
        return 0;
    for (i = 0; i < h->nz; i++) {
        const smp_zone_t *z = &h->zone[i];
        if (z->off > h->data_len || z->n > 2u * sz || z->off + (z->n + 1u) / 2u > h->data_len || z->idx > 88u ||
            !z->rate || z->rate > 4u << 16 || z->ls > z->le || z->le >= z->n || z->lo > z->hi)
            return 0;
    }
    return 1;
}

#endif

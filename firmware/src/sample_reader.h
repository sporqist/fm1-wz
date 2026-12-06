/* SPDX-License-Identifier: GPL-3.0-only */
/* Factory blocks are immutable. Each reader owns its cache, so seeks, audio
 * interrupts and simultaneous voices can never invalidate another read. */
#ifdef SMP_PACKED_START
typedef struct {
    const uint8_t *base;
    unsigned packed, used, next;
    unsigned last_block;
    const uint8_t *last_data;
    struct { unsigned block; uint8_t data[64]; } cache[3]; /* forward, crossfade, ping-pong lookahead */
} smp_reader_t;

static void smp_reader_init(smp_reader_t *r, const uint8_t *base)
{
    uintptr_t offset = (uintptr_t)base - (uintptr_t)SMP_DATA;
    r->base = base;
    r->packed = offset >= SMP_PACKED_START && offset < sizeof SMP_DATA;
    r->used = r->next = 0;
    r->last_block = UINT32_MAX;
}
#define SMP_READER(d, base) smp_reader_t d##_reader, *d = &d##_reader; smp_reader_init(d, base)

static void smp_unpack(const uint8_t *p, const smp_code_t *table, uint8_t out[64])
{
    unsigned bit = 0, prev = 0;
    for (unsigned i = 0; i < 64; i++) {
        /* At most nine bits, even with seven bits already consumed. Find
         * the canonical width from the cumulative ends of widths 1..8. */
        unsigned index = ((p[0] << 8 | p[1]) >> (7 - bit)) & 511;
        unsigned k = index >= table->limit[3] ? 4 : 0;
        k += index >= table->limit[k + 1] ? 2 : 0;
        k += index >= table->limit[k];
        k += index >= table->limit[7];
        unsigned rank = (uint8_t)((index >> (8 - k)) + table->bias[k]);
        unsigned value = SMP_SYMBOLS[table->base + rank];
        bit += k + 1;
        p += bit >> 3;
        bit &= 7;
        if (rank == table->escape) {
            value = ((p[0] << 8 | p[1]) >> (8 - bit)) & 255;
            p++;
        }
        prev = out[i] = value ^ (prev & 128 ? 0x88 : 0);
    }
}

static __attribute__((noinline)) const uint8_t *smp_block(smp_reader_t *r, unsigned block)
{
    for (unsigned slot = 0; slot < r->used; slot++)
        if (r->cache[slot].block == block)
            return r->cache[slot].data;
    const uint8_t *group = r->base + 1 + 5 * (block >> 2);
    unsigned k = block & 3u, low = group[1 + k];
    unsigned start = low + ((group[0] + (low < group[1])) << 8);
    /* Entry four starts a new group with its own high byte. */
    if ((uint8_t)(group[2 + k + (k == 3)] - low) == 64)
        return r->base + start;
    unsigned slot = r->next;
    r->next = slot == 2 ? 0 : slot + 1;
    if (r->used < 3)
        r->used++;
    r->cache[slot].block = block;
    smp_unpack(r->base + start, SMP_CODES + r->base[0], r->cache[slot].data);
    return r->cache[slot].data;
}

static uint8_t smp_byte(smp_reader_t *r, unsigned index)
{
    if (!r->packed)
        return r->base[index];
    unsigned block = index >> 6;
    if (r->last_block != block) {
        r->last_data = smp_block(r, block);
        r->last_block = block;
    }
    return r->last_data[index & 63];
}
#else
typedef const uint8_t smp_reader_t;
#define SMP_READER(d, base) smp_reader_t *d = (base)
#define smp_byte(d, index) ((d)[index])
#endif

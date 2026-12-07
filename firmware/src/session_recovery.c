/* SPDX-License-Identifier: GPL-3.0-only */
/* WZ recovery uses one inactive sector from each named project's record,
 * locks and variations ranges. Legacy named records keep the FELU header.
 * Recovery's project starts at offset zero (FDRG) and its commit lives in the
 * lock sector. All recovery writes end before the updater's 0xf00 sweep. */
#define SR_MAGIC 0x31524357u  /* WCR1 */
enum { SR_PROJECT, SR_LOCKS, SR_VARS, SR_PARTS, SR_SECTORS = 8, SR_NONE = 255 };
typedef struct {
    uint32_t magic, seq, crc[SR_PARTS], dependencies;
    uint16_t size[SR_PARTS];
    uint8_t sector[SR_PARTS], reserved;
    uint32_t hcrc;
} sr_head_t;
_Static_assert(sizeof(sr_head_t) == 40u, "recovery commit layout");
_Static_assert(sizeof(project_t) <= 0xf00u && ST_PAYLOAD_OFF + sizeof(lk_bank_t) <= 0xf00u &&
               ST_PAYLOAD_OFF + VAR_BYTES <= 0xf00u, "recovery must leave the updater sweep erased");
static struct {
    sr_head_t record;
    uint8_t known, valid;
} sr_cache __attribute__((section(".pool")));

static unsigned sr_object(unsigned part, unsigned slot)
{
    static const uint8_t first[SR_PARTS] = {OBJ_PROJECT0, OBJ_LOCKS0, OBJ_VAR0};
    return first[part] + slot;
}

static uint32_t sr_base(unsigned part, unsigned sector)
{
    return st_sector(sr_object(part, sector / 2u), sector & 1u);
}

static const uint8_t *sr_body(unsigned part, unsigned sector)
{
    return VAR_XIP(sr_base(part, sector) + (part == SR_PROJECT ? 0u : ST_PAYLOAD_OFF));
}

static int sr_newer(uint32_t a, uint32_t b)
{
    return a != b && a - b < 0x80000000u;
}

static int sr_current(sr_head_t *current)
{
    if (sr_cache.known) {
        if (sr_cache.valid) *current = sr_cache.record;
        return sr_cache.valid;
    }
    int found = 0;
    for (unsigned i = 0; i < SR_SECTORS; ++i) {
        sr_head_t h;
        if (st_read(sr_base(SR_LOCKS, i), &h, sizeof h) || h.magic != SR_MAGIC ||
            h.sector[SR_LOCKS] != i || h.sector[SR_PROJECT] >= SR_SECTORS ||
            h.size[SR_PROJECT] != sizeof(project_t) || h.size[SR_LOCKS] != sizeof(lk_bank_t) ||
            (h.size[SR_VARS] ? h.size[SR_VARS] < 8u || h.size[SR_VARS] > VAR_BYTES || h.sector[SR_VARS] >= SR_SECTORS
                             : h.sector[SR_VARS] != SR_NONE) ||
            h.hcrc != st_crc32(&h, sizeof h - 4u) || (found && !sr_newer(h.seq, current->seq)))
            continue;
        unsigned part = 0;
        for (; part < SR_PARTS; ++part)
            if (h.size[part] && st_crc32(sr_body(part, h.sector[part]), h.size[part]) != h.crc[part])
                break;
        if (part != SR_PARTS) continue;
        *current = h;
        found = 1;
    }
    if (found) sr_cache.record = *current;
    sr_cache.known = 1;
    sr_cache.valid = (uint8_t)found;
    return found;
}

/* Find the two banks referenced by the durable project header, even after an
 * interrupted replacement left a newer, unreferenced bank on the other side. */
static void sr_named_copies(unsigned slot, int copy[SR_PARTS])
{
    st_hdr_t h;
    int project = st_current(OBJ_PROJECT0 + slot, &h);
    copy[SR_PROJECT] = project;
    copy[SR_LOCKS] = copy[SR_VARS] = -1;
    if (project < 0 || h.len != sizeof(project_t)) return;
    const project_t *p = (const project_t *)st_buf;
    if (p->magic != PROJ_MAGIC && p->magic != PROJ_MAGIC_VF) return;
    unsigned lock_count = p->lk_n, var_len = p->var_len;
    uint32_t lock_link = p->lk_link, var_link = p->var_link;
    for (unsigned i = 0; i < 2; ++i) {
        const lk_bank_t *locks = (const lk_bank_t *)sr_body(SR_LOCKS, slot * 2u + i);
        if (copy[SR_LOCKS] < 0 && lock_count && !st_head(OBJ_LOCKS0 + slot, i, &h) && h.len == sizeof *locks &&
            lk_valid(locks, slot) && locks->count == lock_count && proj_link(locks) == lock_link &&
            st_crc32(locks, h.len) == h.crc)
            copy[SR_LOCKS] = (int)i;
        const var_bank_t *vars = (const var_bank_t *)sr_body(SR_VARS, slot * 2u + i);
        if (copy[SR_VARS] < 0 && var_len >= 8u && var_len <= VAR_BYTES && !st_head(OBJ_VAR0 + slot, i, &h) &&
            h.len == var_len && var_valid(vars, slot, var_len) && var_link_of(vars) == var_link &&
            st_crc32(vars, h.len) == h.crc)
            copy[SR_VARS] = (int)i;
    }
}

static int sr_program(uint32_t base, const uint8_t *src, unsigned len)
{
    uint8_t page[256];
    while (len) {
        unsigned n = len < sizeof page ? len : sizeof page;
        memcpy(page, src, n);   /* sources can be data on the flash itself */
        if (st_prog(base, page, n)) return 0;
        base += n;
        src += n;
        len -= n;
    }
    return 1;
}

static int sr_write(sr_head_t *h, const uint8_t *data[SR_PARTS], const sr_head_t *old, const unsigned skip[SR_PARTS])
{
    unsigned used[SR_PARTS];
    memcpy(used, skip, sizeof used);
    for (unsigned s = 0; s < 4; ++s) {
        int copy[SR_PARTS];
        sr_named_copies(s, copy);
        for (unsigned part = 0; part < SR_PARTS; ++part)
            if (copy[part] >= 0) used[part] |= 1u << (2u * s + copy[part]);
    }
    for (unsigned part = 0; part < SR_PARTS; ++part) {
        if (old && old->size[part]) used[part] |= 1u << old->sector[part];
        h->sector[part] = SR_NONE;
        if (!h->size[part]) continue;
        for (unsigned i = 0; i < SR_SECTORS; ++i) {
#if WZ_WIFI_SESSION
            /* Rotate through all eligible sectors instead of hot-spotting
             * the lowest two. Never reclaim the current verified record. */
            unsigned n = old && old->size[part] ? (old->sector[part] + 1u + i) % SR_SECTORS : i;
#else
            unsigned n = i;
#endif
            if (!(used[part] & (1u << n))) { h->sector[part] = (uint8_t)n; break; }
        }
        if (h->sector[part] == SR_NONE) return 0;
    }
    for (unsigned part = 0; part < SR_PARTS; ++part) {
        unsigned size = h->size[part];
        if (!size) continue;
        unsigned sector = h->sector[part];
        uint32_t base = sr_base(part, sector);
        uint32_t body = base + (part == SR_PROJECT ? 0u : ST_PAYLOAD_OFF);
        if (st_erase(base) || !sr_program(body, data[part], size) || st_crc32(sr_body(part, sector), size) != h->crc[part])
            return 0;
    }
    h->magic = SR_MAGIC;
    h->seq = old ? old->seq + 1u : 1u;
    if (!h->seq) h->seq = 1u;
    h->hcrc = st_crc32(h, sizeof *h - 4u);
    uint32_t commit = sr_base(SR_LOCKS, h->sector[SR_LOCKS]);
    sr_head_t check;
    sr_cache.known = 0;
    if (st_prog(commit, h, sizeof *h) || st_read(commit, &check, sizeof check) || memcmp(h, &check, sizeof *h)) return 0;
    sr_cache.record = *h;
    sr_cache.known = sr_cache.valid = 1;
    return 1;
}

static int sr_checkpoint_at(const uint8_t *data[SR_PARTS], const unsigned size[SR_PARTS],
                            uint32_t dependencies, unsigned variation)
{
    if (size[SR_PROJECT] != sizeof(project_t) || size[SR_LOCKS] != sizeof(lk_bank_t) ||
        (size[SR_VARS] && (size[SR_VARS] < 8u || size[SR_VARS] > VAR_BYTES))) return 0;
    sr_head_t h = {0}, old;
    int previous = sr_current(&old);
    h.dependencies = dependencies;
    h.reserved = (uint8_t)variation; /* WCR1, CRC covered. Legacy readers ignore it. */
    for (unsigned i = 0; i < SR_PARTS; ++i) {
        h.size[i] = (uint16_t)size[i];
        h.crc[i] = size[i] ? st_crc32(data[i], size[i]) : 0;
    }
    if (previous && h.reserved == old.reserved && h.dependencies == old.dependencies && !memcmp(h.size, old.size, sizeof h.size) &&
        !memcmp(h.crc, old.crc, sizeof h.crc)) return 1;
    static const unsigned none[SR_PARTS];
    return sr_write(&h, data, previous ? &old : 0, none);
}

static int sr_checkpoint(const uint8_t *data[SR_PARTS], const unsigned size[SR_PARTS], uint32_t dependencies)
{
    return sr_checkpoint_at(data, size, dependencies, 0);
}

/* Snapshot the possible targets of all three phases before doing any of
 * them, so a later normal write cannot relocate over an uncommitted bank. */
static int sr_protect(unsigned slot, const unsigned dest[SR_PARTS])
{
    sr_head_t old;
    if (!sr_current(&old)) return 1;
    unsigned skip[SR_PARTS];
    unsigned hit = 0;
    for (unsigned i = 0; i < SR_PARTS; ++i) {
        unsigned n = 2u * slot + dest[i];
        skip[i] = 1u << n;
        hit |= old.sector[i] == n;
    }
    if (!hit) return 1;
    const uint8_t *data[SR_PARTS];
    for (unsigned i = 0; i < SR_PARTS; ++i)
        data[i] = old.size[i] ? sr_body(i, old.sector[i]) : 0;
    sr_head_t moved = old;
    return sr_write(&moved, data, &old, skip);
}

/* WZ-only named saver. Ordinary projects, RESTORE and explicit copies all go
 * through here. Frozen storage.c remains the fallback for unrelated objects. */
static int st_save(uint32_t obj, const void *src, uint32_t len)
{
    unsigned part, slot;
    if (obj >= OBJ_VAR0 && obj < OBJ_VAR0 + 4u) { part = SR_VARS; slot = obj - OBJ_VAR0; }
    else if (obj >= OBJ_LOCKS0 && obj < OBJ_LOCKS0 + 4u) { part = SR_LOCKS; slot = obj - OBJ_LOCKS0; }
    else if (obj >= OBJ_PROJECT0 && obj < OBJ_PROJECT0 + 4u) { part = SR_PROJECT; slot = obj - OBJ_PROJECT0; }
    else return st_save_raw(obj, src, len);
    if (len > ST_PAYLOAD_MAX) return -1;
    st_hdr_t newest;
    int cur = st_current(obj, &newest);
    if (cur >= 0 && newest.len == len && !memcmp(st_buf, src, len)) return 0;

    int named[SR_PARTS];
    unsigned dest[SR_PARTS];
    sr_named_copies(slot, named);
    for (unsigned i = 0; i < SR_PARTS; ++i) {
        st_hdr_t h;
        int current = named[i];
        if (current < 0) current = i == part ? cur : st_current(sr_object(i, slot), &h);
        dest[i] = current == 0 ? 1u : 0u;
    }
    if (!sr_protect(slot, dest)) return -7;
    if (dest[part] == (cur == 0 ? 1u : 0u)) return st_save_raw(obj, src, len);
    uint32_t base = st_sector(obj, dest[part]);
    st_hdr_t h = {0};
    h.magic = ST_MAGIC;
    h.type = (uint16_t)obj;
    h.slot = (uint16_t)dest[part];
    h.seq = cur < 0 ? 1u : newest.seq + 1u;
    h.len = len;
    h.crc = st_crc32(src, len);
    h.rsv[0] = h.rsv[1] = UINT32_MAX;
    h.hcrc = st_crc32(&h, sizeof h - 4u);
    st_hdr_t check;
    if (st_erase(base) || !sr_program(base + ST_PAYLOAD_OFF, src, len) || st_prog(base, &h, sizeof h) ||
        st_head(obj, dest[part], &check) || memcmp(&h, &check, sizeof h) || st_body(obj, dest[part], &check)) return -7;
    return 0;
}

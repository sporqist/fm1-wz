/* SPDX-License-Identifier: GPL-3.0-only */
/* A confirmed guest-destination save pulls an immutable host snapshot. The
 * guest alone selects its destination. Requests name a transfer, object and
 * byte offset so a lost reply can only repeat a read. */
#if WZ_WIFI_SESSION
#include "wifi/wz_wifi.h"
_Static_assert((int)WS_FILE_DATA == (int)WZ_FILE_REPLY, "Wi-Fi file reply opcode");
#endif
enum { SF_META = 3, SF_DEPS, SF_CLOSE, SF_ERROR, SF_ZERO = 128 };
enum { SF_ROWS = SMP_USER_SLOTS, SF_PRESETS = SF_ROWS + 4, SF_DEP_COUNT = SF_PRESETS + NTRK };
enum { SF_RELOCATE = 128, SF_CONFLICT = 254, SF_UNUSED = 255 };
static struct {
    uint32_t cookie, serial, heard, sent, destination, hash[3], rolling;
    unsigned size[3];
    uint16_t at;
    uint8_t wide, part, slot, peer, importing, map[SMP_USER_SLOTS];
} sf __attribute__((section(".pool")));

static int ws_file_active(void) { return sf.cookie != 0; }

static void ws_file_end(unsigned status)
{
    if (!sf.cookie) return;
    if (ws.mode == WS_EDIT) {
        ws.peer[sf.peer].last_status = (uint8_t)status;
        if (sf.importing) ss_import_abort();
    } else ss_export_end();
    sf.cookie = sf.importing = 0;
    /* A regular replica object may have occupied the same scratch space. */
    replica.fetching = replica.valid = replica.offset = 0;
    ++replica.cookie;
    replica.sent = fm1_ms - 100u;
    replica.peer_seen = fm1_ms;
}

static int ws_file_start(ws_peer_t *peer, unsigned slot, uint32_t stamp)
{
    if (ws.mode != WS_EDIT || sf.cookie || replica_editor_busy()) return WS_BUSY;
    if (!++sf.serial) ++sf.serial;
    sf.cookie = sf.serial;
    sf.wide = 0;
    sf.part = SF_META;
    sf.slot = (uint8_t)slot;
    sf.peer = (uint8_t)(peer - ws.peer);
    sf.destination = stamp;
    sf.at = 0;
    for (unsigned k = 0; k < SMP_USER_SLOTS; ++k) sf.map[k] = (uint8_t)k;
    sf.heard = fm1_ms;
    sf.sent = fm1_ms - 100u;
    return WS_SAVING;
}

static void sf_ask(unsigned part)
{
    uint8_t q[10] = {WS_FILE_GET, (uint8_t)part};
    fml_wr32(q+2, sf.cookie);
    q[6] = (uint8_t)sf.at;
    q[7] = (uint8_t)(sf.at >> 8);
    q[8] = sf.slot;
    unsigned len = 9;
#if WZ_WIFI_SESSION
    if (sf.wide && part < 3) q[len++] = WZ_FILE_BYTES;
#endif
    if (ble_fml_send(q, len)) sf.sent = fm1_ms;
}

static int ws_file_frame(void)
{
    if (!sf.cookie) return 0;
    if (transport_busy() || chain_busy() || replica_editor_busy() || fm1_ms - sf.heard >= 3500u) {
        ws_file_end(WS_TIMEOUT);
        return 0;
    }
    if (ws.mode == WS_EDIT && fm1_ms - sf.sent >= 100u) sf_ask(sf.part);
    return 1;
}

/* A lock may predate the current model. Resolve SET exactly as motion_step
 * does, even if the stored knob value exceeds the sampler's range. */
static int sf_lock_set(const project_t *p, unsigned key, int value)
{
    unsigned id = key & 127u, k = key >> 13;
    if (id == P_LSET || (id == P_E4 && p->t[k].p[P_MODEL] == DM_SMPL))
        return clamp(value, 0, SMP_NALL - 1);
    return -1;
}

/* Preserve absolute references on standalone playback. A bank selected by a
 * sample-set LFO can reach other user sets depending on depth and automation.
 * Check every user set in that case, including empty sets on the source. */
static int sf_sample_needed(const project_t *p, const lk_bank_t *b, unsigned set, unsigned source)
{
    int direct = 0, absolute = 0, sample = 0;
    for (unsigned k = 0; k < NTRK; ++k) {
        const int16_t *v = p->t[k].p;
        if (v[P_LSET] == (int)set) direct = 1;
        unsigned preset = preset_rec_dec(p->pre[k]);
        if (preset >= PRE_NFACT && preset < PRE_NID && upr.s[preset-PRE_NFACT].model == DM_SMPL)
            absolute = 1;
        if (v[P_MODEL] != DM_SMPL) continue;
        sample = 1;
        if (v[P_E4] == (int)set) direct = 1;
        for (unsigned s = 0; s < LS_N; ++s) {
            unsigned id = LS_ID[s][LS_DEST];
            if ((id < P_NSTORED ? v[id] : proj_xp_get(p, k, id)) == 5) absolute = 1;
        }
    }
    for (unsigned i = 0; b && i < b->count; ++i)
        if (sf_lock_set(p, b->key[i], b->val[i]) == (int)set) direct = 1;
    unsigned from = p->rsv[2] == SS_UNSLOTTED ? SS_UNSLOTTED : b ? b->slot : source;
    for (unsigned j = 0; sample && j < p->song.count; ++j)
        if (p->song.row[j].slot != from) absolute = 1; /* external row banks keep their selectors */
    return absolute ? 2 : direct;
}

static int sf_dep_hash(unsigned key, int durable, uint32_t *hash)
{
    if (key < SF_ROWS) {
        if (!usr_nz[key]) { *hash = 0; return 1; }
        const smp_user_hdr_t *h = (const void *)smp_user_xip(key);
        if (!rp_sample_length(key) || st_crc32(smp_user_xip(key)+SMP_USER_DATA, h->data_len) != h->crc)
            return 0;
        *hash = rp_sample_hash(key);
    } else if (key < SF_PRESETS) {
        unsigned row = key-SF_ROWS;
        if (!durable) {
            if (!proj_ok(&proj_slot[row])) return 0;
            *hash = proj_slot[row].sum;
        }
        else {
#if FELUCCA_FLASH
            int copy[SR_PARTS];
            sr_named_copies(row, copy);
            if (copy[SR_PROJECT] < 0) return 0;
            const project_t *p = VAR_XIP(st_sector(OBJ_PROJECT0+row, (unsigned)copy[SR_PROJECT])+ST_PAYLOAD_OFF);
            if (!proj_ok(p) || (p->lk_n && copy[SR_LOCKS] < 0) || (p->var_len && copy[SR_VARS] < 0)) return 0;
            *hash = p->sum;
#else
            return 0;
#endif
        }
    } else *hash = proj_hash(&upr.s[key-SF_PRESETS], sizeof upr.s[0]);
    return 1;
}

static unsigned sf_dep_key(const project_t *p, const lk_bank_t *b, unsigned i, unsigned from, unsigned dest)
{
    if (i < SF_ROWS) {
        int needed = sf_sample_needed(p, b, SMP_NSETS+i, from);
        return !needed ? SF_UNUSED : needed == 1 ? i+SF_RELOCATE : i;
    }
    if (i < SF_PRESETS) {
        unsigned row = i-SF_ROWS;
        for (unsigned j = 0; j < p->song.count; ++j) {
            if (p->song.row[j].slot != row) continue;
            if (row == from || (from == SS_UNSLOTTED && row == dest && !proj_ok(&proj_slot[row])))
                return SF_UNUSED; /* self rows follow the destination slot */
            return row == dest ? SF_CONFLICT : i;
        }
        return SF_UNUSED;
    }
    unsigned id = preset_rec_dec(p->pre[i-SF_PRESETS]);
    return id >= PRE_NFACT && id < PRE_NID ? SF_PRESETS+id-PRE_NFACT : SF_UNUSED;
}

static int sf_deps_from(const project_t *p, const lk_bank_t *locks, uint32_t *hash, unsigned from)
{
    if (!chain_valid(&p->song)) return 0;
    uint32_t value, h = 2166136261u;
    for (unsigned i = 0; i < SF_DEP_COUNT; ++i) {
        unsigned key = sf_dep_key(p, locks, i, from, 4);
        if (key == SF_UNUSED) continue;
        key &= ~SF_RELOCATE;
        if (!sf_dep_hash(key, 1, &value)) return 0;
        if (ws.mode == WS_SHARE && key >= SF_ROWS && key < SF_PRESETS &&
            proj_slot[key-SF_ROWS].sum != value) return 0;
        h = ((h ^ key) * 16777619u ^ value) * 16777619u;
    }
    *hash = h;
    return 1;
}

static int sf_recovery_deps(const project_t *p, const lk_bank_t *locks, uint32_t *hash)
{
    return sf_deps_from(p, locks, hash, p->rsv[2] == SS_UNSLOTTED ? SS_UNSLOTTED : locks->slot);
}

static int sf_match(unsigned key, uint32_t wanted)
{
    uint32_t hash;
    if (key == SF_UNUSED) return 1;
    if (key >= SF_RELOCATE && key < SF_RELOCATE+SF_ROWS) {
        key -= SF_RELOCATE;
        for (unsigned i = 0; i < SF_ROWS; ++i) {
            unsigned physical = (key+i) % SF_ROWS;
            if (sf_dep_hash(physical, 1, &hash) && hash == wanted) {
                sf.map[key] = (uint8_t)physical;
                return 1;
            }
        }
        return 0;
    }
    return key < SF_PRESETS+PRE_NUSER && sf_dep_hash(key, 1, &hash) && hash == wanted;
}

static void sf_host(const uint8_t *q, unsigned request_len)
{
    unsigned part = q[1], at = q[6] | (unsigned)q[7] << 8;
    uint32_t cookie = fml_rd32(q+2);
    uint8_t out[20];
    memcpy(out, q, 8);
    out[0] = WS_FILE_DATA;
    if (!sf.cookie && part == SF_META) {
        if (transport_busy() || chain_busy() || replica_editor_busy() || !ss_export_begin()) {
            out[1] = SF_ERROR;
            ble_fml_send(out, 8);
            return;
        }
        sf.cookie = cookie;
        sf.slot = q[8];
        for (unsigned i = 0; i < 3; ++i) {
            const uint8_t *src = ss_export_part(i, &sf.size[i]);
            sf.hash[i] = proj_hash(src, sf.size[i]);
        }
    }
    if (cookie != sf.cookie || q[8] != sf.slot) return;
    sf.heard = fm1_ms;
    unsigned len = 8;
    if (part == SF_META) {
        out[6] = (uint8_t)sf.size[2]; out[7] = (uint8_t)(sf.size[2] >> 8);
        for (unsigned i = 0; i < 3; ++i) fml_wr32(out+8+i*4, sf.hash[i]);
#if WZ_WIFI_SESSION
        /* Legacy readers mask this flag on metadata. */
        out[1] |= SF_ZERO;
#endif
        len = 20;
    } else if (part == SF_CLOSE) {
        ws_file_end(WS_OK);
        return;
    } else if (part == SF_DEPS && at < SF_DEP_COUNT) {
        unsigned bytes;
        const project_t *project = (const void *)ss_export_part(0, &bytes);
        const lk_bank_t *locks = (const void *)ss_export_part(1, &bytes);
        unsigned from = project->rsv[2] == SS_UNSLOTTED ? SS_UNSLOTTED : locks->slot;
        unsigned key = chain_valid(&project->song) ? sf_dep_key(project, locks, at, from, sf.slot) : SF_CONFLICT;
        uint32_t hash = 0;
        if (key < SF_CONFLICT && !sf_dep_hash(key & ~SF_RELOCATE, 0, &hash)) key = SF_CONFLICT;
        out[8] = (uint8_t)key;
        fml_wr32(out+9, hash);
        len = 13;
    } else if (part < 3 && at < sf.size[part]) {
        unsigned n;
        const uint8_t *src = ss_export_part(part, &n);
        if (!src || n != sf.size[part]) return;
        src += at;
        unsigned left = n - at, zeros = 0;
        while (zeros < left && !src[zeros]) ++zeros;
        if (zeros > 12) {
            out[1] |= SF_ZERO;
            out[8] = (uint8_t)zeros; out[9] = (uint8_t)(zeros >> 8);
            len = 10;
        } else {
#if WZ_WIFI_SESSION
            if (request_len == 10 && q[9] == WZ_FILE_BYTES) {
                wz_wifi_file_send(out, src, left < WZ_FILE_BYTES ? left : WZ_FILE_BYTES);
                return;
            }
#else
            (void)request_len;
#endif
            unsigned bytes = left < 12 ? left : 12;
            memcpy(out+8, src, bytes);
            len += bytes;
        }
    } else return;
    ble_fml_send(out, len);
}

static void sf_finish(unsigned status)
{
    sf_ask(SF_CLOSE);
    ws_file_end(status);
}

static void sf_guest(const uint8_t *p, unsigned n)
{
    if (!sf.cookie || sf.cookie != fml_rd32(p+2)) return;
    unsigned part = p[1] & ~SF_ZERO, at = p[6] | (unsigned)p[7] << 8;
    if (part == SF_ERROR) { sf_finish(WS_REFUSED); return; }
    if (part != sf.part || (part != SF_META && at != sf.at)) return;
    if (part == SF_META && n == 20) {
        sf.wide = !!(p[1] & SF_ZERO);
        sf.size[0] = sizeof(project_t); sf.size[1] = sizeof(lk_bank_t); sf.size[2] = at;
        if (at > VAR_BYTES) { sf_finish(WS_REFUSED); return; }
        for (unsigned i = 0; i < 3; ++i) sf.hash[i] = fml_rd32(p+8+i*4);
        sf.part = SF_DEPS;
    } else if (part == SF_DEPS && n == 13) {
        if (!sf_match(p[8], fml_rd32(p+9))) {
            sf_finish(WS_DEPENDENCY);
            return;
        }
        if (++sf.at == SF_DEP_COUNT) {
            if (ss_slot_stamp(sf.slot) != sf.destination || !ss_import_begin(sf.slot, sf.size)) {
                sf_finish(WS_REFUSED); return;
            }
            sf.importing = 1;
            sf.part = sf.at = 0;
            sf.rolling = 2166136261u;
        }
    } else if (part < 3 && n > 8) {
        static const uint8_t zero[16] = {0};
        int blank = (p[1] & SF_ZERO) != 0;
        if (blank && n != 10) return;
        unsigned count = blank ? p[8] | (unsigned)p[9] << 8 : n-8;
        if (!count || count > sf.size[part]-at) return;
        while (count) {
            unsigned take = count < sizeof zero ? count : sizeof zero;
            const uint8_t *src = blank ? zero : p+8+(sf.at-at);
            if (!ss_import_write(part, sf.at, src, take)) { sf_finish(WS_REFUSED); return; }
            for (unsigned i = 0; i < take; ++i) sf.rolling = (sf.rolling ^ src[i]) * 16777619u;
            sf.at += (uint16_t)take;
            count -= take;
        }
        if (sf.at == sf.size[part]) {
            if (sf.rolling != sf.hash[part]) { sf_finish(WS_CHANGED); return; }
            sf.rolling = 2166136261u;
            ++sf.part;
            sf.at = 0;
            if (sf.part == 3 || (sf.part == 2 && !sf.size[2])) {
                sf_finish(ss_import_commit() ? WS_OK : WS_REFUSED);
                return;
            }
        }
    } else return;
    sf.heard = fm1_ms;
    sf.sent = fm1_ms - 100u;
}

static void ws_file_rx(const uint8_t *p, unsigned n)
{
    if (!ws_live() || n < 8 || !fml_rd32(p+2)) return;
    unsigned max_reply = 20;
    int valid_request = n == 9;
#if WZ_WIFI_SESSION
    if (sf.wide && (p[1] < 3)) max_reply = 8 + WZ_FILE_BYTES;
    valid_request |= n == 10 && p[1] < 3 && p[9] == WZ_FILE_BYTES;
#endif
    if (n > max_reply) return;
    if (p[0] == WS_FILE_GET && ws.mode == WS_SHARE && valid_request && p[8] < 4) sf_host(p, n);
    if (p[0] == WS_FILE_DATA && ws.mode == WS_EDIT) sf_guest(p, n);
}

static int sf_set(int set)
{
    unsigned k = (unsigned)set-SMP_NSETS;
    return k < SMP_USER_SLOTS ? (int)(SMP_NSETS+sf.map[k]) : set;
}

static void sf_remap_import(project_t *p, lk_bank_t *b)
{
    if (!sf.importing || ws.mode != WS_EDIT) return;
    for (unsigned k = 0; k < NTRK; ++k) {
        int16_t *v = p->t[k].p;
        v[P_LSET] = (int16_t)sf_set(v[P_LSET]);
        if (v[P_MODEL] == DM_SMPL) v[P_E4] = (int16_t)sf_set(v[P_E4]);
    }
    for (unsigned i = 0; i < b->count; ++i) {
        int set = sf_lock_set(p, b->key[i], b->val[i]);
        int mapped = sf_set(set);
        if (mapped != set) b->val[i] = (int8_t)mapped;
    }
}

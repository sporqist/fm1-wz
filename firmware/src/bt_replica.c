/* SPDX-License-Identifier: GPL-3.0-only */
/* Local-rendering headphone editions. The leader exports musical state; the follower
 * stages one checked object at a time and keeps its pre-session patch in RAM.
 * No object contains pointers, running voices, headset bonds or device settings. */
enum { RP_QUERY = 0xb0, RP_INFO, RP_GET, RP_DATA, RP_NOTE, RP_LAST = RP_NOTE };
enum { RP_GLOBAL = NTRK, RP_LOCKS, RP_SAMPLE, RP_PROJECT = RP_SAMPLE + SMP_USER_SLOTS, RP_BANK = RP_PROJECT + 4, RP_STAGE = RP_BANK + 4, RP_STAGE_LOCK, RP_PARTS };
enum { RP_BYTES = 8, RP_VERSION = 4 };   /* (4: rp_track_t.arp) */
enum { RP_WIDE = 0x80, RP_SPARSE = 0x40, RP_WIDE_BYTES = 11, RP_SPARSE_BYTES = 16 };
/* A legacy host ignores the offset in a QUERY. GET offsets stay unchanged. */
#define RP_WIDE_QUERY 0x31575052u
#if WZ_WIFI_SESSION
#include "wifi/wz_wifi.h"
/* A QUERY proposes a wider format. Only a matching INFO opts this part in.
 * An older Host ignores the magic and responds with its normal INFO. */
#define RP_BULK_QUERY 0x32575052u
#define RP_SCOPE_QUERY 0x31435357u /* WSC1 in the unused opening manifest */
enum { RP_SCOPE = 0x20 };
enum { RP_BULK_FORMAT = 3, RP_PART_MASK = 0x1f, RP_PACKED = 0x20, RP_EXPAND = 2048 };
_Static_assert((int)RP_DATA == (int)WZ_REPLICA_REPLY && RP_PARTS <= (int)RP_PART_MASK, "bulk header");

static unsigned rp_bulk_size(unsigned part, unsigned at, unsigned left)
{
    /* A single service turn can commit at most one sample flash page. */
    unsigned n = left < WZ_FILE_BYTES ? left : WZ_FILE_BYTES;
    unsigned page = 256u - (at & 255u);
    return part >= RP_SAMPLE && part < RP_PROJECT && n > page ? page : n;
}

/* One presence mask and up to eight nonzero bytes per group. Zero masks
 * carry a run of 1..256 empty groups. Keep samples raw and never walk
 * more than 2 KiB per service pass, even on an empty lock bank. */
static __attribute__((noinline)) void rp_bulk_send(uint8_t *header, unsigned part, unsigned at,
                                                   const uint8_t *src, unsigned left)
{
    unsigned raw = rp_bulk_size(part, at, left);
    if ((part < RP_SAMPLE || part >= RP_PROJECT) && left > WZ_FILE_BYTES) {
        uint8_t packed[WZ_FILE_BYTES];
        unsigned len = 2, used = 0, run = 0;
        while (used < left && used < RP_EXPAND && len + 9 <= WZ_FILE_BYTES) {
            unsigned mask = 0, pos = len++;
            for (unsigned i = 0; i < 8 && used < left; ++i, ++used) {
                if (!src[used]) continue;
                mask |= 1u << i;
                packed[len++] = src[used];
            }
            if (!mask && run) {
                ++packed[run];
                --len;
            } else {
                packed[pos] = (uint8_t)mask;
                run = mask ? 0 : len;
                if (!mask) packed[len++] = 0;
            }
        }
        if (used > raw) {
            header[1] |= RP_PACKED;
            packed[0] = (uint8_t)used;
            packed[1] = (uint8_t)(used >> 8);
            wz_wifi_file_send(header, packed, len);
            return;
        }
    }
    wz_wifi_file_send(header, src, raw);
}

static unsigned rp_bulk_unpack(const uint8_t *p, unsigned n, uint8_t *dst, unsigned left)
{
    if (n < 3 || n > WZ_FILE_BYTES) return 0;
    unsigned count = p[0] | (unsigned)p[1] << 8, i = 2, used = 0;
    if (count <= WZ_FILE_BYTES || count > RP_EXPAND || count > left) return 0;
    while (used < count) {
        if (i >= n) return 0;
        unsigned mask = p[i++];
        if (!mask) {
            if (i >= n) return 0;
            unsigned zeros = 8u * (1u + p[i++]);
            if (zeros > count - used + 7u) return 0;
            if (zeros > count - used) zeros = count - used;
            memset(dst + used, 0, zeros);
            used += zeros;
            continue;
        }
        for (unsigned bit = 0; bit < 8 && used < count; ++bit, ++used, mask >>= 1) {
            if ((mask & 1) && i >= n) return 0;
            dst[used] = mask & 1 ? p[i++] : 0;
        }
        if (mask) return 0;
    }
    return i == n ? count : 0;
}
#endif
typedef struct {
    int16_t p[P_COUNT];
    step_t step[NSTEP];
    uint32_t arp;                                     /* (track_t.arp: the arpeggiator's settings) */
} rp_track_t;
typedef struct { int16_t g[G_COUNT]; uint8_t solo, fill; chain_config_t arrangement; } rp_global_t;
/* RP_PARTS itself is a transient, checked position object. It never enters
 * a project, the manifest or the per-part hash array. Both ends use WZ26. */
typedef struct {
    uint32_t beats, rem, at;
    uint16_t b24, cue24;
    uint8_t run, row, left, bpm;
    __typeof__(gclk) clock;
    __typeof__(grids) grid;
    struct { uint32_t pos, count, rng; uint8_t idx, rem, parity, mic, early; } track[NTRK];
    /* A running song binds timing and models at PLAY. The working slot
     * can subsequently change while its steps remain referenced in place. */
    struct { int16_t timing[NTRK][4]; uint8_t model[NTRK]; } src[4];
} rp_position_t;
typedef union {
    rp_position_t position;
    cue_stage_t stage;
    project_t project;
    rp_track_t track;
    rp_global_t global;
    lk_bank_t locks;
    struct { smp_user_hdr_t header; uint8_t page[256]; } sample;
} rp_object_t;
#if WZ_WIFI_SESSION
static rp_object_t rp_buf __attribute__((section(".pool.replica")));
#else
static rp_object_t rp_buf __attribute__((section(".bss.replica")));
#endif
static struct {
    uint32_t cookie, hash, length, offset, sent, heard, sample_gen;
    uint8_t part, fetching, valid, ready, blocked, dest, song_start;
    uint32_t peer_seen, manifest, cue_serial, cue_scheduled, cue_armed;
    uint8_t cue_kind, cue_loaded;
#if WZ_WIFI_SESSION
    volatile uint32_t changed; /* published by the audio interrupt, consumed by the survey */
#endif
    volatile uint8_t edited_while_receiving;
    volatile uint8_t want_start, release_start, resume, warming;
} replica;

static void session_event(unsigned action, unsigned track, unsigned id, uint32_t value, int record);
#include "bt_live.c"

static unsigned rp_size(unsigned part)
{
    if (part == RP_PARTS) return sizeof(rp_position_t);
    if (part < NTRK) return sizeof(rp_track_t);
    if (part == RP_STAGE) return sizeof(cue_stage_t);
    if (part >= RP_PROJECT && part < RP_BANK) return sizeof(project_t);
    return part == RP_GLOBAL ? sizeof(rp_global_t) : sizeof(lk_bank_t);
}

static int rp_musical_global(unsigned id)
{
    return id == G_BPM || id == G_SWING || (id >= G_DTIME && id <= G_CDEPTH) ||
           (id >= G_GMODE && id < G_COUNT);
}

static void rp_read_track(unsigned k, rp_track_t *out)
{
    for (unsigned i = 0; i < P_COUNT; ++i)
        out->p[i] = motion_rest(k, i);
    if (chain.running)
        for (unsigned j = 0; j < 4; ++j) out->p[CHAIN_TIMING[j]] = chain.keep[k][j];
    out->arp = trk[k].arp;
    if (session_steps_on) {
        memcpy(out->step, session_steps[k], sizeof out->step);
        return;
    }
    memcpy(out->step, trk[k].step, sizeof out->step);
}

static void rp_read_global(rp_global_t *out)
{
    memset(out, 0, sizeof *out);
    for (unsigned i = 0; i < G_COUNT; ++i)
        if (rp_musical_global(i)) out->g[i] = song.g[i];
    out->solo = song.solo;
    out->fill = fill_on;
    out->arrangement = chain.cfg;
}

static struct {
    rp_track_t track[NTRK];
    rp_global_t global;
    uint32_t hash[RP_PARTS], serial;
    uint32_t known, checked_gen[SMP_USER_SLOTS];
    uint8_t checked_slots;
    uint16_t pre[NTRK];
    uint8_t cache[4], touched;
    uint8_t pre_ed[NTRK], saved, chain_armed, personal_slot, personal_dirty, replaced_loaded;
} rp_home __attribute__((section(".pool")));

static void rp_set_track(unsigned k, const rp_track_t *in)
{
    track_t *t = &trk[k];
    unsigned model = (unsigned)clamp(in->p[P_MODEL], 0, NMODELS - 1);
    if (model != (unsigned)t->p[P_MODEL]) drum_cut(t);
    t->arp = in->arp;
    if (song.lfo_in) lfo_restore_track(t);
    for (unsigned i = 0; i < P_COUNT; ++i) {
        const param_desc_t *d = i >= P_E0 && i <= P_E7 ? model_edit(&DMODELS[model], i - P_E0) : &TP[i];
        int16_t v = (int16_t)knob_in(d, in->p[i]);
        if (v == motion_rest(k, i)) continue;
        t->p[i] = v;
        if (mo.base_ok & (1u << k)) mo.base[k][i] = v;
    }
    proj_steps_to(t->step, in->step);
}

static void rp_set_global(const rp_global_t *in)
{
    for (unsigned i = 0; i < G_COUNT; ++i)
        if (rp_musical_global(i)) song.g[i] = g_loaded(i, in->g[i]);
    song.solo = in->solo;
    fill_on = in->fill != 0;
    if (!chain.running && chain_valid(&in->arrangement)) chain.cfg = in->arrangement;
}

static void replica_mode(unsigned mode)
{
    session_steps_on = 0;
    session_quiet = mode == WS_EDIT;
    if (rp_home.saved && mode != WS_EDIT) {
        fm1_irq_off();
        seq_stop();
        for (unsigned k = 0; k < NTRK; ++k) {
            drum_cut(&trk[k]);
            rp_set_track(k, &rp_home.track[k]);
            trk[k].pre = rp_home.pre[k];
            trk[k].pre_ed = rp_home.pre_ed[k];
        }
        rp_set_global(&rp_home.global);
        mo.b = session_memory.guest_locks;
        motion_forget();
        chain.armed = rp_home.chain_armed;
        for (unsigned k = 0; k < SMP_USER_SLOTS; ++k) sample_map[k] = (uint8_t)k;
        ++smp_user_gen;
        rp_home.saved = 0;
        fm1_irq_on();
        for (unsigned k = 0; k < 4; ++k)
            if (rp_home.touched & (1u << k)) proj_fetch(k);
        if (rp_home.replaced_loaded) {
            unsigned bit = 1u << (rp_home.personal_slot - 1u);
            proj_dirty |= (uint8_t)bit;  /* the prior personal mix still lives in the working copy */
            var_dirty |= (uint8_t)bit;
        }
    }
    live_reset(0);
    memset(&replica, 0, sizeof replica);
    if (mode != WS_EDIT) return;
    int32_t personal = proj_loaded();
    rp_home.personal_slot = (uint8_t)(personal + 1);
    rp_home.personal_dirty = 0;
    for (unsigned slot = 0; slot < 4; ++slot)
        if (slot_dirty(slot) || (personal == (int32_t)slot && (live_globals_edited() || var_cur)))
            rp_home.personal_dirty |= (uint8_t)(1u << slot);
    rp_home.replaced_loaded = 0;
    fm1_irq_off();
    seq_stop();
    for (unsigned k = 0; k < NTRK; ++k) {
        rp_read_track(k, &rp_home.track[k]);
        rp_home.pre[k] = trk[k].pre;
        rp_home.pre_ed[k] = trk[k].pre_ed;
        drum_cut(&trk[k]);
    }
    rp_read_global(&rp_home.global);
    session_memory.guest_locks = mo.b;
    rp_home.chain_armed = chain.armed;
    chain.armed = 0;
    rp_home.saved = 1;
    fm1_irq_on();
    rp_home.known = 0;
    memset(rp_home.cache, 0xff, sizeof rp_home.cache);
    rp_home.touched = 0;
    rp_home.checked_slots = 0;
    replica.cookie = fm1_ticks() + ++rp_home.serial;
    if (!replica.cookie) replica.cookie = ++rp_home.serial;
    live_reset(replica.cookie);
    replica.part = RP_SAMPLE; /* validate assets before starting the instruments */
    replica.sent = fm1_ms - 100u;
}

static const char *ws_local_label(void)
{
    if (replica.blocked == 2) return "SAVE LOCAL SLOT EDITS";
    if (replica.blocked == 3) return "SAMPLE CHECK FAILED";
    if (replica.blocked) return "NEED FREE SAMPLE SLOT";
    if (replica.ready && !bt_fml.off_ok) return "SYNCING CLOCK";
    if (replica.warming || (replica.ready && bt_fml.l_playing && !song.playing)) return "NEXT BAR";
    return replica.ready ? "LOCAL MIX" : "SYNCING";
}

static void rp_next(void)
{
    if (replica.part == RP_PARTS) {
        replica.part = RP_SAMPLE;
        replica.offset = replica.fetching = 0;
        ++replica.cookie;
        return;
    }
    rp_home.hash[replica.part] = replica.hash;
    rp_home.known |= 1u << replica.part;
    if (replica.part == RP_STAGE) replica.cue_loaded |= 1;
    if (replica.part == RP_STAGE_LOCK) replica.cue_loaded |= 2;
    ++replica.cookie;
    replica.part = (replica.part + 1u) % RP_PARTS;
    if (!replica.ready) replica.ready = rp_home.known == (1u << RP_PARTS) - 1u;
#if WZ_WIFI_SESSION
    if (rp_home.known == (1u << RP_PARTS) - 1u && replica.cue_loaded == 3)
#else
    if (replica.ready && replica.cue_loaded == 3)
#endif
        replica.manifest = proj_hash(rp_home.hash, sizeof rp_home.hash) ^ replica.cue_serial;
    /* A fast Wi-Fi transfer can complete before the final clock probe.
     * Reserve the position request now instead of missing a whole survey. */
    int clock_ready = bt_fml.off_ok;
#if WZ_WIFI_SESSION
    clock_ready |= replica.valid == RP_BULK_FORMAT;
#endif
    if (replica.part == RP_SAMPLE && replica.ready && clock_ready && bt_fml.l_playing &&
        !song.playing && !bt_fml.l_fresh && !replica.cue_serial)
        replica.part = RP_PARTS;
    replica.fetching = replica.blocked = 0;
    replica.offset = 0;
    /* Once ready, leave room for clocks, live edits and transport between
     * background manifest reads. Initial transfer still runs at link speed. */
    replica.sent = fm1_ms - (replica.ready ? 92u : 100u);
}

static void rp_join_frame(void)
{
    if (replica.resume) return; /* the audio IRQ owns rp_buf until it consumes the snapshot */
    if (replica.part == RP_PARTS && (!bt_fml.l_playing || song.playing || fm1_ms - replica.peer_seen > 2000u))
        rp_next();
#if WZ_WIFI_SESSION
    /* A cached A is no longer evidence of local state after hearing B.
     * In particular the return B -> A may lose every live publication. */
    if (replica.changed) {
        fm1_irq_off();
        rp_home.known &= ~replica.changed;
        replica.changed = 0;
        fm1_irq_on();
        replica.manifest = 0;
    }
    /* Only foreground code advances a cookie. A scheduled edit may have
     * overtaken either the initial query or the subsequent transfer. */
    if (replica.valid == RP_BULK_FORMAT && replica.edited_while_receiving) {
        replica.edited_while_receiving = replica.fetching = 0;
        replica.offset = 0;
        ++replica.cookie;
        replica.sent = fm1_ms - 100u;
    }
    if (replica.part == RP_PARTS && !bt_fml.off_ok) return;
#endif
    if (replica.peer_seen && fm1_ms - replica.peer_seen > 4500u) {
        ws_mode(WS_OFF);
        return;
    }
    if (replica.fetching && fm1_ms - replica.heard >= 1800u) {
        replica.fetching = 0;
        replica.offset = 0;
        ++replica.cookie;
    }
    unsigned retry = 100u;
    uint32_t query = RP_WIDE_QUERY;
#if WZ_WIFI_SESSION
    if (replica.valid != 1) query = RP_BULK_QUERY;
    if (replica.valid != 1 && (replica.fetching || !replica.ready || replica.part == RP_PARTS)) retry = 24u;
#endif
    if (ws.mode != WS_EDIT || fm1_ms - replica.sent < (replica.blocked ? 1000u : retry)) return;
    uint8_t q[20] = {replica.fetching ? RP_GET : RP_QUERY, replica.part};
    fml_wr32(q + 2, replica.cookie);
    fml_wr32(q + 6, replica.fetching ? replica.offset : query);
    q[10] = RP_VERSION;
    fml_wr32(q+11, live.epoch);
    q[15] = replica.ready && bt_fml.off_ok;
    fml_wr32(q+16, replica.manifest);
#if WZ_WIFI_SESSION
    if (query == RP_BULK_QUERY && !replica.fetching && replica.cookie == live.epoch)
        fml_wr32(q+16, RP_SCOPE_QUERY);
    else if (live.scope) fml_wr32(q+16, replica.manifest ^ live_key());
#endif
    if (ble_fml_send(q, sizeof q)) replica.sent = fm1_ms;
}
static void rp_host_frame(void)
{
#if WZ_WIFI_SESSION
    live_settle();
#endif
    static uint32_t last;
    if (live.overflow) {
        live.overflow = 0;
        ui_message("SESSION LINK BUSY");
    }
    if (!live.active || fm1_ms-live.heard > 1500u || !song.playing) {
        session_steps_on = 0;
        return;
    }
    if (!session_steps_on) {
        fm1_irq_off();
        session_steps_copy();
        session_steps_on = 1;
        fm1_irq_on();
    }
    if (fm1_ms-last < 4u || chain.running || live.count >= LIVE_COUNT-2) return;
    last = fm1_ms;
    for (unsigned k = 0; k < NTRK; ++k) {
        if (!memcmp(session_steps[k], trk[k].step, sizeof session_steps[k])) continue;
        for (unsigned j = 0; j < NSTEP; ++j) {
            uint32_t next, current;
            memcpy(&next, &trk[k].step[j], sizeof next);
            memcpy(&current, &session_steps[k][j], sizeof current);
            if (next == current) continue;
            fm1_irq_off();
            if ((uint32_t)session_pending(LIVE_STEP, k, j, current) != next && !live.pending && live.count < LIVE_COUNT-2)
                session_enqueue(LIVE_STEP, k, j, 0, next);
            fm1_irq_on();
        }
    }
}

static uint32_t rp_sample_length(unsigned k)
{
    if (!usr_nz[k]) return 0;
    const smp_user_hdr_t *h = (const smp_user_hdr_t *)(const void *)smp_user_xip(k);
    return h->data_len <= smp_user_size(k) - SMP_USER_DATA ? SMP_USER_DATA + h->data_len : 0;
}

/* The bank's header covers sample layout, names, rates and its data CRC. */
static uint32_t rp_sample_hash(unsigned k)
{
    return rp_sample_length(k) ? proj_hash(smp_user_xip(k), sizeof(smp_user_hdr_t)) : 0;
}

#include "sample_store.h"
#if FELUCCA_OTA
static int replica_editor_busy(void);
#else
#define replica_editor_busy() 0
#endif
static int rp_sample_writable(unsigned k)
{
    return flash_ok && !usr_nz[k] && !transport_busy() && !chain_busy() && !replica_editor_busy() &&
           !(k == 1 && var_blocked) && !(k == 2 && lk_blocked);
}

static void rp_map(unsigned logical, unsigned physical)
{
    if (sample_map[logical] != physical) {
        fm1_irq_off();
        sample_map[logical] = (uint8_t)physical;
        ++smp_user_gen;
        fm1_irq_on();
    }
}

static int rp_find_sample(unsigned logical)
{
    if (!replica.length && !replica.hash) {
        rp_map(logical, SMP_USER_SLOTS);
        return 1;
    }
    for (unsigned k = 0; k < SMP_USER_SLOTS; ++k)
        if (replica.length == rp_sample_length(k) && replica.hash == rp_sample_hash(k)) {
            if (!(rp_home.checked_slots & (1u << k)) || rp_home.checked_gen[k] != smp_user_gen) {
                const smp_user_hdr_t *h = (const smp_user_hdr_t *)(const void *)smp_user_xip(k);
                if (st_crc32(smp_user_xip(k)+SMP_USER_DATA, h->data_len) != h->crc) continue;
                rp_home.checked_slots |= (uint8_t)(1u << k);
                rp_home.checked_gen[k] = smp_user_gen;
            }
            rp_map(logical, k);
            return 1;
        }
    return 0;
}

/* Header last, exactly as with a USB sample upload. Until commit an interrupted
 * import is an empty slot. Never replace the player's existing sample set. */
static int rp_sample_piece(unsigned k, const uint8_t *src, unsigned count)
{
    uint32_t pos = replica.offset, total = replica.length, base = eds_base(k);
    smp_user_hdr_t *h = &rp_buf.sample.header;
    uint8_t *page = rp_buf.sample.page;
    if (!rp_sample_writable(k)) return 0;
    for (unsigned i = 0; i < count; ++i, ++pos) {
        uint8_t value = src ? src[i] : 0;
        if (pos < sizeof *h) ((uint8_t *)h)[pos] = value;
        if (pos + 1 == SMP_USER_DATA) {
            if (proj_hash(h, sizeof *h) != replica.hash ||
                !eds_hdr_ok(h, k, total-SMP_USER_DATA, h->crc) || eds_erase(k, base)) return 0;
        }
        if (pos < SMP_USER_DATA) continue;
        page[pos & 255u] = value;
        if ((pos & 255u) == 255u || pos + 1 == total) {
            unsigned off = pos & ~255u, n = pos + 1 - off;
            if (n < 80) memset(page+n, 0xff, 80-n);
            if (((off & 4095u) == 0xf00u && eds_record(page)) ||
                (!(off & 4095u) && eds_erase(k, base+off)) || eds_prog(k, base+off, page, n) ||
                memcmp(smp_user_xip(k)+off, page, n)) return 0;
        }
    }
    if (pos == total) {
        if (st_crc32(smp_user_xip(k)+SMP_USER_DATA, h->data_len) != h->crc ||
            eds_prog(k, base + 4, (uint8_t *)h + 4, sizeof *h - 4) || eds_prog(k, base, h, 4)) return 0;
        eds_rescan(k);
        return usr_nz[k] != 0;
    }
    return 1;
}

/* Song rows supply steps and automation to the current kit. A cued project
 * supplies a new kit as well. Test only sources that can select this bank. */
static int rp_patch_value(unsigned k, const int16_t *patch, unsigned id)
{
    return patch ? patch[id] : motion_rest(k, id);
}

static int rp_track_uses_set(unsigned k, unsigned set, const int16_t *patch,
                             const lk_bank_t *bank, int row_model)
{
    int model = rp_patch_value(k, patch, P_MODEL);
    int layer = rp_patch_value(k, patch, P_LSET) == (int)set;
    if (layer && rp_patch_value(k, patch, P_LLEVEL) > 0) return 1;
    if (!layer && model != DM_SMPL) return 0;
    int dist = (int)set - rp_patch_value(k, patch, P_E4);
    if (dist < 0) dist = -dist;
    unsigned depth[LS_N] = {0};
    unsigned routes = 0;
    if (model == DM_SMPL) {
        if (!dist) return 1;
        for (unsigned s = 0; s < LS_N; ++s) {
            if (rp_patch_value(k, patch, LS_ID[s][LS_DEST]) != 5) continue; /* EDIT 5 = SET */
            routes |= 1u << s;
            int v = rp_patch_value(k, patch, LS_ID[s][LS_DEPTH]);
            depth[s] = (unsigned)(v < 0 ? -v : v);
        }
    }
    if (bank->count && bank->count <= LK_MAX) {
        for (unsigned i = lk_seek(bank, k, 0); i < bank->count && bank->key[i] >> 13 == k; ++i) {
            /* A step edit, variation or motion toggle can wake a dormant
             * selector while playing, when bank writes are no longer safe. */
            unsigned id = bank->key[i] & 127u;
            int value = bank->val[i];
            if (layer && id == P_LLEVEL && value > 0) return 1;
            if (model != DM_SMPL) continue;
            if (id == P_E4 && (row_model < 0 || row_model == model)) {
                int d = (int)set - clamp(value, 0, SMP_NALL - 1);
                if (d < 0) d = -d;
                if (d < dist) dist = d;
            } else if (routes) {
                unsigned magnitude = (unsigned)(value < 0 ? -value : value);
                for (unsigned s = 0; s < LS_N; ++s)
                    if (id == LS_ID[s][LS_DEPTH] && depth[s] < magnitude)
                        depth[s] = magnitude > 64 ? 64 : magnitude;
            }
        }
    }
    unsigned reach = 0;
    for (unsigned s = 0; s < LS_N; ++s)
        reach += ((32767u * depth[s] / 64u) * (SMP_NALL - 1u)) / 32767u;
    return model == DM_SMPL && (unsigned)dist <= reach;
}

static int rp_uses_sample(unsigned slot)
{
    unsigned set = SMP_NSETS + slot, rows = 0;
    for (unsigned k = 0; k < NTRK; ++k)
        if (rp_track_uses_set(k, set, 0, &mo.b, -1)) return 1;
    for (unsigned i = 0; i < chain.cfg.count; ++i) rows |= 1u << chain.cfg.row[i].slot;
    for (unsigned s = 0; s < 4; ++s) {
        if (!(rows & (1u << s)) || proj_slot[s].magic != PROJ_MAGIC || !lk_slot[s].count) continue;
        for (unsigned k = 0; k < NTRK; ++k) {
            const proj_trk_t *row = &proj_slot[s].t[k];
            if (rp_track_uses_set(k, set, 0, &lk_slot[s], row->p[P_MODEL])) return 1;
        }
    }
    if (cue.q_slot && cue.stg == STG_SLOT) {
        cue_stage_t *g = cue_stg();
        for (unsigned k = 0; k < NTRK; ++k)
            if (rp_track_uses_set(k, set, g->p[k], &lk_slot[cue.stg_slot & 3], -1)) return 1;
    }
    return 0;
}

static void rp_prepare(unsigned part)
{
    if (part >= RP_SAMPLE && part < RP_PROJECT) {
        unsigned slot = part - RP_SAMPLE;
        replica.sample_gen = smp_user_gen;
        replica.length = usr_nz[slot] && rp_uses_sample(slot) ? rp_sample_length(slot) : 0;
        replica.hash = replica.length ? rp_sample_hash(slot) : 0;
    } else if (part >= RP_STAGE) {
        replica.length = replica.hash = 0;
        if (song.playing && (cue.q_slot || cue.q_var) && cue.stg) {
            fm1_irq_off();
            if (part == RP_STAGE && cue.stg != STG_COPY) {
                cue_stage_t *g = cue_stg();
                memset(&rp_buf.stage, 0, sizeof rp_buf.stage);
                memcpy(rp_buf.stage.st, g->st, sizeof g->st);
                if (cue.stg == STG_SLOT) memcpy(rp_buf.stage.p, g->p, sizeof g->p);
                else memcpy(rp_buf.stage.tm, g->tm, sizeof g->tm);
                replica.length = sizeof rp_buf.stage;
            } else if (part == RP_STAGE_LOCK && cue.stg == STG_SLOT) {
                rp_buf.locks = lk_slot[cue.stg_slot & 3u];
                lk_seal(&rp_buf.locks, 0);
                replica.length = sizeof rp_buf.locks;
            }
            fm1_irq_on();
            if (replica.length) replica.hash = proj_hash(&rp_buf, replica.length);
        }
    } else if (part >= RP_PROJECT) {
        unsigned slot = (part - RP_PROJECT) % 4;
        int used = 0;
        for (unsigned row = 0; row < chain.cfg.count; ++row)
            used |= chain.cfg.row[row].slot == slot;
        replica.length = replica.hash = 0;
        if (used && proj_ok(&proj_slot[slot])) {
            fm1_irq_off();
            if (part < RP_BANK) rp_buf.project = proj_slot[slot];
            else rp_buf.locks = lk_slot[slot];
            fm1_irq_on();
            if (part >= RP_BANK && !lk_valid(&rp_buf.locks, slot)) {
                memset(&rp_buf.locks, 0, sizeof rp_buf.locks);
                lk_seal(&rp_buf.locks, slot);
            }
            replica.length = rp_size(part);
            replica.hash = proj_hash(&rp_buf, replica.length);
        }
    } else {
        fm1_irq_off();
        if (part < NTRK) rp_read_track(part, &rp_buf.track);
        else if (part == RP_GLOBAL) rp_read_global(&rp_buf.global);
        else rp_buf.locks = mo.b;
        fm1_irq_on();
        if (part == RP_LOCKS) lk_seal(&rp_buf.locks, 0);
        replica.length = rp_size(part);
        replica.hash = proj_hash(&rp_buf, replica.length);
    }
}

/* Recheck every section when PLAY is requested. A cached reply from before an
 * edit cannot start a second synth with a partly transferred patch. */
static uint32_t rp_manifest(void)
{
    uint32_t hash[RP_PARTS];
    for (unsigned part = 0; part < RP_PARTS; ++part) {
        rp_prepare(part);
        hash[part] = replica.hash;
    }
    replica.valid = 0;
    uint32_t serial = song.playing && (cue.q_slot || cue.q_var) ? session_cue_stamp : 0;
    return proj_hash(hash, sizeof hash) ^ serial;
}
static int rp_song_arm(void)
{
    unsigned used = 0;
    if (!chain.cfg.count || !chain_valid(&chain.cfg)) return 0;
    for (unsigned i = 0; i < chain.cfg.count; ++i) {
        unsigned logical = chain.cfg.row[i].slot;
        if (rp_home.cache[logical] >= 4 || !rp_home.hash[RP_PROJECT+logical] || !rp_home.hash[RP_BANK+logical])
            return 0;
        used |= 1u << logical;
    }
    chain_bind(used, rp_home.cache);
    chain.armed = 1;
    return 1;
}

/* Take one block-consistent snapshot. The ordinary replica protocol handles
 * retries, out-of-order fragments, the checksum and a fresh request cookie. */
static void rp_capture_position(void)
{
    rp_position_t *s = &rp_buf.position;
    memset(s, 0, sizeof *s);
    fm1_irq_off();
    s->at = bt_fml_heard + CTL * FML_TPS;
    s->beats = bt_fml.beats;
    s->rem = bt_fml.rem;
    s->run = bt_fml.run;
    s->bpm = song.g[G_BPM];
    s->clock = gclk;
    s->grid = grids;
    s->cue24 = cue.b24;
    if (chain.running) {
        s->row = chain.row;
        s->left = chain.left;
        s->b24 = chain.b24;
        for (unsigned i = 0; i < 4; ++i) {
            memcpy(s->src[i].timing, chain.src[i].timing, sizeof s->src[i].timing);
            memcpy(s->src[i].model, chain.src[i].model, sizeof s->src[i].model);
        }
    }
    for (unsigned k = 0; k < NTRK; ++k) {
        track_t *t = &trk[k];
        s->track[k] = (__typeof__(s->track[k])){t->seq_pos, t->seq_cnt, t->rng,
            t->seq_idx, t->seq_rem, t->seq_par, t->mic, t->mic_idx};
    }
    fm1_irq_on();
    replica.length = sizeof *s;
    replica.hash = proj_hash(s, sizeof *s);
}

static void rp_resume_position(void)
{
    const rp_position_t *s = &rp_buf.position;
    if ((uint32_t)(bt_fml_heard + (uint32_t)bt_fml.off - s->at) > 3000u * FML_MS ||
        !bt_fml.l_playing || song.playing || s->run != bt_fml.l_run || s->bpm != song.g[G_BPM] ||
        s->grid.step >= 32 || s->clock.pos >= 65536 || s->rem >= beat_samples()) return;
    for (unsigned k = 0; k < NTRK; ++k)
        if (s->track[k].idx >= NSTEP || s->track[k].pos > 2000000u) return;
    if (s->left && (s->row >= chain.cfg.count || s->left > chain.cfg.row[s->row].repeat || !rp_song_arm())) return;
    if (s->left)
        for (unsigned i = 0; i < 4; ++i)
            for (unsigned k = 0; k < NTRK; ++k) {
                chain.src[i].model[k] = (uint8_t)knob_in(&TP[P_MODEL], s->src[i].model[k]);
                for (unsigned j = 0; j < 4; ++j)
                    chain.src[i].timing[k][j] = (int16_t)knob_in(&TP[CHAIN_TIMING[j]], s->src[i].timing[k][j]);
            }
    seq_start();
    if (s->left) {
        chain.row = s->row;
        chain.b24 = s->b24;
        chain_apply(0);
        chain.left = s->left;
    }
    cue.b24 = s->cue24;
    gclk = s->clock;
    grids = s->grid;
    for (unsigned k = 0; k < NTRK; ++k) {
        track_t *t = &trk[k];
        t->seq_pos = s->track[k].pos;
        t->seq_cnt = s->track[k].count;
        t->rng = s->track[k].rng;
        t->seq_idx = s->track[k].idx;
        t->seq_rem = s->track[k].rem;
        t->seq_par = s->track[k].parity;
        t->mic = s->track[k].mic;
        t->mic_idx = s->track[k].early;
    }
    bt_fml.beats = s->beats;
    bt_fml.rem = s->rem;
    bt_fml.run = s->run;
    bt_fml.pending = 0;
    bt_fml.render_end = s->at - (uint32_t)bt_fml.off;
    bt_fml.catchup = 2;
    bt_fml.playing = replica.warming = 1;
}

static unsigned rp_sparse_read(const uint8_t *p, unsigned n, uint8_t *dst)
{
    unsigned count = p[9], mask = p[10] | (unsigned)p[11] << 8, at = 12;
    if (count <= RP_WIDE_BYTES || count > RP_SPARSE_BYTES || mask >> count) return 0;
    for (unsigned i = 0; i < count; ++i) {
        if (mask & (1u << i)) {
            if (at == n) return 0;
            dst[i] = p[at++];
        } else dst[i] = 0;
    }
    return at == n ? count : 0;
}

/* The top two bits of the third offset byte flag compact data. Compact
 * replies echo a 22-bit offset, enough for every replica object. A literal
 * reply derives its count from the packet length. Sparse replies carry a
 * 16-bit mask followed by just the nonzero bytes. */
static unsigned rp_wide_write(uint8_t *out, const uint8_t *src, unsigned limit)
{
    unsigned mask = 0, at = 12, count = 0;
    while (count < limit && count < RP_SPARSE_BYTES) {
        if (src[count]) {
            if (at == 20) break;
            mask |= 1u << count;
            out[at++] = src[count];
        }
        ++count;
    }
    out[8] |= RP_WIDE;
    if (count > RP_WIDE_BYTES) {
        out[8] |= RP_SPARSE;
        out[9] = (uint8_t)count;
        out[10] = (uint8_t)mask;
        out[11] = (uint8_t)(mask >> 8);
        return at;
    }
    count = limit < RP_WIDE_BYTES ? limit : RP_WIDE_BYTES;
    memcpy(out+9, src, count);
    return 9 + count;
}

static void rp_join_rx(const uint8_t *p, unsigned n, unsigned part, uint32_t cookie)
{
    if (ws.mode != WS_EDIT || part != replica.part || cookie != replica.cookie) return;
    if (p[0] == RP_INFO && n == 20 && p[14] == RP_VERSION && !replica.fetching) {
        unsigned kind = p[19];
#if WZ_WIFI_SESSION
        if (live.scope && (!(kind & RP_SCOPE) || !(kind & WZ_BULK))) return;
        if (!live.scope && (kind & RP_SCOPE)) {
            if (!(kind & WZ_BULK) || cookie != live.epoch) return;
            live_boundary(1);
        }
        replica.valid = kind & WZ_BULK ? RP_BULK_FORMAT : 1;
        kind &= ~(WZ_BULK | RP_SCOPE);
#endif
        replica.peer_seen = fm1_ms;
        uint32_t serial = fml_rd32(p+15);
        if (serial != replica.cue_serial || kind != replica.cue_kind) {
            replica.cue_serial = serial;
            replica.cue_kind = (uint8_t)kind;
            replica.cue_loaded = 0;
            replica.cue_armed = 0;
            cue.q_slot = cue.q_var = cue.now = 0;
            rp_home.known &= ~((1u << RP_STAGE) | (1u << RP_STAGE_LOCK));
        }
        replica.hash = fml_rd32(p + 6);
        replica.length = fml_rd32(p + 10);
        if (part >= RP_SAMPLE && part < RP_PROJECT) {
            unsigned k = part - RP_SAMPLE;
            if (rp_find_sample(k)) {
                rp_next();
                return;
            }
            rp_home.known &= ~(1u << part);
            replica.dest = SMP_USER_SLOTS;
            for (unsigned i = 0; i < SMP_USER_SLOTS; ++i) {
                unsigned physical = (k + i) % SMP_USER_SLOTS;
                if (replica.length > SMP_USER_DATA && replica.length <= smp_user_size(physical) &&
                    rp_sample_writable(physical)) {
                    replica.dest = (uint8_t)physical;
                    break;
                }
            }
            if (replica.dest == SMP_USER_SLOTS) {
                replica.blocked = 1;
                replica.ready = 0;
                return;
            }
            replica.blocked = 0;
            replica.ready = 0;
        } else if (part >= RP_PROJECT && !replica.hash && !replica.length) {
            rp_next();
            return;
        } else if (replica.length != rp_size(part)) return;
        if (part != RP_PARTS && (part < RP_SAMPLE || part >= RP_PROJECT) && (rp_home.known & (1u << part)) && rp_home.hash[part] == replica.hash) {
            rp_next();
            return;
        }
        replica.offset = 0;
#if WZ_WIFI_SESSION
        if (replica.valid != RP_BULK_FORMAT)
#endif
            replica.edited_while_receiving = 0;
        replica.heard = fm1_ms;
        replica.fetching = 1;
        replica.sent = fm1_ms - 100u;
    } else if (p[0] == RP_DATA && replica.fetching) {
        uint8_t unpacked[RP_SPARSE_BYTES];
        unsigned count;
        const uint8_t *src = 0;
#if WZ_WIFI_SESSION
        if (replica.valid == RP_BULK_FORMAT) {
            if (!(p[1] & WZ_BULK) || n < 9 || n > 8 + WZ_FILE_BYTES) return;
            unsigned at = p[6] | (unsigned)p[7] << 8 | (unsigned)(p[1] & 0x40) << 10;
            if (at != replica.offset) return;
            unsigned left = replica.length - at;
            if (p[1] & RP_PACKED) {
                if (part >= RP_SAMPLE && part < RP_PROJECT) return;
                count = rp_bulk_unpack(p + 8, n - 8, (uint8_t *)&rp_buf + at, left);
            } else {
                src = p + 8;
                count = n - 8;
                if (count != rp_bulk_size(part, at, left)) return;
            }
        } else if (p[1] & WZ_BULK) return;
        else
#endif
        if (n < 10 || n > 20) return;
        else if (p[8] & RP_WIDE) {
            unsigned at = p[6] | (unsigned)p[7] << 8 | (unsigned)(p[8] & 0x3f) << 16;
            if (at != replica.offset) return;
            if (p[8] & RP_SPARSE) {
                if (n < 12) return;
                count = rp_sparse_read(p, n, unpacked);
                src = unpacked;
            } else {
                count = n - 9;
                src = p+9;
            }
        } else {
            if (n < 12 || fml_rd32(p+6) != replica.offset) return;
            count = p[10];
            if (count <= RP_BYTES && n == 12 + count && p[11] == 1) src = p+12;
            else if (n != 12 || p[11]) return;
        }
        if (!count || count > replica.length - replica.offset) return;
        replica.peer_seen = replica.heard = fm1_ms;
        if (part >= RP_SAMPLE && part < RP_PROJECT) {
            if (!rp_sample_piece(replica.dest, src, count)) {
                replica.blocked = 3;
                ++replica.cookie;
                replica.fetching = replica.ready = 0;
                replica.offset = 0;
                return;
            }
        }
#if WZ_WIFI_SESSION
        else if (!(p[1] & RP_PACKED))
#else
        else
#endif
        {
            uint8_t *dst = (uint8_t *)&rp_buf + replica.offset;
            if (src) memcpy(dst, src, count);
            else memset(dst, 0, count);
        }
        replica.offset += count;
        replica.sent = fm1_ms - 100u;
        if (replica.offset != replica.length) return;
        if (part >= RP_SAMPLE && part < RP_PROJECT) {
            rp_map(part - RP_SAMPLE, replica.dest);
            rp_next();
            return;
        }
        if (replica.edited_while_receiving || proj_hash(&rp_buf, replica.length) != replica.hash || (part == RP_LOCKS && !lk_valid(&rp_buf.locks, 0))) {
            replica.offset = replica.fetching = 0;
            ++replica.cookie;
            return;
        }
        if (part == RP_PARTS) {
            rp_next();
            replica.resume = 1;
            return;
        }
        if (part == RP_STAGE) {
            cue_stage_t *g = cue_stg();
            for (unsigned k = 0; k < NTRK; ++k) {
                proj_steps_to(g->st[k], rp_buf.stage.st[k]);
                if ((replica.cue_kind & 7) == STG_SLOT) {
                    unsigned model = clamp(rp_buf.stage.p[k][P_MODEL], 0, NMODELS-1);
                    for (unsigned j = 0; j < P_COUNT; ++j) {
                        const param_desc_t *d = j >= P_E0 && j <= P_E7 ? model_edit(&DMODELS[model], j - P_E0) : &TP[j];
                        g->p[k][j] = (int16_t)knob_in(d, rp_buf.stage.p[k][j]);
                    }
                } else {
                    for (unsigned j = 0; j < 4; ++j)
                        g->tm[k][j] = (int16_t)knob_in(&TP[CHAIN_TIMING[j]], rp_buf.stage.tm[k][j]);
                }
            }
            rp_next();
            return;
        }
        if (part == RP_STAGE_LOCK) {
            if (!lk_valid(&rp_buf.locks, 0)) { replica.fetching = replica.offset = 0; return; }
            /* Old-format conversion scratch is idle while the transport runs. */
            _Static_assert(sizeof proj_old >= sizeof rp_buf.locks, "cue lock storage");
            memcpy(&proj_old, &rp_buf.locks, sizeof rp_buf.locks);
            rp_next();
            return;
        }
        if (part >= RP_PROJECT) {
            unsigned logical = (part - RP_PROJECT) % 4;
            if ((part < RP_BANK && !proj_ok(&rp_buf.project)) ||
                (part >= RP_BANK && !lk_valid(&rp_buf.locks, logical))) {
                replica.fetching = replica.offset = 0;
                return;
            }
            unsigned physical = rp_home.cache[logical];
            if (physical >= 4) {
                for (unsigned i = 0; i < 4; ++i) {
                    physical = (logical + i) % 4;
                    if (flash_ok && !((proj_dirty | lk_dirty | rp_home.touched) & (1u << physical))) break;
                    physical = 4;
                }
                if (physical >= 4) {
                    replica.blocked = 2;
                    replica.fetching = replica.ready = replica.offset = 0;
                    return;
                }
                rp_home.cache[logical] = (uint8_t)physical;
                rp_home.touched |= (uint8_t)(1u << physical);
            }
            fm1_irq_off();
            if (part < RP_BANK) proj_slot[physical] = rp_buf.project;
            else lk_slot[physical] = rp_buf.locks;
            fm1_irq_on();
            rp_next();
            return;
        }
        fm1_irq_off();
#if WZ_WIFI_SESSION
        /* Recheck after the hash pass, inside the installation guard. */
        if (replica.valid == RP_BULK_FORMAT && replica.edited_while_receiving) {
            fm1_irq_on();
            return;
        }
        /* A step or song row this guest wrote is still unanswered: keep it, survey the part again. */
        if (we_holds_part(part)) {
            replica.changed |= 1u << part;
            fm1_irq_on();
            rp_next();
            return;
        }
#endif
        if (part < NTRK) rp_set_track(part, &rp_buf.track);
        else if (part == RP_GLOBAL) rp_set_global(&rp_buf.global);
        else {
            motion_end();
            mo.b = rp_buf.locks;
            motion_forget();
            if (song.playing) motion_begin();
        }
        fm1_irq_on();
        rp_next();
    }
}

static void rp_host_rx(const uint8_t *p, unsigned n, unsigned part, uint32_t cookie)
{
    if (ws.mode != WS_SHARE || n != 20 || !cookie || p[10] != RP_VERSION || !fml_rd32(p+11)) return;
#if WZ_WIFI_SESSION
    uint32_t epoch = fml_rd32(p+11);
    if (epoch != live.epoch && (epoch == live_retired[0] || epoch == live_retired[1] ||
        p[0] != RP_QUERY || part != RP_SAMPLE || cookie != epoch || p[15])) return;
    if (epoch == live.epoch && live.scope && p[0] == RP_QUERY &&
        fml_rd32(p+6) != RP_BULK_QUERY) return;
    /* An old or reordered GET must never change the live edit epoch. */
    if (p[0] != RP_QUERY && (p[0] != RP_GET || cookie != replica.cookie || replica.part != part ||
                            !replica.valid || fml_rd32(p+11) != live.epoch)) return;
    if (p[0] == RP_QUERY && live.epoch == fml_rd32(p+11) && replica.cookie &&
        (int32_t)(cookie - replica.cookie) < 0) return;
#endif
    if (fml_rd32(p+11) != live.epoch) live_reset(fml_rd32(p+11));
#if WZ_WIFI_SESSION
    if (!live.scope && p[0] == RP_QUERY && cookie == epoch && part == RP_SAMPLE &&
        fml_rd32(p+6) == RP_BULK_QUERY && fml_rd32(p+16) == RP_SCOPE_QUERY) live_boundary(1);
#endif
    live.heard = fm1_ms;
    live.active = p[15] == 1;
    uint32_t manifest = fml_rd32(p+16);
#if WZ_WIFI_SESSION
    if (live.scope) manifest ^= live_key();
#endif
    int prepare_cue = song.playing && (cue.q_var || cue.q_slot) && session_cue_stamp &&
                      replica.cue_scheduled != session_cue_stamp;
    if ((replica.want_start || prepare_cue) && live.active && p[0] == RP_QUERY && fm1_ms - replica.sent >= 70u) {
        replica.sent = fm1_ms;
        if (rp_manifest() == manifest) {
            if (replica.want_start) replica.release_start = 1;
            if (prepare_cue) {
                fm1_irq_off();
                if (!live.pending && live.count < LIVE_COUNT && session_enqueue(LIVE_CUE, 0, cue.now, 0, session_cue_stamp) > 0)
                    replica.cue_scheduled = session_cue_stamp;
                fm1_irq_on();
            }
        }
    }
    uint8_t out[20] = {RP_INFO, (uint8_t)part};
    fml_wr32(out+2, cookie);
    if (p[0] == RP_QUERY) {
        replica.part = (uint8_t)part;
        replica.cookie = cookie;
        replica.valid = fml_rd32(p+6) == RP_WIDE_QUERY ? 2 : 1;
        if (part == RP_PARTS) {
            if (song.playing && !bt_fml.pending && !cue.q_slot && !cue.q_var &&
                rp_manifest() == manifest) {
                rp_capture_position();
                replica.valid = 2;
            } else replica.hash = replica.length = 0;
        } else rp_prepare(part);
        fml_wr32(out+6, replica.hash);
        fml_wr32(out+10, replica.length);
        out[14] = RP_VERSION;
        uint32_t serial = song.playing && (cue.q_slot || cue.q_var) ? session_cue_stamp : 0;
        fml_wr32(out+15, serial);
        out[19] = serial ? cue.stg | (cue.now ? 8 : 0) | (cue.q_slot ? 16 : 0) : 0;
#if WZ_WIFI_SESSION
        if (fml_rd32(p+6) == RP_BULK_QUERY) {
            replica.valid = RP_BULK_FORMAT;
            out[19] |= WZ_BULK;
            if (live.scope) out[19] |= RP_SCOPE;
        }
#endif
        ble_fml_send(out, sizeof out);
    } else if (p[0] == RP_GET && replica.valid && cookie == replica.cookie && replica.part == part) {
        unsigned at = fml_rd32(p+6);
        if (at >= replica.length) return;
        if ((part >= RP_SAMPLE && part < RP_PROJECT) && smp_user_gen != replica.sample_gen) return;
        const uint8_t *src = ((part >= RP_SAMPLE && part < RP_PROJECT) ? smp_user_xip(part-RP_SAMPLE) : (const uint8_t *)&rp_buf) + at;
        unsigned limit = replica.length - at, zeros = 0;
#if WZ_WIFI_SESSION
        if (replica.valid == RP_BULK_FORMAT) {
            /* Marker, high offset bit for the 80 KiB sample slot, packing flag and part. */
            if (at >= 1u << 17) return;
            out[0] = RP_DATA;
            out[1] |= WZ_BULK | (at >> 16 << 6);
            out[6] = (uint8_t)at;
            out[7] = (uint8_t)(at >> 8);
            rp_bulk_send(out, part, at, src, limit);
            return;
        }
#endif
        while (zeros < 255 && zeros < limit && !src[zeros]) ++zeros;
        out[0] = RP_DATA;
        fml_wr32(out+6, at);
        if (zeros >= RP_BYTES) {
            out[10] = (uint8_t)zeros;
            ble_fml_send(out, 12);
        } else if (replica.valid == 2 && at < (1u << 22)) {
            unsigned len = rp_wide_write(out, src, limit);
            ble_fml_send(out, len);
        } else {
            unsigned count = limit < RP_BYTES ? limit : RP_BYTES;
            out[10] = (uint8_t)count;
            out[11] = 1;
            memcpy(out+12, src, count);
            ble_fml_send(out, 12+count);
        }
    }
}

static void replica_rx(const uint8_t *p, unsigned n)
{
    if (n && p[0] == RP_NOTE) {
        live_receive(p, n);
        return;
    }
    if (n < 6 || !ws_live()) return;
    unsigned part = p[1];
#if WZ_WIFI_SESSION
    if (p[0] == RP_DATA && (part & WZ_BULK)) part &= RP_PART_MASK;
#endif
    if (part > RP_PARTS) return;
    uint32_t cookie = fml_rd32(p + 2);
    if (ws.mode == WS_EDIT) rp_join_rx(p, n, part, cookie);
    else if (ws.mode == WS_SHARE) rp_host_rx(p, n, part, cookie);
}


static int session_control(unsigned action, unsigned track, unsigned id, int value, unsigned record)
{
#if WZ_WIFI_SESSION
    if (ws.mode == WS_EDIT && !ws.guarded) return we_control(action, track, id, value, record);   /* (bt_edit.c) */
#endif
    /* A guarded menu write already checked the requesting panel's role. */
    if (!ws.guarded && action != LIVE_GLOBAL && action != LIVE_FILL && !ws_owned(track, 0)) return 1;
    if (ws.mode != WS_SHARE) return 0;
#if WZ_WIFI_SESSION
    if (!ws.guarded) live_settle();
#endif
    int mirror = !song.playing;
    if (action == LIVE_GLOBAL && !rp_musical_global(id)) return 0;
    if (!ws.guarded) fm1_irq_off();
    int result = 0;
#if WZ_WIFI_SESSION
    if (live.stopping) {
        ++ws.rejected;
        result = -1;
    } else
#endif
    if (!ws.guarded && (action == LIVE_KNOB || action == LIVE_LOCK) &&
        !session_asset_ok(track, id, action == LIVE_LOCK ? (int8_t)value : value)) {
        result = -1;
    } else if (live.active && fm1_ms - live.heard <= 1500u &&
               (!mirror || action == LIVE_KNOB || action == LIVE_STEP)) {
        int queued = session_enqueue(action, track, id, mirror ? 0 : record, (uint32_t)(int32_t)value);
        if (!mirror) result = queued;
    }
    if (!ws.guarded) fm1_irq_on();
    return result;
}

static int session_value(unsigned action, unsigned track, unsigned id, int value)
{
#if WZ_WIFI_SESSION
    if (ws.mode == WS_EDIT) return we_value(action, track, id, 0, value);   /* (the guest's edit until its echo) */
#endif
    if (!live.active) return value;
    if (!ws.guarded) fm1_irq_off();
    int result = (int32_t)session_pending(action, track, id, (uint32_t)value);
    if (!ws.guarded) fm1_irq_on();
    return result;
}

static int session_cue_wait(void)
{
    if (ws.mode == WS_EDIT) return !replica.cue_serial || replica.cue_armed != replica.cue_serial;
    return ws.mode == WS_SHARE && live.active && replica.cue_armed != session_cue_stamp;
}

static int session_cue_apply(void)
{
    if (ws.mode != WS_EDIT || !replica.cue_armed) return 0;
#if WZ_WIFI_SESSION
    replica.changed |= ((1u << NTRK) - 1u) | (1u << RP_LOCKS);
#endif
    cue_stage_t *g = cue_stg();
    unsigned kind = replica.cue_kind & 7;
    for (unsigned k = 0; k < NTRK && kind != STG_COPY; ++k) {
        track_t *t = &trk[k];
        if (song.lfo_in) lfo_restore_track(t);
        if (kind == STG_SLOT) {
            lock_release(k);
            motion_restore(k);
            drum_cut(t);
            int16_t mute = t->p[P_MUTE];
            memcpy(t->p, g->p[k], sizeof t->p);
            t->p[P_MUTE] = mute;
            t->model = (uint8_t)t->p[P_MODEL];
            t->key_nt = 0;
        } else {
            for (unsigned j = 0; j < 4; ++j) t->p[CHAIN_TIMING[j]] = g->tm[k][j];
        }
        memcpy(t->step, g->st[k], sizeof t->step);
    }
    if (kind == STG_SLOT) {
        memcpy(&mo.b, &proj_old, sizeof mo.b);
        motion_forget();
        motion_begin();
        cue.done = CUE_SW_SLOT;
    }
    replica.cue_armed = 0;
    return 1;
}

static void session_event(unsigned action, unsigned track, unsigned id, uint32_t value, int record)
{
#if WZ_WIFI_SESSION
    if (we_heard(action, track, id, value)) return;   /* (bt_edit.c: this guest's newer step is on its way) */
    if (ws.mode == WS_EDIT) {
        if (action == LIVE_STEP || action == LIVE_KNOB || action == LIVE_SOUND)
            replica.changed |= 1u << track;
        if (action == LIVE_GLOBAL || action == LIVE_FILL || action == LIVE_SOLO)
            replica.changed |= 1u << RP_GLOBAL;
        if (action == LIVE_MOTION || action == LIVE_LOCK || action == LIVE_UNLOCK || record)
            replica.changed |= 1u << RP_LOCKS;
    }
    if (action == LIVE_SOUND) {
        if (ws.mode == WS_EDIT && replica.part == track) replica.edited_while_receiving = 1;
        wz_sound_play(track, value);
        return;
    }
    /* An INFO already in flight can describe the state before this
     * scheduled edit. Retire that query too, not only an active GET. */
    if (ws.mode == WS_EDIT && replica.valid == RP_BULK_FORMAT &&
        ((replica.part == track && (action == LIVE_STEP || action == LIVE_KNOB)) ||
         (replica.part == RP_GLOBAL && (action == LIVE_GLOBAL || action == LIVE_FILL || action == LIVE_SOLO)) ||
         (replica.part == RP_LOCKS && (action == LIVE_MOTION || action == LIVE_LOCK || action == LIVE_UNLOCK ||
                                       record)))) {
        replica.edited_while_receiving = 1;
    }
    if (action == LIVE_UNLOCK) {                      /* (bt_edit.c: a guest's lock clear) */
        uint32_t ids[MO_W] = {0};
        if (id < P_NPARAM) ids[id >> 5] = 1u << (id & 31u);   /* (P_ACHORD: the arp's CHORD) */
        if (value < NSTEP) {
            lk_clear_step(&mo.b, track, value, id < P_NPARAM ? ids : 0);
        } else if (id < P_NPARAM) {
            for (unsigned s = 0; s < NSTEP; ++s) lk_clear_step(&mo.b, track, s, ids);
        } else {
            lock_release(track);
            lk_clear_track(&mo.b, track, LK_LOCK);
        }
        return;
    }
#endif
    if (ws.mode == WS_EDIT && replica.fetching && (replica.part < RP_SAMPLE || replica.part == RP_PARTS))
        replica.edited_while_receiving = 1;
    if (action == LIVE_STEP && id < NSTEP) {
        step_t step;
        memcpy(&step, &value, sizeof step);
        if (ws.mode == WS_EDIT) {
            step.nt = (int8_t)clamp(step.nt, NT_MIN, NT_MAX);
            step.micro = (int8_t)clamp(step.micro, -MICRO_MAX, MICRO_MAX);
            trk[track].step[id] = step;
            if (ws.track == track && ws.bank == id / 16 && !ws.pending && !ws.menu.cursor.section)
                ws.sent = fm1_ms - 150u;
        } else if (session_steps_on) {
            session_steps[track][id] = step;
        }
    } else if (action == LIVE_KNOB && id >= P_AMODE && id < P_NPARAM) {
        arp_set(&trk[track], id, (int32_t)value);     /* (the arp's settings: seq.c, bt_arp.c) */
    } else if (action == LIVE_KNOB && id < P_COUNT) {
        track_t *t = &trk[track];
        int v = knob_in(track_desc(t, id), (int32_t)value);
        if (id == P_MODEL) {
            if (v != t->p[P_MODEL] && (v != DM_ACID || acid_tracks(t) < ACID_MAXTRK)) {
                drum_set_model(t, (uint32_t)v);
                motion_rebase(track);
            }
            return;
        }
        if (id == P_RMODEL && reson_refused(t, t->p[id], v)) return;
        if (preset_marks(t, id)) preset_touch(t);
        *motion_slot(t, id) = (int16_t)v;
        t->p[id] = (int16_t)v;
        smp_set_moved(t, id);
        if (id == P_MUTE && v) panic_req |= (uint8_t)(1u << track);
        if (record && motion_param(id)) {
            unsigned len = clamp(t->p[P_SLEN], 1, NSTEP), step = t->seq_idx % len;
            if (t->seq_pos >= 0x7fffffffu) step = 0;
            else if (t->seq_pos > step_samples(t, div_period(t->p[P_SDIV], t->seq_rem), t->seq_cnt)/2)
                step = (step + 1) % len;
            if (mo.base_ok & (1u << track)) motion_mark(track, id);
            motion_add(track, step, id, v);
        } else if (mo.base_ok & (1u << track)) mo.base[track][id] = (int16_t)v;
        if (lock_held(track, id)) mo.under[track][id] = (int16_t)v;
    } else if (action == LIVE_GLOBAL && id < G_COUNT && rp_musical_global(id)) {
        song.g[id] = g_loaded(id, (int32_t)value);
    } else if (action == LIVE_LOCK && (value >> 8) < NSTEP && lock_param(id)) {
        if (lk_put(&mo.b, lk_key(track, value >> 8, id), (int8_t)value, 1) < 0) mo.lfull = 1;
    } else if (action == LIVE_MOTION) {
        if (value == 1) mo.b.on |= (uint8_t)(1u << track);
        else {
            motion_restore(track);
            if (value == 2) {
                lk_clear_track(&mo.b, track, LK_MOTION);
                mo.full = 0;
            }
            mo.b.on &= (uint8_t)~(1u << track);
        }
    } else if (action == LIVE_FILL) {
        fill_on = value != 0;
    } else if (action == LIVE_BAR_MUTE) {
        song.mute_q ^= (uint8_t)(1u << track);
    } else if (action == LIVE_SOLO) {
        uint8_t before = song.solo, bit = (uint8_t)(1u << track);
        if (value == 2) song.solo ^= bit;
        else if (value) song.solo |= bit;
        else song.solo &= (uint8_t)~bit;
        panic_req |= song.solo ? (uint8_t)((before ? before : 255u) & ~song.solo) : 0;
    } else if (action == LIVE_PERF && id < 27) {
        if (value) perf_key_down(id);
        else perf_press(perf_key(id), 0);
    } else if (action == LIVE_CUE) {
        if (ws.mode == WS_EDIT) {
            if (!value || value != replica.cue_serial || replica.cue_loaded != 3) return;
            cue.q_slot = !!(replica.cue_kind & 16);
            cue.q_var = !cue.q_slot;
            cue.now = id != 0;
        } else if (value != session_cue_stamp || (!cue.q_slot && !cue.q_var)) return;
        replica.cue_armed = value;
    }
}

/* SPDX-License-Identifier: GPL-3.0-only */
/* Authoritative shared project serialization and safe local destinations.
 * Include after bt_replica.c. The transfer owns RP's scratch during import. */
enum { SS_UNSLOTTED = 4 };
#if FELUCCA_FLASH
static int sf_recovery_deps(const project_t *p, const lk_bank_t *locks, uint32_t *hash);
static void sf_remap_import(project_t *p, lk_bank_t *locks);
static struct {
    uint16_t size[SR_PARTS], got[SR_PARTS];
    uint8_t active, slot, park;
} ss_import __attribute__((section(".pool")));
static uint8_t ss_source = 0xff;

static int ss_export_begin(void)
{
    int32_t slot = proj_loaded();
    if (ws.mode == WS_EDIT || !flash_ok || transport_busy() || chain_busy() || var_blocked || lk_blocked ||
        cue.q_slot || cue.q_var || ss_import.active) return 0;
    /* A named slot can also be a song row in the playback manifest.
     * Checkpointing the mix must never replace that row or make the
     * follower download it again just as PLAY is being scheduled. */
    if (replica.want_start || replica.release_start || session_steps_on) return 0;
    project_t *p = &proj_old.vf;
    lk_bank_t *locks = &session_memory.guest_locks;
    memset(p, 0, sizeof *p);
    fm1_irq_off();
    int full = slot >= 0 && var_pack_live((unsigned)slot);
    if (!full) proj_image_bank(p, locks, 1);
    fm1_irq_on();
    if (full) return 0;
    ss_source = slot < 0 ? SS_UNSLOTTED : (uint8_t)slot;
    if (slot < 0) p->rsv[2] = SS_UNSLOTTED;
    else proj_var_link(p, &var_buf[var_play]);
    lk_seal(locks, slot < 0 ? 0 : (unsigned)slot);
    p->lk_n = locks->count;
    p->lk_link = proj_link(locks);
    p->sum = proj_sum(p);
    return 1;
}

static const uint8_t *ss_export_part(unsigned part, unsigned *size)
{
    *size = 0;
    if (ss_source > SS_UNSLOTTED) return 0;
    if (part == SR_PROJECT) { *size = sizeof(project_t); return (const uint8_t *)&proj_old.vf; }
    if (part == SR_LOCKS) { *size = sizeof(lk_bank_t); return (const uint8_t *)&session_memory.guest_locks; }
    if (part == SR_VARS) {
        *size = proj_old.vf.var_len;
        return *size ? (const uint8_t *)&var_buf[var_play] : 0;
    }
    return 0;
}

static void ss_export_end(void) { ss_source = 0xff; }

static uint32_t ss_slot_stamp(unsigned slot)
{
    st_hdr_t h;
    if (slot >= 4u || !flash_ok || st_current(OBJ_PROJECT0 + slot, &h) < 0) return 0;
    uint32_t stamp = h.crc ^ (h.seq * 0x9E3779B1u);
    return stamp ? stamp : 1;
}

static int ss_dst_ready(unsigned slot, unsigned vars)
{
    if (!flash_ok || slot >= 4u || transport_busy() || chain_busy() || var_blocked || lk_blocked ||
        cue.q_slot || cue.q_var || ui.confirm || UI_RESTORING()) return 0;
    if (ws.mode == WS_EDIT) {
        if (rp_home.personal_dirty & (1u << slot)) return 0;
    } else if (slot_dirty(slot) || (proj_loaded() == (int32_t)slot && (live_globals_edited() || var_cur))) return 0;
    unsigned parked = var_who[var_play ^ 1u];
    return !vars || !parked || !(var_dirty & (1u << (parked - 1u)));
}

static uint8_t *ss_import_part(unsigned part)
{
    if (part == SR_PROJECT) return (uint8_t *)&proj_old.vf;
    if (part == SR_LOCKS) return (uint8_t *)&rp_buf.locks;
    return (uint8_t *)&var_buf[ss_import.park];
}

static int ss_import_begin(unsigned slot, const unsigned sizes[SR_PARTS])
{
    if (!flash_ok || ss_import.active || ss_source <= 4u ||
        sizes[SR_PROJECT] != sizeof(project_t) || sizes[SR_LOCKS] != sizeof(lk_bank_t) ||
        (sizes[SR_VARS] && (sizes[SR_VARS] < 8u || sizes[SR_VARS] > VAR_BYTES)) ||
        (slot != 4u ? !ss_dst_ready(slot, sizes[SR_VARS]) : transport_busy() || chain_busy())) return 0;
    ss_import.slot = (uint8_t)slot;
    ss_import.park = var_play ^ 1u;
    unsigned parked = var_who[ss_import.park];
    if (sizes[SR_VARS] && parked && (var_dirty & (1u << (parked - 1u)))) return 0;
    if (sizes[SR_VARS]) var_who[ss_import.park] = 0; /* only clean, reloadable cache is borrowed */
    for (unsigned i = 0; i < SR_PARTS; ++i) {
        ss_import.size[i] = (uint16_t)sizes[i];
        ss_import.got[i] = 0;
    }
    ss_import.active = 1;
    return 1;
}

static int ss_import_write(unsigned part, unsigned off, const uint8_t *data, unsigned len)
{
    if (!ss_import.active || part >= SR_PARTS || !len || off > ss_import.got[part] ||
        len > ss_import.size[part] - off) return 0;
    uint8_t *dst = ss_import_part(part) + off;
    if (off < ss_import.got[part])
        return len <= ss_import.got[part] - off && !memcmp(dst, data, len);
    if (dst != data) memcpy(dst, data, len);
    ss_import.got[part] = (uint16_t)(off + len);
    return 1;
}

static void ss_import_abort(void) { ss_import.active = 0; }

static int ss_validate(const project_t *p, const lk_bank_t *locks, const var_bank_t *vars, unsigned var_size)
{
    return proj_ok(p) && locks->slot < 4u && lk_valid(locks, locks->slot) && p->lk_n == locks->count &&
           p->lk_link == proj_link(locks) && p->var_len == var_size &&
           (!var_size || (var_valid(vars, locks->slot, var_size) && p->var_link == var_link_of(vars)));
}

static int ss_commit(unsigned slot, project_t *p, lk_bank_t *locks, var_bank_t *vars)
{
    unsigned from = p->rsv[2] == SS_UNSLOTTED ? SS_UNSLOTTED : locks->slot;
    if (p->song.count > sizeof p->song.row / sizeof p->song.row[0]) return 0;
    for (unsigned i = 0; i < p->song.count; ++i) {
        if (p->song.row[i].slot == from) p->song.row[i].slot = (uint8_t)slot;
        else if (p->song.row[i].slot == slot) {
            /* An unslotted kit can already have a song row pointing at
             * its first, still-empty save slot. It becomes a self row. */
            if (from != SS_UNSLOTTED || ss_slot_stamp(slot)) return 0;
        }
    }
    lk_seal(locks, slot);
    p->lk_link = proj_link(locks);
    p->rsv[2] = 0;
    if (p->var_len) {
        vars->slot = (uint8_t)slot;
        p->var_link = var_link_of(vars);
    }
    p->sum = proj_sum(p);
    if ((p->var_len && var_write(slot, vars)) || st_save(OBJ_LOCKS0 + slot, locks, sizeof *locks) ||
        st_save(OBJ_PROJECT0 + slot, p, sizeof *p)) return 0;
    if (ws.mode == WS_EDIT) {
        rp_home.touched |= (uint8_t)(1u << slot); /* fetch durable data on leaving; keep replica caches now */
        rp_home.replaced_loaded |= rp_home.personal_slot == slot + 1u;
    } else if (proj_loaded() == (int32_t)slot) {
        proj_dirty |= (uint8_t)(1u << slot);           /* old working mix remains available until an explicit load */
        var_dirty |= (uint8_t)(1u << slot);
    } else {
        proj_fetch(slot);
    }
    return 1;
}

static int ss_import_commit(void)
{
    if (!ss_import.active || transport_busy() || chain_busy()) return 0;
    int valid = !memcmp(ss_import.size, ss_import.got, sizeof ss_import.size);
    project_t *p = &proj_old.vf;
    lk_bank_t *locks = &rp_buf.locks;
    var_bank_t *vars = &var_buf[ss_import.park];
    valid = valid && ss_validate(p, locks, vars, ss_import.size[SR_VARS]);
    ss_import.active = 0;
    if (!valid) return 0;
    if (ss_import.slot == 4u) {
        const uint8_t *data[SR_PARTS] = {(const uint8_t *)p, (const uint8_t *)locks, (const uint8_t *)vars};
        unsigned sizes[SR_PARTS] = {sizeof *p, sizeof *locks, p->var_len};
        uint32_t dependencies;
        return sf_recovery_deps(p, locks, &dependencies) && sr_checkpoint(data, sizes, dependencies);
    }
    if (ws.mode == WS_EDIT && ws_file_active()) sf_remap_import(p, locks);
    return ss_commit(ss_import.slot, p, locks, vars);
}

static int ss_local_save(unsigned slot)
{
    int loaded = proj_loaded();
    if (slot >= 4u || !flash_ok || transport_busy() || chain_busy() || var_blocked || lk_blocked ||
        cue.q_slot || cue.q_var || UI_RESTORING() || ss_import.active) return 0;
    if ((int)slot == loaded) {
        project_save_go(slot);
        return str_eq(ui.msg, "SAVED");
    }
    if (!ss_dst_ready(slot, 0) || !ss_export_begin()) return 0;
    unsigned sizes[SR_PARTS];
    const uint8_t *data[SR_PARTS];
    for (unsigned i = 0; i < SR_PARTS; ++i) data[i] = ss_export_part(i, &sizes[i]);
    ss_export_end();
    if (!ss_import_begin(slot, sizes)) return 0;
    for (unsigned i = 0; i < SR_PARTS; ++i)
        if (sizes[i] && !ss_import_write(i, 0, data[i], sizes[i])) { ss_import_abort(); return 0; }
    return ss_import_commit();
}

static uint32_t ss_recovery_stamp(void)
{
    sr_head_t h;
    if (!flash_ok || !sr_current(&h)) return 0;
    uint32_t stamp = proj_hash(h.crc, sizeof h.crc) ^ h.dependencies;
    return stamp ? stamp : 1;
}

static int ss_recovery_save(void)
{
    if (!ss_export_begin()) return 0;
    unsigned sizes[SR_PARTS];
    const uint8_t *data[SR_PARTS];
    for (unsigned i = 0; i < SR_PARTS; ++i) data[i] = ss_export_part(i, &sizes[i]);
    uint32_t dependencies;
    int ok = sf_recovery_deps((const project_t *)data[SR_PROJECT], (const lk_bank_t *)data[SR_LOCKS], &dependencies) &&
             sr_checkpoint(data, sizes, dependencies);
    ss_export_end();
    return ok;
}

static int ss_recovery_load(unsigned slot)
{
    sr_head_t h;
    if (slot >= 4u || !flash_ok || !sr_current(&h)) return 0;
    const project_t *project = (const project_t *)sr_body(SR_PROJECT, h.sector[SR_PROJECT]);
    const lk_bank_t *locks = (const lk_bank_t *)sr_body(SR_LOCKS, h.sector[SR_LOCKS]);
    uint32_t dependencies;
    if (!proj_ok(project) || !lk_valid(locks, locks->slot) || !sf_recovery_deps(project, locks, &dependencies) ||
        h.dependencies != dependencies) return 0;
    unsigned sizes[SR_PARTS];
    for (unsigned i = 0; i < SR_PARTS; ++i) sizes[i] = h.size[i];
    if (!ss_import_begin(slot, sizes)) return 0;
    for (unsigned i = 0; i < SR_PARTS; ++i) {
        if (!sizes[i]) continue;
        const uint8_t *body = sr_body(i, h.sector[i]);
        if (st_crc32(body, sizes[i]) != h.crc[i] || !ss_import_write(i, 0, body, sizes[i])) {
            ss_import_abort();
            return 0;
        }
    }
    return ss_import_commit();
}

enum { SS_KEY_WORDS = 5 };
static struct {
    uint32_t checked, retry, seen[SS_KEY_WORDS], saved[SS_KEY_WORDS];
    uint8_t initialized, stable, accepted;
#if WZ_WIFI_SESSION
    uint8_t pending, track, slot, variation, written;
    uint32_t last, stamp, digest;
#endif
} ss_stop __attribute__((section(".pool")));
#if WZ_WIFI_SESSION
/* The top bar's power-cut marker (ui.unsafe): ref is ss_edit_digest of the state a power cut restores, set where the
 * stopped checkpoint holds the live state (boot, a commit, a Resume, the checked key equal to the saved one). */
static struct { uint32_t ref, t; uint8_t have; } ss_safe __attribute__((section(".pool")));
#endif

static void ss_checkpoint_key(const uint8_t *data[SR_PARTS], const unsigned sizes[SR_PARTS], uint32_t key[SS_KEY_WORDS])
{
    const project_t *p = (const project_t *)data[SR_PROJECT];
    int16_t globals[G_NSTORED];
    memcpy(globals, p->g, sizeof globals);
    globals[G_CLOCK] = globals[G_SLOT] = globals[G_LOAD] = globals[G_SAVE] = 0;
    /* Role clock and UI cursors aren't edits. The actual journal still
     * retains the complete project bytes, including those fields. */
    key[0] = st_crc32((const uint8_t *)p + __builtin_offsetof(project_t, rsv),
                      __builtin_offsetof(project_t, sum) - __builtin_offsetof(project_t, rsv));
    key[1] = st_crc32(globals, sizeof globals);
    key[2] = st_crc32(data[SR_LOCKS], sizes[SR_LOCKS]);
    key[3] = sizes[SR_VARS] ? st_crc32(data[SR_VARS], sizes[SR_VARS]) : 0;
    key[4] = sizes[SR_VARS];
}

static void ss_checkpoint_parts(const uint8_t *data[SR_PARTS], unsigned sizes[SR_PARTS], uint32_t key[SS_KEY_WORDS])
{
    for (unsigned i = 0; i < SR_PARTS; ++i) data[i] = ss_export_part(i, &sizes[i]);
    ss_checkpoint_key(data, sizes, key);
}

#if WZ_WIFI_SESSION
#include "wz_resume.c"
static uint8_t pj_preview;
static uint32_t pj_startup;

/* Every 250 ms, any transport state: ui.unsafe = the working state differs from the last checkpoint and from the
 * loaded slot's flash image (an explicit SAVE, a LOAD): a power cut now would lose the difference. One digest (live_sum
 * over the knobs, steps, locks and song, the globals, the name, the variation link: a few KB hashed, no export, no
 * flash write); the slot test only when the digest differs. Where no checkpoint is ever taken (a guest, LINK clock,
 * a Resume waiting) the marker stays once something was edited, because that is true. */
static void ss_safe_poll(void)
{
    if (!ss_stop.initialized || safe_start) { ui.unsafe = 0; return; }
    if (fm1_ms - ss_safe.t < 250u) return;
    ss_safe.t = fm1_ms;
    unsigned unsafe = !ss_safe.have || ss_edit_digest() != ss_safe.ref;
    int ld = proj_loaded();
    if (unsafe && ld >= 0 && !slot_dirty((uint32_t)ld) && !live_globals_edited()) unsafe = 0;
    ui.unsafe = (uint8_t)unsafe;
}
#endif

/* Seed from the state restored by a cold boot, before the first input or
 * playback. Reloading an older named slot cannot replace a newer recovery. */
static void ss_recovery_boot(void)
{
    if (ss_stop.initialized || safe_start) return;
#if !WZ_WIFI_SESSION
    if (!ss_recovery_stamp()) { ss_stop.initialized = 1; return; }
#endif
    if (!ss_export_begin()) return;
    unsigned sizes[SR_PARTS];
    const uint8_t *data[SR_PARTS];
    ss_checkpoint_parts(data, sizes, ss_stop.saved);
    ss_stop.initialized = ss_stop.accepted = 1;
    ss_export_end();
#if WZ_WIFI_SESSION
    if (proj_loaded() < 0) pj_startup = ss_digest();
    ss_safe.ref = ss_edit_digest();
    ss_safe.have = 1;
    if (!ss_returning_guest()) ss_resume_probe();
#endif
}

static void ss_recovery_tick(void)
{
    if (!ss_stop.initialized) ss_recovery_boot();
#if WZ_WIFI_SESSION
    ss_safe_poll();
    if (pj_preview || !ss_stop.initialized || ss_stop.pending || ws.mode == WS_EDIT || ss_returning_guest() ||
        safe_start || bt_time_only() || song.g[G_CLOCK] == CLK_LINK ||
        (ss_stop.written && fm1_ms - ss_stop.last < 30000u) ||
#else
    unsigned remembered_host = bt_st.r.rsv[0] == 1u && bt_st.r.rsv[1] != BT_SESSION_NONE;
    if (safe_start || bt_time_only() || song.g[G_CLOCK] == CLK_LINK || (!remembered_host && !(ws.mode == WS_SHARE && live.active)) ||
#endif
        transport_busy() || chain_busy() || UI_RESTORING() || ui.confirm || ws_file_active() ||
        cue.q_slot || cue.q_var || ss_import.active || ss_source <= 4u) { ss_stop.stable = 0; return; }
    if (fm1_ms - ss_stop.checked < 700u) return;
    ss_stop.checked = fm1_ms;
#if WZ_WIFI_SESSION
    /* Cheap unlocked scan for a quiet panel. Always do both full checks
     * after a change and recheck periodically even on a hash collision. */
    uint32_t digest = ss_digest();
    if (ss_stop.stable && ss_stop.accepted && ss_stop.digest == digest &&
        !memcmp(ss_stop.seen, ss_stop.saved, sizeof ss_stop.saved) &&
        fm1_ms - ss_stop.retry < 30000u) return;
    ss_stop.digest = digest;
#endif
    if (!ss_export_begin()) return;
    unsigned sizes[SR_PARTS];
    const uint8_t *data[SR_PARTS];
    uint32_t key[SS_KEY_WORDS];
    ss_checkpoint_parts(data, sizes, key);
    int stable = ss_stop.stable && !memcmp(ss_stop.seen, key, sizeof key);
    if (!stable) ss_stop.retry = fm1_ms;
#if WZ_WIFI_SESSION
    else if (ss_stop.accepted && !memcmp(ss_stop.saved, key, sizeof key)) ss_stop.retry = fm1_ms;
#endif
    if (stable && fm1_ms - ss_stop.retry < 0x80000000u && (!ss_stop.accepted || memcmp(ss_stop.saved, key, sizeof key))) {
        uint32_t dependencies;
        if (sf_recovery_deps((const project_t *)data[SR_PROJECT], (const lk_bank_t *)data[SR_LOCKS], &dependencies) &&
#if WZ_WIFI_SESSION
            !transport_busy() && sr_checkpoint_at(data, sizes, dependencies, var_cur)) {
            ss_stop.last = fm1_ms;
            ss_stop.written = 1;
#else
            sr_checkpoint(data, sizes, dependencies)) {
#endif
            memcpy(ss_stop.saved, key, sizeof key);
            ss_stop.accepted = 1;
#if WZ_WIFI_SESSION
            ss_safe.ref = ss_edit_digest();
            ss_safe.have = 1;
            ui_safe_glow();                       /* the SAVE LED: committed, safe to power off */
#endif
        } else ss_stop.retry = fm1_ms + 10000u;
    }
#if WZ_WIFI_SESSION
    if (ss_stop.accepted && !memcmp(ss_stop.saved, key, sizeof key)) {   /* the checkpoint holds the live state */
        ss_safe.ref = ss_edit_digest();
        ss_safe.have = 1;
    }
#endif
    memcpy(ss_stop.seen, key, sizeof key);
    ss_stop.stable = 1;
    ss_export_end();
}
#else
static int ss_export_begin(void) { return 0; }
static const uint8_t *ss_export_part(unsigned part, unsigned *size) { (void)part; *size = 0; return 0; }
static void ss_export_end(void) {}
static int ss_import_begin(unsigned slot, const unsigned sizes[3]) { (void)slot; (void)sizes; return 0; }
static int ss_import_write(unsigned part, unsigned off, const uint8_t *data, unsigned len)
{ (void)part; (void)off; (void)data; (void)len; return 0; }
static void ss_import_abort(void) {}
static int ss_import_commit(void) { return 0; }
static uint32_t ss_slot_stamp(unsigned slot) { (void)slot; return 0; }
static int ss_local_save(unsigned slot) { (void)slot; return 0; }
static uint32_t ss_recovery_stamp(void) { return 0; }
static int ss_recovery_save(void) { return 0; }
static int ss_recovery_load(unsigned slot) { (void)slot; return 0; }
static void ss_recovery_boot(void) {}
static void ss_recovery_tick(void) {}
#if WZ_WIFI_SESSION
static int ss_resume_pending(void) { return 0; }
static unsigned ss_resume_slot(void) { return SS_UNSLOTTED; }
static unsigned ss_resume_track(void) { return 0; }
static unsigned ss_resume_variation(void) { return 0; }
static int ss_resume_choice(int recover) { return !recover; }
#endif
#endif

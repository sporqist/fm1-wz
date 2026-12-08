/* SPDX-License-Identifier: GPL-3.0-only */
/* WCR1 resume is a boot choice. Applying it changes only the stopped
 * working set. A named project's flash objects still require explicit SAVE. */
/* cursors 0: the globals the checkpoint key ignores (the slot, LOAD and SAVE cursors, the role clock) read as 0, so
 * moving a cursor is no edit (ss_edit_digest; ss_digest keeps them). */
static uint32_t ss_digest_of(unsigned cursors)
{
    const var_bank_t *b = &var_buf[var_play];
    int slot = proj_loaded();
    int16_t g[sizeof song.g / sizeof song.g[0]];
    memcpy(g, song.g, sizeof g);
    if (!cursors) g[G_SLOT] = g[G_LOAD] = g[G_SAVE] = g[G_CLOCK] = 0;
    uint32_t summary[] = {live_sum(), proj_hash(g, sizeof g), proj_hash(chain.name, NAME_LEN),
                          (unsigned)slot, slot < 0 ? 0 : proj_slot[slot].sum,
                          slot < 0 || b->used > VAR_CAP ? 0 : var_link_of(b)};
    return proj_hash(summary, sizeof summary);
}
static uint32_t ss_digest(void) { return ss_digest_of(1); }
static uint32_t ss_edit_digest(void) { return ss_digest_of(0); }

static int ss_returning_guest(void)
{
    /* A saved guest who chose solo startup must still be able to recover
     * personal work. Active joins remain protected by WS_EDIT / CLK_LINK. */
    return !wz_pref.manual && !wz_pref.left &&
           bt_st.r.rsv[0] == 2u && bt_st.r.rsv[1] != BT_SESSION_NONE;
}

static int ss_resume_pending(void) { return ss_stop.pending; }
static unsigned ss_resume_slot(void) { return ss_stop.slot; }
static unsigned ss_resume_track(void) { return ss_stop.track; }
static unsigned ss_resume_variation(void) { return ss_stop.variation; }

/* Recheck the complete payload even for a cached header. Dependencies
 * might have changed since the commit (user samples, patches, song rows). */
static int ss_resume_record(sr_head_t *h, const uint8_t *data[SR_PARTS], unsigned sizes[SR_PARTS])
{
    sr_head_t check;
    if (!flash_ok || !sr_current(h) || st_read(sr_base(SR_LOCKS, h->sector[SR_LOCKS]), &check, sizeof check) ||
        memcmp(&check, h, sizeof check)) return 0;
    for (unsigned i = 0; i < SR_PARTS; i++) {
        sizes[i] = h->size[i];
        data[i] = sizes[i] ? sr_body(i, h->sector[i]) : 0;
        if (sizes[i] && st_crc32(data[i], sizes[i]) != h->crc[i]) return 0;
    }
    const project_t *p = (const project_t *)data[SR_PROJECT];
    const lk_bank_t *locks = (const lk_bank_t *)data[SR_LOCKS];
    uint32_t deps;
    return ss_validate(p, locks, (const var_bank_t *)data[SR_VARS], sizes[SR_VARS]) &&
           sf_recovery_deps(p, locks, &deps) && deps == h->dependencies &&
           (p->rsv[2] != SS_UNSLOTTED || !p->var_len);
}

static void ss_resume_probe(void)
{
    sr_head_t h;
    const uint8_t *data[SR_PARTS];
    unsigned sizes[SR_PARTS];
    uint32_t key[SS_KEY_WORDS];
    if (!ss_resume_record(&h, data, sizes)) return;
    ss_checkpoint_key(data, sizes, key);
    if (!memcmp(key, ss_stop.saved, sizeof key)) return;
    const project_t *p = (const project_t *)data[SR_PROJECT];
    const lk_bank_t *locks = (const lk_bank_t *)data[SR_LOCKS];
    ss_stop.slot = p->rsv[2] == SS_UNSLOTTED ? SS_UNSLOTTED : locks->slot;
    ss_stop.track = p->sel < NTRK ? p->sel : 0;
    ss_stop.variation = p->var_len && h.reserved < VAR_N &&
                       (var_mask((const var_bank_t *)data[SR_VARS]) & (1u << h.reserved)) ? h.reserved : 0;
    ss_stop.stamp = h.hcrc;
    ss_stop.pending = 1;
}

static int ss_resume_choice(int recover)
{
    if (!recover) {
        ss_stop.pending = 0;
        return 1;
    }
    if (!ss_stop.pending || safe_start || ws.mode || ss_returning_guest() || ws_file_active() ||
        UI_RESTORING() || ss_source <= SS_UNSLOTTED || proj_dirty || var_dirty || !ss_export_begin()) return 0;
    const uint8_t *data[SR_PARTS];
    unsigned sizes[SR_PARTS];
    uint32_t key[SS_KEY_WORDS];
    ss_checkpoint_parts(data, sizes, key);
    ss_export_end();
    sr_head_t h;
    if (memcmp(key, ss_stop.saved, sizeof key) || !ss_resume_record(&h, data, sizes) ||
        h.hcrc != ss_stop.stamp || transport_busy()) return 0;
    /* Stage flash-backed records in existing export scratch. The audio
     * critical section below works only from RAM, as in proj_load. */
    project_t *p = &proj_old.vf;
    lk_bank_t *locks = &session_memory.guest_locks;
    memcpy(p, data[SR_PROJECT], sizeof *p);
    memcpy(locks, data[SR_LOCKS], sizeof *locks);
    unsigned s = ss_stop.slot, v = ss_stop.variation;
    unsigned park = var_play ^ 1u;
    var_bank_t *vars = &var_buf[park];
    var_who[park] = 0;
    if (p->var_len) memcpy(vars, data[SR_VARS], p->var_len);
    else var_empty(vars, locks->slot);
    ss_checkpoint_key(data, sizes, key);

    fm1_irq_off();
    if (transport_busy()) { fm1_irq_on(); return 0; }
    for (unsigned i = 0; i < G_COUNT; ++i)
        if (i != G_SLOT && i != G_LOAD && i != G_SAVE && i != G_CLOCK)
            song.g[i] = g_loaded(i, proj_g(p, i));
    proj_tracks_in(p, 0);
    mo.b = *locks;
    motion_forget();
    chain.cfg = p->song;
    proj_name_get(chain.name, p->name);
    song.sel = ss_stop.track;
    cue.q_slot = cue.q_var = cue.now = 0;
    var_who[var_play] = 0;
    var_play = (uint8_t)park;
    var_cur = (uint8_t)v;
    chain.from = 0;
    if (s < SS_UNSLOTTED) {
        /* Variations refer to the base image. Mark it unsaved so LOAD
         * offers discard, and RENAME cannot write the recovered mix. */
        proj_slot[s] = *p;
        lk_slot[s] = *locks;
        proj_dirty |= (uint8_t)(1u << s);
        var_dirty |= (uint8_t)(1u << s);
        var_who[park] = chain.from = (uint8_t)(s + 1u);
        song.g[G_SLOT] = (int16_t)(s + 1u);
        cue.last[s] = (uint8_t)v;
        if (v) {
            for (unsigned t = 0; t < NTRK; ++t) var_lp[t] = trk[t].step;
            (void)var_get(vars, v, var_lp, var_tm);
            for (unsigned t = 0; t < NTRK; ++t)
                for (unsigned j = 0; j < 4u; ++j)
                    trk[t].p[CHAIN_TIMING[j]] = var_tm[t][j];
        }
    }
    fm1_irq_on();
    live_sum0 = live_sum();
    ss_safe.ref = ss_edit_digest();                     /* (the installed image is the checkpoint) */
    ss_safe.have = 1;
    memcpy(ss_stop.saved, key, sizeof key);
    ss_stop.pending = ss_stop.stable = 0;
    if (ui.confirm == 5) ui.confirm = 0; /* failed last named load */
    ui.force = 1;
    return 1;
}

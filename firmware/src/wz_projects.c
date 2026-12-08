/* SPDX-License-Identifier: GPL-3.0-only */
/* Local project browser. Stored images are read through XIP, never through
 * the guest's RAM slot cache (which may currently contain the host's song). */
#define WZ_PROJECTS_INCLUDED 1
#ifndef WZ_PROJECT_HIT
#ifdef WZ_AUDITION_INCLUDED
#define WZ_PROJECT_HIT(p) wz_audition(p)
#define WZ_PROJECT_STOP() wz_audition_stop()
#else
#define WZ_PROJECT_HIT(p) 0
#define WZ_PROJECT_STOP() ((void)0)
#endif
#endif
enum { PJ_HEAR, PJ_LOAD, PJ_SAVE };
static struct {
    const project_t *record[5];
    const char *message;
    uint32_t next, digest, stamp;
    uint8_t used[5], muted[5], bad, sel, action, confirm, tick, hits[16];
} pj;

static void projects_close(void)
{
    if (pj_preview) WZ_PROJECT_STOP();
    pj_preview = pj.confirm = 0;
    ui.force = 1;
}

static int pj_busy(void)
{
    return transport_busy() || chain_busy() || cue.q_slot || cue.q_var || cue.out || cue.stg ||
           safe_start || !flash_ok || ws_file_active() || UI_RESTORING() || ss_import.active ||
           ss_source <= SS_UNSLOTTED || replica_editor_busy();
}

/* The same winning-header rule as st_current without consuming st_buf
 * (it is also queued cue storage). Secondary records must match the link. */
static const void *pj_read(unsigned slot, unsigned part, unsigned len, uint32_t link)
{
    unsigned seq = 0, length = 0;
    const void *found = 0;
    for (unsigned i = 0; i < 2; ++i) {
        st_hdr_t h;
        if (st_head(sr_object(part, slot), i, &h) || (found && !sr_newer(h.seq, seq))) continue;
        const uint8_t *b = VAR_XIP(sr_base(part, slot * 2 + i) + ST_PAYLOAD_OFF);
        if (st_crc32(b, h.len) != h.crc) continue;
        if (part != SR_PROJECT && (h.len != len || (proj_hash(b, len) | 1u) != link)) continue;
        seq = h.seq;
        length = h.len;
        found = b;
    }
    if (found && length != len) {
        pj.bad |= 1u << slot;
        return 0; /* Legacy conversion is left to the normal project loader. */
    }
    return found;
}

/* A compact audition outline. Count real gates rather than just the
 * presence of packed accents, motion or timing metadata. Include Grids. */
static unsigned pj_generator(const project_t *p, unsigned src, unsigned i)
{
    if (!src || src > 3) return 0;
    unsigned c = src - 1, fill = grids_byte(p->g[G_GFILL1 + c]);
    if (!p->g[G_GMODE])
        return grids_level(i, c, grids_byte(p->g[G_GX]), grids_byte(p->g[G_GY])) > 255u - fill;
    unsigned n = clamp(p->g[G_GLEN1 + c], 1, 32), hits = ((fill >> 3) * n + 15u) / 31u;
    unsigned idx = (n - 1u) * (n + 2u) / 2u + hits;
    unsigned phase = (GRIDS_PHASE[idx >> 1] >> ((idx & 1u) * 4)) & 15u;
    return (i * hits + phase) % n < hits;
}

static void pj_scan(unsigned s, int preview)
{
    const project_t *p;
    const var_bank_t *vars = 0;
    const lk_bank_t *locks = 0;
    pj.used[s] = pj.muted[s] = 0;
    pj.bad &= ~(1u << s);
    if (s == 4) {
        sr_head_t h;
        p = 0;
        if (sr_current(&h)) {
            p = (const project_t *)sr_body(SR_PROJECT, h.sector[SR_PROJECT]);
            locks = (const lk_bank_t *)sr_body(SR_LOCKS, h.sector[SR_LOCKS]);
            if (h.size[SR_VARS]) vars = (const var_bank_t *)sr_body(SR_VARS, h.sector[SR_VARS]);
        }
    } else {
        p = pj_read(s, SR_PROJECT, sizeof *p, 0);
        if (p && p->var_len) vars = pj_read(s, SR_VARS, p->var_len, p->var_link);
        if (p && p->lk_n) locks = pj_read(s, SR_LOCKS, sizeof *locks, p->lk_link);
    }
    pj.record[s] = p;
    if (!p) return;
    if (!proj_ok(p) || (p->lk_n && (!locks || !lk_valid(locks, s == 4 ? locks->slot : s))) ||
        (p->var_len && (!vars || !var_valid(vars, s == 4 ? locks->slot : s, p->var_len)))) {
        pj.bad |= 1u << s;
        return;
    }
    if (preview) {
        uint32_t digest;
        sr_head_t h;
        if (!sf_deps_from(p, locks, &digest, s == 4 && p->rsv[2] != SS_UNSLOTTED ? locks->slot : s) || (s == 4 && (!sr_current(&h) || digest != h.dependencies)))
            pj.bad |= 1u << s;
    }
    for (unsigned t = 0; t < NTRK; ++t) {
        const int16_t *q = p->t[t].p;
        if (q[P_MUTE]) pj.muted[s] |= 1u << t;
        if ((q[P_MODEL] == DM_SMPL && q[P_E4] >= SMP_NSETS && (q[P_E4] >= SMP_NALL || !rp_sample_length(q[P_E4] - SMP_NSETS))) ||
            (q[P_LLEVEL] && q[P_LSET] >= SMP_NSETS && (q[P_LSET] >= SMP_NALL || !rp_sample_length(q[P_LSET] - SMP_NSETS))))
            pj.bad |= 1u << s;
    }
    /* Each packed body passed var_valid. Move the payload pointer for
     * every occupied map bit, even if only an accent or note was stored. */
    unsigned first = 0;
    for (unsigned v = 0; v < (vars ? VAR_N : 1u); v++) {
        uint32_t size = 0;
        int off = v ? var_find(vars, v, &size) : 0;
        if (v && (off < 0 || size <= 2)) continue;
        const uint8_t *row = v ? vars->d + off + 2 : 0;
        const uint8_t *body = v ? row + VAR_TRK * NTRK : 0;
        for (unsigned t = 0; t < NTRK; ++t) {
            const uint8_t *a = v ? row + t * VAR_TRK : 0;
            unsigned src = v ? a[3] : p->t[t].p[P_SRC];
            for (unsigned i = 0; i < NSTEP; ++i) {
                int on = !v && p->t[t].step[i].on;
                if (v && (a[4 + i / 8] & (1u << (i & 7)))) {
                    on = *body & 1u;
                    body += 3u + ((*body >> 6) & 1u);
                }
                if (!(src ? pj_generator(p, src, i) : on)) continue;
                pj.used[s] |= 1u << t;
                if (preview && !(pj.muted[s] & (1u << t))) {
                    unsigned bar = v * 4 + i / 16 + 1;
                    if (!first || bar < first) { memset(pj.hits, 0, sizeof pj.hits); first = bar; }
                    if (bar == first) pj.hits[i & 15] |= 1u << t;
                }
            }
        }
    }
}

static void projects_open(void)
{
    projects_close();
    memset(&pj, 0, sizeof pj);
    if (flash_ok) for (unsigned i = 0; i < 5; ++i) pj_scan(i, 0);
}

static void pj_note(const char *msg)
{
    projects_close();
    pj.message = msg;
}

static void pj_preview_step(void)
{
    if (pj_busy() || (ws.mode == WS_EDIT && !replica.ready)) { pj_note("STOP TO PREVIEW"); return; }
    if ((int32_t)(fm1_ms - pj.next) < 0) return;
    if (pj.record[pj.sel]->sum != pj.stamp) { pj_note("CHANGED - RETRY"); return; }
    if (pj.tick == 16) { pj_note(0); return; }
    const project_t *p = pj.record[pj.sel];
    unsigned hits = pj.hits[pj.tick++];
    pj.next += 15000u / (unsigned)g_loaded(G_BPM, p->g[G_BPM]);
    if (!hits) return;
    unsigned t = pj.tick % NTRK;
    while (!(hits & (1u << t))) t = (t + 1u) % NTRK;
    uint16_t pre[NTRK];
    uint8_t edited[NTRK];
    cue_stage_t *scratch = cue_stg();
    cue_stage_knobs(p, scratch->p, pre, edited);
    if (!WZ_PROJECT_HIT(scratch->p[t])) pj_note("BT PREVIEW UNAVAILABLE");
}

static void projects_input(uint32_t pressed)
{
    int back = (pressed >> panel.btn[B_OCTDN]) & 1u, ok = (pressed >> panel.btn[B_OCTUP]) & 1u;
    int sel = panel_enc(EN_SELECT), action = panel_enc(EN_K1);
    int stop = pj_preview || pj.confirm;
    if (back || sel || action) {
        pj_note(0);
        if (back) { if (!stop) wz_back(); return; }
        pj.sel = clamp((int)pj.sel + sel, 0, 4);
        pj.action = pj.sel == 4 ? 0 : clamp((int)pj.action + action, 0, 2);
        return;
    }
    if (pj_preview) {
        if (ok) pj_note(0);
        else pj_preview_step();
        return;
    }
    if (!ok) return;
    if (pj_busy()) { pj_note("STOP TO USE"); return; }
    unsigned s = pj.sel;
    if (pj.action != PJ_HEAR && (ws.mode == WS_EDIT || ((ws.mode || bt_time_only()) && pj.action == PJ_LOAD))) {
        pj_note("USE SESSION EDITOR"); return;
    }
    pj_scan(s, pj.action != PJ_SAVE);
    const project_t *p = pj.record[s];
    if (pj.bad & (1u << s)) { pj_note("MISSING OR INVALID"); return; }
    if (!p && pj.action != PJ_SAVE) { pj_note("EMPTY"); return; }
    if (pj.action == PJ_HEAR) {
        if (!(pj.used[s] & ~pj.muted[s])) { pj_note("NO AUDIBLE STEPS"); return; }
        pj_note("MONO BT PREVIEW");
        pj.stamp = p->sum;
        pj_preview = 1;
        pj.next = fm1_ms;
        pj.tick = 0;
        pj_preview_step();
        return;
    }
    if (ss_resume_pending() || (pj.action == PJ_LOAD && proj_loaded() < 0 && ss_digest() != pj_startup) ||
        (slot_dirty(s) && (pj.action == PJ_LOAD || proj_loaded() != (int)s)) ||
        (pj.action == PJ_LOAD && (slots_dirty() || live_globals_edited()))) {
        pj_note("SAVE EDITS FIRST"); return;
    }
    uint32_t stamp = ss_slot_stamp(s), digest = ss_digest();
    if (!pj.confirm) {
        pj.stamp = stamp;
        pj.digest = digest;
        pj_note(pj.action == PJ_LOAD ? "REPLACE LIVE MIX?" : p ? "OVERWRITE SLOT?" : "SAVE TO SLOT?");
        pj.confirm = 1;
    } else if (stamp != pj.stamp || digest != pj.digest) pj_note("CHANGED - RETRY");
    else {
        int success;
        if (pj.action == PJ_LOAD) {
            success = proj_fetch(s) >= 0 && proj_load(s, 1);
            if (success) song.g[G_SLOT] = (int16_t)(s + 1);
        } else if (!ws.mode && proj_loaded() < 0 && ss_dst_ready(s, 0)) {
            project_save_go(s);
            success = str_eq(ui.msg, "SAVED");
        } else success = ss_local_save(s);
        pj_scan(s, 0);
        pj_note(!success ? "FAILED" : pj.action == PJ_SAVE ? "SAVED" : "LOADED");
    }
}

static void projects_draw(void)
{
    if (!ui.force) return;
    unsigned s = pj.sel;
    draw_head();
    for (unsigned pass = 0; pass < 2; ++pass) {     /* the v1 MENU's look (wz_list): a window, 14 px rows, the keys as chips */
        uint32_t y0 = H_HEAD + pass * 124u, h = pass ? 240u - H_HEAD - 124u : 124u;
        cv_begin_at(240, h, y0, C_BG);
        cv_oy = -(int32_t)y0;
        cv_ink(0, (int32_t)y0, 1, (int32_t)h);
        cv_ink(239, (int32_t)y0, 1, (int32_t)h);
        cv_ink(0, 239, 240, 1);
        cv_popup(6, 28, 228, 186, "PROJECTS", C_INK, C_BG);
        cv_wz_background(91, 56);
        const char *act = pj.action == PJ_SAVE ? "SAVE" : pj.action == PJ_LOAD ? "LOAD" : "PREVIEW";
        wz_label(14, (int32_t)WL_STATUS_Y, 2, pj.message ? pj.message : act, C_INK);
        for (unsigned i = 0; i < 5; ++i) {
            const project_t *p = pj.record[i];
            char name[NAME_LEN + 1], a[18] = {(char)('A' + i), ' ', 0}, b[16] = "";
            if (p) {
                proj_name_get(name, p->name);
                fmt_int(b, g_loaded(G_BPM, p->g[G_BPM]));
                char *e = b + str_len(b);
                e[0] = e[1] = ' '; e[2] = '0' + var_pop8(pj.used[i]); e[3] = '/'; e[4] = '8'; e[5] = 0;
            } else str_cpy(b, "EMPTY", sizeof b);
            if (pj.bad & (1u << i)) str_cpy(b, "MISSING", sizeof b);
            if (i == 4) str_cpy(a, "RECOVERY", sizeof a);
            else md_fit(a + 2, p ? *name ? name : "UNTITLED" : "-", sizeof a - 2, 117);
            list_row(10, 225, (int32_t)(WL_Y0 + 14 * i), a, b, i == s);
        }
        for (unsigned t = 0; t < NTRK; ++t) {       /* the tracks the project uses */
            int x = 13 + 27 * t, used = pj.used[s] & (1u << t);
            char n[] = {(char)('1' + t), 0};
            cv_frame(x, 134, 23, 19, track_ink(t));
            if (used) cv_rect(x, 134, 23, 19, track_ink(t));
            md_label(x + 8, 138, n, used ? C_BG : C_INK);
            if (pj.muted[s] & (1u << t)) md_ink(x + 7, 156, "M");
        }
        wz_keys(pj.confirm ? "OCT- CANCEL  OCT+ YES" : pj_preview ? "OCT+ STOP" : "K1 ACTION   OCT+ GO");
        cv_oy = 0;
        cv_blit(0, y0);
        ble_headphone_render_yield();
    }
    ui.force = 0;
}

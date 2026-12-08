/* SPDX-License-Identifier: GPL-3.0-only */
/* The cursor belongs to this panel. Every edit uses a fresh view of its
 * addressed field from the leader. */
static void ws_page_select(unsigned section)
{
    ws_cursor_t *c = &ws.menu.cursor;
    c->section = (uint8_t)section;
    c->field = section == WS_LOCK ? P_E0 : 0;
    c->target = (section == WS_LOCK || section == WS_STEP) ? ws.bank * 16u : 0;
    c->track = ws.track;
    ws_menu_reset();
    ui.force = 1;
}

static void ws_panel_exit(void)
{
#if FELUCCA_HEADPHONE_AUDIO
    uint8_t local = ws.recovery_local;
    ws.recovery_local = 0;
    ws.panel_bank = ws.moving ? ws.next_bank : ws.bank;
    ws.menu.confirmed = 0;
#else
    ws_mode(WS_OFF);
#endif
    song.seq_mode = ws.mode == WS_EDIT ? 4 : 0;
    bt_page_open();
    btp.sel = BTR_HOME;
#if FELUCCA_HEADPHONE_AUDIO
#if WZ_WIFI_SESSION
    (void)local;                                    /* (SESSION's own RECOVERY row is still under the cursor) */
#else
    if (local) btp.sel = BTR_RECOVER;
#endif
#endif
}

static void ws_panel_input(uint32_t pressed, uint32_t notes, uint32_t home)
{
    ws_menu_t *m = &ws.menu;
    ws_cursor_t *c = &m->cursor;
    int back = (pressed >> panel.btn[B_OCTDN]) & 1u, ok = (pressed >> panel.btn[B_OCTUP]) & 1u;
    ws_cursor_t picked = ws.moving ? ws.next_cursor : *c;
    int bank = ws.moving ? ws.next_bank : ws.bank;
    unsigned section = picked.section;
#if FELUCCA_HEADPHONE_AUDIO
    if (ws.mode && (pressed & (1u << panel.btn[B_PLAY]))) {
        play_press();
        return;
    }
    if (home == BT_TAP || home == BT_HOLD) {
        ws.recovery_local = 0;
        ws.panel_bank = ws.moving ? ws.next_bank : ws.bank;
        m->confirmed = 0;
        ui.menu = 0;
        home_tracks();
        if (home == BT_HOLD) {
            ui.menu = 1;
            ui.menu_sel = MI_BT;
            song.seq_mode = ws.mode == WS_EDIT ? 4 : 0;
        }
        return;
    }
    if (back && (!section || (!ws.mode && !m->confirmed))) {
        ws_panel_exit();
        return;
    }
    if (!ws.mode && !ws.recovery_local) {
        if (ok && ws_live()) bt_session_open(1);
        return;
    }
#else
    if (home == BT_HOLD || (back && !section)) {
        ws_panel_exit();
        return;
    }
    if (ws.mode != WS_EDIT) {
        if (ok && ws_live() && song.g[G_CLOCK] == CLK_LINK) {
            ws_cursor_t previous = *c;
            ws_mode(WS_EDIT);
            m->cursor = previous;
        }
        return;
    }
#endif
    if (back && m->confirmed) {
        m->confirmed = 0;
        return;
    }
    int page = panel_enc(EN_K3), track = panel_enc(EN_ALGO);
    if (back)
        section = WS_GRID;
    else if (pressed & (1u << panel.btn[B_EDIT]))
        section = WS_SOUND;
    else if (pressed & (1u << panel.btn[B_FX]))
        section = WS_EFFECT;
    else if (pressed & (1u << panel.btn[B_LFO]))
        section = WS_LFO;
    else if (pressed & (1u << panel.btn[B_SEQ]))
        section = WS_GRID;
    else if (pressed & (1u << panel.btn[B_SAVE]))
        section = WS_PROJECT;
    else if (pressed & (1u << panel.btn[B_GLO]))
        section = WS_MASTER;
    else if (pressed & (1u << panel.btn[B_PLAY]))
        section = WS_TRANSPORT;
    else if (pressed & (1u << panel.btn[B_ARP]))
        section = WS_GRIDS;
    else if (home == BT_TAP)
        section = WS_MIX;
    else if (page)
        section = (unsigned)clamp((int)section + page, 0, WS_SECTIONS - 1);
    if (section != picked.section) {
        picked.section = (uint8_t)section;
        picked.field = section == WS_LOCK ? P_E0 : 0;
        picked.target = (section == WS_LOCK || section == WS_STEP) ? (uint8_t)(bank * 16) : 0;
    }
    int field = panel_enc(EN_SELECT), value = panel_enc(EN_K1), target = panel_enc(EN_K2);
    if (!section) {
        track += value;
        bank = clamp(bank + target, 0, NSTEP / 16 - 1);
    }
#if FELUCCA_HEADPHONE_AUDIO && WZ_HANDOVER
    picked.track = (uint8_t)ws_track_turn(picked.track, track);
#else
    picked.track = (uint8_t)clamp((int)picked.track + track, 0, NTRK - 1);
#if FELUCCA_HEADPHONE_AUDIO
    int base = ws_split_base();
    if (base >= 0) picked.track = (uint8_t)clamp(picked.track, base, base + 3);
#endif
#endif
    int next = clamp((int)picked.target + target, 0, ws_targets(section) - 1);
    if (section == WS_STEP || section == WS_LOCK)
        for (unsigned i = 0; i < 16; i++)
            if (notes & (1u << STEP_KEY[i]))
                next = (picked.target / 16) * 16 + i;
    picked.target = (uint8_t)next;
    int f = clamp((int)picked.field + field, 0, WS_FIELDS[section] - 1);
    if (section == WS_LOCK && field) {
        while (f > 0 && f < P_COUNT - 1 && !motion_param((unsigned)f))
            f += field > 0 ? 1 : -1;
    }
    picked.field = (uint8_t)f;
#if FELUCCA_HEADPHONE_AUDIO
#if WZ_HANDOVER
    if (ws.mode && (field || page || track || value || target || notes || ok || section != c->section)) {
        unsigned id = (section >= WS_SOUND && section <= WS_PATTERN) || section == WS_LOCK ?
                      ws_param(picked) : WH_NONE;
        ws_presence_note(picked.track, id);
    }
#endif
    if (ws.recovery_local)
        picked = (ws_cursor_t){0, WS_PROJECT, WS_RECOVER_HOST, (uint8_t)clamp((int)c->target+target, 0, 3)};
#endif
    if (memcmp(&picked, c, sizeof picked) || bank != ws.bank) {
        /* Keep the wire address of an outstanding write intact. Additional
         * navigation updates the destination even before its acknowledgement. */
        ws.next_cursor = picked;
        ws.next_bank = (uint8_t)bank;
        ws.moving = 1;
        ws_finish_move();
        return;
    }
    ws.moving = 0;
    if (!section) {
        bt_session_keys(notes);
        return;
    }
    if (m->op >= WS_TURN) {
        if (m->op == WS_TURN)
            m->queued = (int16_t)clamp(m->queued + value, -127, 127);
        return;
    }
    if (fm1_ms - ws.heard >= 1000u || (!ws_live()
#if FELUCCA_HEADPHONE_AUDIO
        && !ws.recovery_local
#endif
    ))
        return;
    if (!m->labelled || !m->valued) {
        if (m->turning && (m->flags & WS_CAN_TURN))
            m->queued = (int16_t)clamp(m->queued + value, -127, 127);
        return;
    }
    if (value && (m->flags & WS_CAN_TURN)) {
        m->status = WS_OK;
        ws_menu_request(WS_TURN, clamp(value, -127, 127));
    } else if (ok && (m->flags & (WS_CAN_APPLY | WS_CAN_CLEAR))) {
        m->status = WS_OK;
        m->done = 0;
        if (m->confirmed != ws.token)
            m->confirmed = ws.token;
        else
            ws_menu_request(m->flags & WS_CAN_CLEAR ? WS_CLEAR : WS_APPLY, 0);
    }
}

/* Numbered pads use the leader's last acknowledged gates. The underline marks
 * writes still in flight, including keys queued behind the current write. */
static void ws_draw_pads(uint16_t accent)
{
    uint16_t waiting = ws.pending | ws.queued_steps;
    for (unsigned i = 0; i < 16; i++) {
        int col = i % 8, x = 8 + col * 28 + (col >= 4 ? 3 : 0), y = 55 + (i / 8) * 32;
        if (i >= ws.view.count) {
            cv_rect(x + 9, y + 12, 6, 2, accents->edge);
            continue;
        }
        int active = (ws.view.mask >> i) & 1;
        char number[4];
        fmt_int(number, (int)ws.bank * 16 + (int)i + 1);
        cv_rect(x, y, 25, 25, active ? accent : accents->surface);
        if (!active)
            cv_frame(x, y, 25, 25, accents->edge);
        md_label(x + (25 - md_width(number)) / 2, y + 7, number, active ? C_BG : C_INK);
        if (waiting & (1u << i))
            cv_rect(x + 2, y + 26, 21, 3, accents->caution);
    }
}

static void ws_panel_draw(void)
{
    ws_menu_t *m = &ws.menu;
    ws_cursor_t c = m->cursor;
    static const char *const feedback[] = {"",        "CHANGED - CHECK VALUE", "BUSY",
                                           "REFUSED", "LOCK BANK FULL",        "REFRESHING"};
    char track[] = "TRACK 1", target[28] = "", grid[17] = {0};
    const char *name = "", *value = "", *hint = "";
    int online = ws.mode && ws_live();
#if FELUCCA_HEADPHONE_AUDIO
    online |= ws.recovery_local;
#endif
    track[6] += (char)ws.track;
    if (!c.section) {
        str_cpy(target, "BANK ", sizeof target);
        fmt_int(target + 5, ws.bank + 1);
        if ((ws.valid || ws.pending) && ws.view.slot && ws.view.slot <= 4 && ws.view.variation < VAR_N) {
            char address[] = "   A V1";
            address[3] += (char)(ws.view.slot - 1);
            address[6] += (char)ws.view.variation;
            str_append(target, address, sizeof target);
        }
        for (unsigned i = 0; i < 16; i++)
            grid[i] = i >= ws.view.count ? ' ' : (ws.view.mask & (1u << i)) ? 'X' : '.';
        name = "WHITE KEYS EDIT STEPS";
        value = ws.pending ? "SENDING" : !ws.valid ? "WAIT FOR GRID" : !ws.view.count ? "READ ONLY" : grid;
        hint = m->status == WS_CHANGED ? "GRID CHANGED - CHECK STEP" : "K1 TRACK   K2 BANK";
    } else {
        if (ws_targets(c.section) > 1) {
            const char *prefix = c.section == WS_PROJECT     ? "SLOT "
                                 : c.section == WS_PRESET    ? "PRESET "
                                 : c.section == WS_VARIATION ? "VAR "
                                 : c.section == WS_SONG      ? "ROW "
                                                             : "STEP ";
            str_cpy(target, prefix, sizeof target);
            if (c.section == WS_PROJECT) {
#if FELUCCA_HEADPHONE_AUDIO
                if (c.field == WS_SAVE_GUEST) str_cpy(target, "GUEST SLOT ", sizeof target);
                else if (c.field == WS_SAVE_HOST || c.field == WS_RECOVER_HOST)
                    str_cpy(target, ws.recovery_local ? "LOCAL SLOT " : "HOST SLOT ", sizeof target);
#endif
#if WZ_WIFI_SESSION
                if (!ws.recovery_local && (c.field == WS_SAVE_GUEST || c.field == WS_SAVE_HOST)) {
                    int guest = c.field == WS_SAVE_GUEST;
                    str_cpy(target, guest ? "B " : "A ", sizeof target);
                    str_append(target, wz_player_name(guest != ws_guest_active()), sizeof target);
                    str_append(target, " / ", sizeof target);
                }
#endif
                unsigned end = str_len(target);
                target[end] = 'A' + c.target;
                target[end+1] = 0;
            } else
                fmt_int(target + str_len(target), c.target + 1);
        } else {
            const char *group = "FIELD ";
            if (c.section == WS_SOUND)
                group = c.field < 9 ? "VOICE " : c.field < 14 ? "LAYER " : "SAMPLE ";
            if (c.section == WS_EFFECT)
                group = c.field < 4    ? "SEND "
                        : c.field < 9  ? "FILTER "
                        : c.field < 15 ? "INSERT "
                        : c.field < 19 ? "SLICER "
                                       : "RESONATOR ";
            if (c.section == WS_LFO)
                group = c.field < LF_N ? "LFO 1  " : c.field < 2 * LF_N ? "LFO 2  " : "ROUTING ";
            str_cpy(target, group, sizeof target);
            fmt_int(target + str_len(target), c.field + 1);
            unsigned end = str_len(target);
            target[end] = '/';
            fmt_int(target + end + 1, WS_FIELDS[c.section]);
        }
        name = m->labelled ? m->label : "READING";
        value = m->valued ? m->value : "...";
        hint = !(m->labelled && m->valued) ? "WAIT FOR LEADER"
               : m->confirmed              ? "OCT+ YES   OCT- CANCEL"
               : m->flags & WS_CAN_CLEAR   ? "K1 EDIT   OCT+ CLEAR"
               : m->flags & WS_CAN_APPLY   ? (c.section == WS_LOCK ? "OCT+ ADD LOCK" : "OCT+ CONFIRM ACTION")
               : m->flags & WS_CAN_TURN    ? "K1 EDIT"
                                           : "READ ONLY";
        if (m->status && m->status <= WS_TIMEOUT)
            hint = feedback[m->status];
        if (m->done)
            hint = "APPLIED";
#if FELUCCA_HEADPHONE_AUDIO
        if (c.section == WS_PROJECT && (c.field == WS_SAVE_HOST || c.field >= WS_SAVE_GUEST)) {
            if (m->done) hint = "SAVED";
            if (m->confirmed && str_eq(m->value, "OCCUPIED")) hint = "OVERWRITE?  +YES -NO";
            if (m->status == WS_DEPENDENCY) hint = "CHECK SAMPLES/SONG/PRESETS";
        }
#endif
        if (m->confirmed && c.section == WS_PROJECT && c.field == 1)
            hint = "DISCARD + LOAD?  +YES -NO";
        if (m->op >= WS_TURN)
            hint = "SENDING";
    }
    if (!online) {
        name = "SESSION OFFLINE";
        value = "";
        hint = "RECONNECT   OCT+ REJOIN";
#if FELUCCA_HEADPHONE_AUDIO
        if (bt_st.r.rsv[1] == BT_SESSION_REMEMBERED && btp.on) {
            name = "RELINKING";
            hint = "WAIT FOR PEER";
        }
#endif
    }
    int pads = multicolour && online && !c.section && (ws.valid || ws.pending) && ws.view.count;
    uint32_t layout = (uint32_t)settings.palette << 16 | c.section << 8 | (unsigned)online << 1 | (unsigned)!!pads;
    uint32_t base = bt_hash(2166136261u, &layout, sizeof layout);
    uint32_t header = bt_hash(base, track, sizeof track);
    uint32_t band[4] = {bt_hash(header, target, str_len(target)), header, base, base};
    band[1] = bt_hash(band[1], value, str_len(value) + 1);
    band[pads ? 2 : 1] = bt_hash(band[pads ? 2 : 1], name, str_len(name) + 1);
    band[2] = bt_hash(band[2], hint, str_len(hint) + 1);
    unsigned status = m->op >= WS_TURN || ws.pending || m->confirmed ? 1u : m->done ? 2u : m->status ? 3u : 0u;
    band[2] ^= status << 1 | (unsigned)!!ws.pending;
#if FELUCCA_HEADPHONE_AUDIO
    const char *monitor = ws.recovery_local ? "LOCAL" : ws.mode == WS_SHARE ? "HOST" : online ? ws_local_label() : "";
    unsigned monitor_band = multicolour ? 2u : 1u;
    band[monitor_band] = bt_hash(band[monitor_band], monitor, str_len(monitor));
#endif
    if (pads) {
        band[1] = bt_hash(band[1], grid, sizeof grid);
        band[1] ^= ws.bank; /* bank also changes the numbers inside the pads */
        uint16_t waiting = ws.pending | ws.queued_steps;
        band[1] = bt_hash(band[1], &waiting, sizeof waiting);
    }
    int global = c.section == WS_PROJECT || c.section == WS_VARIATION || c.section == WS_MASTER ||
                 c.section == WS_SONG || c.section == WS_GRIDS || c.section == WS_TRANSPORT;
    const char *scope = global ? "GLOBAL" : track;
#if FELUCCA_HEADPHONE_AUDIO
    const char *back = c.section && online ? "OCT- GRID   HOME TRACKS" : "OCT- BACK   HOME TRACKS";
#else
    const char *back = !online ? "HOLD HOME EXIT" : c.section ? "OCT- GRID   HOLD HOME EXIT" : "OCT- EXIT";
#endif
    const char *fields = ws_targets(c.section) > 1 ? "SELECT FIELD   K2 TARGET" : "SELECT FIELD";
#if FELUCCA_HEADPHONE_AUDIO
    if (ws.recovery_local) {
        fields = "K2 DESTINATION SLOT";
        back = "OCT- BACK   HOME TRACKS";
    }
#endif
    static uint32_t drawn[4];
    static const uint8_t edge[] = {0, 54, 125, 179, 240};
    for (unsigned pass = 0; pass < 4; pass++) {
        if (!ui.force && drawn[pass] == band[pass])
            continue;
        drawn[pass] = band[pass];
        unsigned y = edge[pass];
        cv_begin_at(240, edge[pass + 1] - y, y, C_BG);
        cv_oy = -(int)y;
        if (c.section || !online)
            cv_wz_background(135, 47);
        if (multicolour) {
            uint16_t accent = global ? C_INK : track_ink(ws.track);
            int width = md_width(scope) + 10;
            cv_rect(0, 0, 240, 36, accents->surface);
            cv_wz_initials(5, 9, accent);
            md_ink(44, 13, WS_TITLES[c.section]);
            cv_rect(232 - width, 9, width, 18, accent);
            md_bg(237 - width, 13, scope);
            md_label(8, 40, target, accents->secondary);
            if (pads) {
                ws_draw_pads(accent);
                md_label(8, 126, ws.pending ? "SENDING" : name, ws.pending ? accents->caution : C_INK);
            } else {
                if (c.section || !online)
                    md_label(8, 62, name, online ? C_INK : accents->error);
                unsigned scale = md_text_w(&MD_F3, 4, value) <= 224 ? 4 : 3;
                md_text(8, 87, &MD_F3, scale, value, accent);
            }
            uint16_t status = accents->secondary;
            if (!online)
                status = accents->error;
            else if (m->op >= WS_TURN || ws.pending || m->confirmed)
                status = accents->caution;
            else if (m->done)
                status = accents->ok;
            else if (m->status)
                status = accents->error;
            cv_rect(0, 149, 240, 27, accents->surface);
            cv_rect(0, 149, 3, 27, status);
            md_label(8, 157, hint, status);
            if (online) {
                md_ink(8, 184, c.section ? fields : "EDIT SOUND   FX EFFECTS");
                md_label(8, 201, global ? "K3 PAGE" : "K3 PAGE   ALGO TRACK", accents->secondary);
            }
            md_label(8, 222, back, accents->secondary);
        } else {
            cv_ink(0, 0, 240, 36);
            cv_wz_initials(5, 9, C_BG);
            md_bg(44, 13, WS_TITLES[c.section]);
            md_bg(168, 13, scope);
            wz_label(8, 40, 2, target, C_INK);
            wz_label(8, 59, 2, name, C_INK);
            wz_label(8, 86, c.section ? 3 : 2, value, C_INK);
            cv_hdot(8, 232, 120, C_INK);
            wz_label(8, 136, 2, hint, C_INK);
            md_ink(8, 161, c.section ? fields : "EDIT SOUND   FX EFFECTS");
            md_ink(8, 184, global ? "K3 PAGE" : "K3 PAGE   ALGO TRACK");
            md_ink(8, 212, back);
        }
#if FELUCCA_HEADPHONE_AUDIO
        if (*monitor)
            md_text(232 - md_text_w(&MD_F3, 1, monitor), multicolour ? 144 : 119, &MD_F3, 1, monitor, C_INK);
#endif
        cv_oy = 0;
        cv_blit(0, y);
    }
}

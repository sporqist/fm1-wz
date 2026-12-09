/* SPDX-License-Identifier: GPL-3.0-only */
/* The project page: the cursor belongs to this panel. Every action uses a fresh view of its addressed field from the
 * leader. K3 moves between PROJECTS and VARIATIONS, SELECT between the fields, K2 between the targets. */

static int ws_panel_open(void);                  /* bt_page.c */

/* The guest's SAVE tap: the page opens at the first field of the first slot. */
static int ws_project_open(void)
{
    if (!ws_panel_open()) return 0;
    ws.menu.cursor = (ws_cursor_t){song.sel, WS_PROJECT, 0, 0};
    ws_menu_reset();
    ui.force = 1;
    return 1;
}

static void ws_panel_exit(void)
{
#if FELUCCA_HEADPHONE_AUDIO
    uint8_t local = ws.recovery_local;
    ws.recovery_local = 0;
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

static void ws_panel_input(uint32_t pressed, uint32_t home)
{
    ws_menu_t *m = &ws.menu;
    ws_cursor_t *c = &m->cursor;
    int back = (pressed >> panel.btn[B_OCTDN]) & 1u, ok = (pressed >> panel.btn[B_OCTUP]) & 1u;
    ws_cursor_t picked = ws.moving ? ws.next_cursor : *c;
    unsigned section = picked.section;
#if FELUCCA_HEADPHONE_AUDIO
    if (ws.mode && (pressed & (1u << panel.btn[B_PLAY]))) {
        play_press();
        return;
    }
    if (home == BT_TAP || home == BT_HOLD) {
        ws.recovery_local = 0;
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
    if (back && !m->confirmed) {
        ws_panel_exit();
        return;
    }
    if (!ws.mode && !ws.recovery_local) {
        if (ok && ws_live()) bt_session_open(1);
        return;
    }
#else
    if (home == BT_HOLD || (back && !m->confirmed)) {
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
    int page = panel_enc(EN_K3);
    if (pressed & (1u << panel.btn[B_SAVE]))
        section = WS_PROJECT;
    else if (page)
        section = (unsigned)clamp((int)section + page, WS_VARIATION, WS_PROJECT);
    if (section != picked.section) {
        picked.section = (uint8_t)section;
        picked.field = picked.target = 0;
    }
    int field = panel_enc(EN_SELECT), target = panel_enc(EN_K2);
    picked.target = (uint8_t)clamp((int)picked.target + target, 0, (int)ws_targets(section) - 1);
    picked.field = (uint8_t)clamp((int)picked.field + field, 0, (int)ws_fields(section) - 1);
#if FELUCCA_HEADPHONE_AUDIO
    if (ws.recovery_local)
        picked = (ws_cursor_t){0, WS_PROJECT, WS_RECOVER_HOST, (uint8_t)clamp((int)c->target+target, 0, 3)};
#endif
    if (memcmp(&picked, c, sizeof picked)) {
        /* Keep the wire address of an outstanding write intact. Additional
         * navigation updates the destination even before its acknowledgement. */
        ws.next_cursor = picked;
        ws.moving = 1;
        ws_finish_move();
        return;
    }
    ws.moving = 0;
    if (m->op >= WS_TURN)
        return;
    if (fm1_ms - ws.heard >= 1000u || (!ws_live()
#if FELUCCA_HEADPHONE_AUDIO
        && !ws.recovery_local
#endif
    ))
        return;
    if (!m->labelled || !m->valued)
        return;
    if (ok && (m->flags & WS_CAN_APPLY)) {
        m->status = WS_OK;
        m->done = 0;
        if (m->confirmed != ws.token)
            m->confirmed = ws.token;
        else
            ws_menu_request(WS_APPLY);
    }
}

static void ws_panel_draw(void)
{
    ws_menu_t *m = &ws.menu;
    ws_cursor_t c = m->cursor;
    static const char *const feedback[] = {"", "CHANGED - CHECK VALUE", "BUSY", "REFUSED", "FULL", "REFRESHING"};
    char target[28] = "";
    const char *name = "", *value = "", *hint = "";
    int online = ws.mode && ws_live();
#if FELUCCA_HEADPHONE_AUDIO
    online |= ws.recovery_local;
#endif
    str_cpy(target, c.section == WS_PROJECT ? "SLOT " : "VAR ", sizeof target);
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
    name = m->labelled ? m->label : "READING";
    value = m->valued ? m->value : "...";
    hint = !(m->labelled && m->valued) ? "WAIT FOR LEADER"
           : m->confirmed              ? "OCT+ YES   OCT- CANCEL"
           : m->flags & WS_CAN_APPLY   ? "OCT+ CONFIRM ACTION"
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
    uint32_t layout = (uint32_t)settings.palette << 16 | c.section << 8 | (unsigned)online << 1;
    uint32_t base = bt_hash(2166136261u, &layout, sizeof layout);
    uint32_t band[4] = {bt_hash(base, target, str_len(target)), base, base, base};
    band[1] = bt_hash(band[1], value, str_len(value) + 1);
    band[1] = bt_hash(band[1], name, str_len(name) + 1);
    band[2] = bt_hash(band[2], hint, str_len(hint) + 1);
    unsigned status = m->op >= WS_TURN || m->confirmed ? 1u : m->done ? 2u : m->status ? 3u : 0u;
    band[2] ^= status << 1;
#if FELUCCA_HEADPHONE_AUDIO
    const char *monitor = ws.recovery_local ? "LOCAL" : ws.mode == WS_SHARE ? "HOST" : online ? ws_local_label() : "";
    unsigned monitor_band = multicolour ? 2u : 1u;
    band[monitor_band] = bt_hash(band[monitor_band], monitor, str_len(monitor));
#endif
    const char *title = WS_TITLES[c.section == WS_PROJECT];
#if FELUCCA_HEADPHONE_AUDIO
    const char *back = "OCT- BACK   HOME TRACKS";
#else
    const char *back = !online ? "HOLD HOME EXIT" : "OCT- EXIT   HOLD HOME EXIT";
#endif
    const char *fields = c.section == WS_PROJECT ? "SELECT FIELD   K2 TARGET" : "K2 TARGET";
#if FELUCCA_HEADPHONE_AUDIO
    if (ws.recovery_local)
        fields = "K2 DESTINATION SLOT";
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
        cv_wz_background(135, 47);
        if (multicolour) {
            uint16_t accent = C_INK;
            int width = md_width("GLOBAL") + 10;
            cv_rect(0, 0, 240, 36, accents->surface);
            cv_wz_initials(5, 9, accent);
            md_ink(44, 13, title);
            cv_rect(232 - width, 9, width, 18, accent);
            md_bg(237 - width, 13, "GLOBAL");
            md_label(8, 40, target, accents->secondary);
            md_label(8, 62, name, online ? C_INK : accents->error);
            unsigned scale = md_text_w(&MD_F3, 4, value) <= 224 ? 4 : 3;
            md_text(8, 87, &MD_F3, scale, value, accent);
            uint16_t status = accents->secondary;
            if (!online)
                status = accents->error;
            else if (m->op >= WS_TURN || m->confirmed)
                status = accents->caution;
            else if (m->done)
                status = accents->ok;
            else if (m->status)
                status = accents->error;
            cv_rect(0, 149, 240, 27, accents->surface);
            cv_rect(0, 149, 3, 27, status);
            md_label(8, 157, hint, status);
            if (online) {
                md_ink(8, 184, fields);
                md_label(8, 201, "K3 PAGE", accents->secondary);
            }
            md_label(8, 222, back, accents->secondary);
        } else {
            cv_ink(0, 0, 240, 36);
            cv_wz_initials(5, 9, C_BG);
            md_bg(44, 13, title);
            md_bg(168, 13, "GLOBAL");
            wz_label(8, 40, 2, target, C_INK);
            wz_label(8, 59, 2, name, C_INK);
            wz_label(8, 86, 3, value, C_INK);
            cv_hdot(8, 232, 120, C_INK);
            wz_label(8, 136, 2, hint, C_INK);
            md_ink(8, 161, fields);
            md_ink(8, 184, "K3 PAGE");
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

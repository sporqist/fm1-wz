/* SPDX-License-Identifier: GPL-3.0-only */
/* Task pages share a frame and the existing menu's input and sleep rules.
 * Their cursor never issues a command. Radio startup stays in bt_page_input. */
enum { WZ_ROOT, WZ_SESSION, WZ_OUTPUT, WZ_PHONES, WZ_OVERVIEW, WZ_CODE, WZ_TIME,
       WZ_WARN, WZ_ALIGN, WZ_FORGET, WZ_LEAVE, WZ_RESUME, WZ_MIXER, WZ_CONTROLS, WZ_DISPLAY, WZ_PROJECTS };
static uint8_t wz_sel, wz_choice, wz_return;
static uint32_t wz_sig;
static void wz_start_radio(void) { wz_radio_request = 1; }
static void wz_back(void);

/* The v1 MENU's look (ui_menu.c draw_menu): the top bar, a window with the page title in its tab, the status line
 * under the tab, rows 14 px apart (label left, value right, the cursor an inverted bar), the keys as chips at the
 * foot. Redraws are partial: a signature a row, the status line and the keys, as the cursor moves. */
#define WL_STATUS_Y 40u
#define WL_Y0 54u
#define WL_DY 14u
#define WL_VIS 10u
#define WL_KEYS_Y 196u
static void draw_head(void);
static uint8_t wz_big_row = 0xff;                   /* a row drawn large (the pairing digits), set by the page before wz_list */

static int wz_hint_key(const char *s, unsigned n)
{
    static const char *const keys[] = {"OCT+", "OCT-", "K1", "K1<", "K1>", "SEL"};
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; ++i)
        if (str_len(keys[i]) == n && !memcmp(keys[i], s, n)) return 1;
    return 0;
}

/* "OCT+ OK   OCT- BACK": parts split at two spaces. A part that starts with a key is a chip (the key, its action),
 * any other part is a line of text. */
static void wz_keys(const char *hint)
{
    int32_t x = 12;
    while (*hint) {
        char key[6], act[28];
        unsigned n = 0, k = 0;
        while (*hint == ' ') ++hint;
        while (hint[n] && !(hint[n] == ' ' && hint[n + 1] == ' ')) ++n;
        while (k < n && hint[k] != ' ') ++k;
        if (wz_hint_key(hint, k) && k < sizeof key) {
            unsigned a = k + (k < n), m = n - a;
            memcpy(key, hint, k);
            key[k] = 0;
            if (m >= sizeof act) m = sizeof act - 1;
            memcpy(act, hint + a, m);
            act[m] = 0;
            x = cv_keycap(x, (int32_t)WL_KEYS_Y, key, act, C_INK) + 8;
        } else {
            unsigned m = n < sizeof act ? n : sizeof act - 1;
            memcpy(act, hint, m);
            act[m] = 0;
            x = md_label(x, (int32_t)WL_KEYS_Y + 2, act, C_INK) + 8;
        }
        hint += n;
    }
}

static void wz_list(const char *title, const char *status, const char *const *rows,
                    const char *const *values, unsigned count, unsigned sel, const char *hint)
{
    /* sel >= count means no highlight (the pairing page passes 99): scroll only to a real row. */
    unsigned top = sel < count && sel >= WL_VIS ? sel - (WL_VIS - 1u) : 0;
    RP_LIST("LIST", title, status, rows, values, count, sel, hint, top, WL_VIS);
    /* Hash the strings themselves. Several labels point at buffers reused
     * on the next frame. A layout change may move the background seal. */
    enum { WL_STATUS = WL_VIS, WL_KEYS, WL_PARTS };
    static uint32_t prior[WL_PARTS], layout;
    uint32_t next[WL_PARTS] = {0};
    uint32_t key = str_hash(2166136261u, title) ^ count;
    int full = ui.force || key != layout;
    layout = key;
    next[WL_STATUS] = str_hash(0, status);
    next[WL_KEYS] = str_hash(0, hint);
    for (unsigned i = top; i < count && i < top + WL_VIS; ++i) {
        uint32_t h = str_hash(2166136261u, rows[i]) ^ (i == sel);
        if (values && values[i]) h = str_hash(h ^ 0x80000000u, values[i]);
        next[i - top] = h;
    }
    unsigned big = wz_big_row;
    wz_big_row = 0xff;
    if (!full && big < count && big >= top && big < top + WL_VIS && next[big - top] != prior[big - top]) full = 1;
    if (full) {
        ui.force = 1;
        draw_head();
    }
    for (unsigned part = 0; part < (full ? 2u : (unsigned)WL_PARTS); ++part) {
        uint32_t y0, h;
        if (full) {
            y0 = H_HEAD + part * 124u;
            h = part ? 240u - H_HEAD - 124u : 124u;
        } else {
            if (next[part] == prior[part]) continue;
            y0 = part == WL_STATUS ? WL_STATUS_Y - 2u : part == WL_KEYS ? WL_KEYS_Y - 2u : WL_Y0 + part * WL_DY - 2u;
            h = part == WL_KEYS ? 22u : WL_DY;
        }
        cv_begin_at(240, h, y0, C_BG);
        cv_oy = -(int32_t)y0;                       /* (drawn in screen rows) */
        cv_ink(0, (int32_t)y0, 1, (int32_t)h);
        cv_ink(239, (int32_t)y0, 1, (int32_t)h);
        cv_ink(0, 239, 240, 1);
        cv_popup(6, 28, 228, 186, title, C_INK, C_BG);
        cv_wz_background(91, 56);
        if (full || part == WL_STATUS) wz_label(14, (int32_t)WL_STATUS_Y, 2, status, C_INK);
        for (unsigned i = top; i < count && i < top + WL_VIS; ++i) {
            if (!full && part != i - top) continue;
            if (i == big) {                         /* centred and large, in the window under the first row */
                int32_t w = md_text_w(&MD_F3, 5, rows[i]);
                md_text(120 - w / 2, 92, &MD_F3, 5, rows[i], C_INK);
                if (values && values[i]) wz_label(120 - md_width(values[i]) / 2, 142, 2, values[i], C_INK);
                continue;
            }
            list_row(10, 225, (int32_t)(WL_Y0 + (i - top) * WL_DY), rows[i], values ? values[i] : 0, i == sel);
        }
        if (full || part == WL_KEYS) wz_keys(hint);
        cv_oy = 0;
        cv_blit(0, y0);
        ble_headphone_render_yield();
    }
    memcpy(prior, next, sizeof next);
    ui.force = 0;
}

static void wz_go(unsigned page, unsigned sel)
{
    wz_route = (uint8_t)page;
    wz_sel = (uint8_t)sel;
    ui.force = 1;
}

static int wz_resume_prompt(uint32_t pressed)
{
    if (!ss_resume_pending()) return 0;
    if (wz_route != WZ_RESUME) {
        ui.menu = 3;
        wz_go(WZ_RESUME, 0);
        return 1; /* never accept a key held across boot */
    }
    int move = panel_enc(EN_SELECT);
    if (move) { wz_sel = row_turn(wz_sel, move, 2); ui.force = 1; }
    if (pressed & (1u << panel.btn[B_OCTUP])) {
        if (ss_resume_choice(!wz_sel)) {
            wz_route = WZ_ROOT;
            ui.menu = 0;
            ui.force = 1;
            ui.home_t0 = ui.rec_t0 = 0;
        } else bt_say("CHECK PROJECT AND SAMPLES");
    }
    return 1;
}

static const char *wz_player_name(int remote)
{
    static const char *const nick[8] = {"FM-1","LUNA","ORBIT","NOVA","ECHO","NEON","FLUX","VELA"};
    const char *custom = remote ? wz_peer_label : wz_pref.label;
    return *custom ? custom : nick[(remote ? wz_peer_name : wz_pref.name) & 7u];
}
#if WZ_HANDOVER
#include "wz_overview.c"
#endif
#include "wz_phones.c"
#include "wz_mixer.c"
#include "wz_pairing.c"
#if FELUCCA_FLASH
#include "wz_projects.c"
#endif
static void wz_open(unsigned which)
{
    bt_st_load();
    ui.menu = 3;
    btp.msg_t = 0;
    wz_go(which == MI_OUTPUT ? WZ_OUTPUT : which == MI_BT ? WZ_PHONES : WZ_SESSION, 0);
    if (which == MI_MIXER) { wz_go(WZ_MIXER, 0); desk_open(); }
    if (which == MI_CONTROLS) wz_go(WZ_CONTROLS, 0);
    if (which == MI_DISPLAY) wz_go(WZ_DISPLAY, 0);
#if FELUCCA_FLASH
    if (which == MI_PROJECTS) { wz_go(WZ_PROJECTS, 0); projects_open(); }
#endif
    if (wz_route == WZ_PHONES) phones_open();
}

static void wz_close(void)
{
    if (wz_route == WZ_PHONES) phones_close();
#if FELUCCA_FLASH
    if (wz_route == WZ_PROJECTS) projects_close();
#endif
    align_click = 0;
    calibration.active = 0;
    wz_route = WZ_ROOT;
}

/* A remembered peer can arrive while this player is setting up a headset.
 * Reset project-specific editors and held gestures as on every guest entry,
 * but leave independent local panels and their in-flight radio requests intact. */
static void wz_guest_enter(void)
{
    int personal = ui.menu == 3 && (wz_route == WZ_PHONES || wz_route == WZ_OUTPUT ||
                                   wz_route == WZ_DISPLAY || wz_route == WZ_CONTROLS);
    int scope = !ui.menu && ui.home;
    if (wz_route && !personal) wz_close();
    ws_native_enter();
    if (personal) ui.menu = 3;
    else if (scope) home_screen();
}

static void wz_back(void)
{
    if (wz_route == WZ_WARN || wz_route == WZ_ALIGN) {
        calibration.active = align_click = 0;
        wz_go(WZ_OUTPUT, wz_return);
    } else if (wz_route == WZ_OUTPUT || wz_route == WZ_PHONES || wz_route == WZ_SESSION || wz_route >= WZ_MIXER) {
        bt_page_close();
        ui.menu = 1;
        ui.force = 1;
    } else wz_go(WZ_SESSION, 0);
}

/* What the radio page used to hold of the session (its ROLE, MODE, SESSION, RECOVERY and LAYOUT rows) is here:
 * HOST and JOIN are ROLE, TIME SYNC and MODE are MODE (MODE also changes a linked pair without pairing again),
 * SHARING is the old SESSION row (the share state, stop sharing but stay linked, open it again), PEER VIEW is the
 * old LAYOUT row's OCT+, and LAYOUT and RECOVERY are the same rows. New entries go after the old ones. */
enum { WA_HOST, WA_JOIN, WA_TIME, WA_RETRY, WA_VIEW, WA_EDIT, WA_LAYOUT, WA_RECOVER, WA_AUTO,
       WA_NAME, WA_LEAVE, WA_FORGET, WA_ADVANCED, WA_SHARE, WA_MODE, WA_PEEK };
static const char *const wz_actions[] = {
    "HOST", "JOIN", "TIME SYNC", "RECONNECT", "OVERVIEW", "SESSION EDITOR", "LAYOUT",
    "RECOVERY", "JOIN AT BOOT", "MY NAME", "LEAVE", "FORGET PARTNER", "WIRELESS",
    "SHARING", "MODE", "PEER VIEW"
};
static unsigned wz_actions_for(uint8_t *rows)
{
    unsigned n = 0;
    int active = ws.mode || pair_active || bt_join_wait;
    int saved = !!memcmp(wifi_bond.code, (uint8_t[8]){0}, 8);
    if (active) {
#if WZ_HANDOVER
        rows[n++] = WA_VIEW;
#endif
        if (!bt_time_only()) rows[n++] = WA_SHARE;
        if (ws.mode && !bt_time_only()) rows[n++] = WA_EDIT;
        if (!ble_fml_ready() && pair_guided) rows[n++] = WA_RETRY;
        rows[n++] = WA_MODE;
    } else {
        if (ws_live()) {                            /* linked but not sharing: share again, or change the mode */
            if (!bt_time_only()) rows[n++] = WA_SHARE;
            rows[n++] = WA_MODE;
        }
        if (saved) rows[n++] = WA_RETRY;
        rows[n++] = WA_HOST;
        rows[n++] = WA_JOIN;
        rows[n++] = WA_TIME;
    }
    if ((!active || song.g[G_CLOCK] != CLK_LINK) && !bt_time_only()) rows[n++] = WA_LAYOUT;
    if (ws_layout) rows[n++] = WA_PEEK;
    rows[n++] = WA_RECOVER;                         /* (in TIME SYNC too: the local project's recovery) */
    rows[n++] = WA_NAME;
    rows[n++] = WA_AUTO;
    if (active) rows[n++] = WA_LEAVE;
    else if (saved) rows[n++] = WA_FORGET;
    rows[n++] = WA_ADVANCED;
    return n;
}

static void wz_quit(int forget)
{
    if (ws_file_active()) { bt_say("SAVE IN PROGRESS"); return; }
    bt_session_cancel_wait();
    ws_mode(WS_OFF);
    song.seq_mode = 0;
    if (song.g[G_CLOCK] == CLK_LINK) {
        transport_req = 2;
        song.g[G_CLOCK] = 0;
    }
    session_clock_pinned = 0;
    pair_active = bt_time_peer = 0;
    guide_stop();
    memset(pair_code, 0, sizeof pair_code);
    bt_st.r.set &= ~BT_TIME_ONLY;
    wz_pref.left = 1;
    if (forget) {
        uint8_t blank[7] = {0};
        bt_session_peer(blank, 1);
        memset(&wifi_bond, 0, sizeof wifi_bond);
        bt_st.r.rsv[0] = 0;
    }
    bt_st_save();
    wz_go(WZ_SESSION, 0);
}

static void wz_connect(int join, int time, int retry)
{
    if (bt_session_busy(join) || ws_file_active()) { bt_say("STOP AND FINISH EDIT"); return; }
    if (safe_start || ble_ui_state() == BLE_ST_FAILED) { bt_say("RESTART TO RETRY"); return; }
    bt_session_cancel_wait();
    bt_st.r.set = (bt_st.r.set & ~BT_TIME_ONLY) | (time ? BT_TIME_ONLY : 0);
    bt_session_role(join);
    if (retry) {
        guide_stop();
        memcpy(pair_code, wifi_bond.code, sizeof pair_code);
    }
    if (!join && !time) bt_st.r.rsv[1] = BT_SESSION_HOST_PENDING;
    bt_st_save();
    wz_start_radio();
    wz_go(retry ? WZ_SESSION : WZ_CODE, 0);
}

/* MODE: SESSION or TIME SYNC for a linked pair, without pairing again (K1 steps, OCT+ toggles). It acts on this
 * unit's flag; the peer follows through its hello (bt_time_peer). Not while playing or saving. */
static void wz_mode(int s)
{
    int current = !!(bt_st.r.set & BT_TIME_ONLY);
    if ((s ? s > 0 : !current) == current) return;
    if (transport_busy() || ws_file_active()) { bt_say("STOP FIRST"); return; }
    bt_st.r.set ^= BT_TIME_ONLY;
    bt_st_save();
    bt_fml.next_hello = fm1_ticks();
    bt_session_pending();
}

/* SHARING: K1 left stops sharing or editing (the pending host request and join wait too) and keeps the link, as the
 * radio page's SESSION row did; OCT+ opens the session editor, or shares again over a live link. */
static void wz_share(int s, int ok)
{
    if (s < 0) {
        if (!(ws.mode || bt_st.r.rsv[1] || bt_join_wait)) return;
        bt_session_cancel_wait();
        ws_mode(WS_OFF);
        song.seq_mode = 0;
        ui.force = 1;
    } else if (ok) {
        if (ws.mode) ws_panel_open();
        else if (btp.on && ws_live()) {
            bt_session_cancel_wait();
            bt_session_open(1);
        } else bt_say("CONNECT FM-LINK FIRST");
    }
}

static void wz_session_action(unsigned a, int s, int ok)
{
    if (a == WA_MODE && (s || ok)) {
        uint8_t rows[14];
        wz_mode(s);
        unsigned n = wz_actions_for(rows);          /* (TIME SYNC drops rows: the cursor stays on MODE) */
        for (unsigned i = 0; i < n; ++i)
            if (rows[i] == WA_MODE) wz_sel = (uint8_t)i;
    } else if (a == WA_SHARE && (s < 0 || ok)) {
        wz_share(s, ok);
    } else if (s && a == WA_NAME) {
        wz_pref.name = row_turn(wz_pref.name & 7u, s, 8);
        wz_name_save("");
        bt_fml.next_hello = fm1_ticks();
        bt_st_save();
    } else if (s && a == WA_AUTO) {
        wz_pref.manual = s < 0;
        bt_st_save();
    } else if (s && a == WA_LAYOUT && !ws_file_active()) {
        unsigned layout = bt_step(ws_host_layout(), s, 0, 2);
        if (layout != ws_host_layout()) {
            bt_st.r.set = (bt_st.r.set & ~48u) | ((layout + 1u) << 4);
            bt_st_save();
            if (ws.mode == WS_SHARE) { ws_split_reset(); bt_fml.announce = 1; }
        }
    } else if (ok) switch (a) {
    case WA_HOST: case WA_JOIN: wz_connect(a == WA_JOIN, wz_route == WZ_TIME, 0); break;
    case WA_NAME:
        wz_close();
        ui.menu = 0;
        name_open(NK_DEVICE, 0);
        break;
    case WA_TIME: wz_go(WZ_TIME, 0); break;
    case WA_RETRY:
        if (pair_active) wz_go(WZ_CODE, 0);
        else wz_connect(bt_st.r.rsv[0] == 2, bt_st.r.set & BT_TIME_ONLY, 1);
        break;
#if WZ_HANDOVER
    case WA_VIEW: wz_go(WZ_OVERVIEW, 0); overview_open(); break;
#endif
    case WA_EDIT: ws_panel_open(); break;
    case WA_PEEK:                                   /* hold OCT+ to look at the partner's tracks (ui_input ws_peek) */
        bt_page_close();
        ui.menu = 0;
        home_tracks();
        ws_peek = 1;
        song.seq_mode = 4;
        ui_message("PEER VIEW");
        break;
    case WA_RECOVER:
        if (!ws.pending && ws.menu.op < WS_TURN && !ws.menu.queued) {
            ws.recovery_local = !ws.mode;
            ws.menu.cursor = (ws_cursor_t){song.sel, WS_PROJECT, WS_RECOVER_HOST, 0};
            ws.moving = 0;
            ws_menu_reset();
            ui.menu = 4;
        }
        break;
    case WA_FORGET: wz_go(WZ_FORGET, 0); break;
    case WA_LEAVE: wz_go(WZ_LEAVE, 0); break;
    case WA_ADVANCED: wz_close(); bt_page_open(); break;
    }
}

static void wz_save_delay(void)
{
    if (memcmp(phone_db.last, calibration.id, 6)) { wz_back(); return; }
    ALIGN_TICKS = calibration.ticks;
    ALIGN_MODE = calibration.mode;
    if (phone_db.has_last) {
        unsigned i = 0;
        while (i < 2 && memcmp(wz_pref.delay[i].id, calibration.id, 6)) i++;
        for (; i; i--) wz_pref.delay[i] = wz_pref.delay[i-1];
        memcpy(wz_pref.delay[0].id, calibration.id, 6);
        wz_pref.delay[0].mode = ALIGN_MODE;
        wz_pref.delay[0].ticks = ALIGN_TICKS;
    }
    bt_st_save();
    wz_back();
}

static int wz_analogue_off(void)
{
#if !defined(DRUM_HOST)
    return speaker_mode() == SPEAKER_DIGITAL_ONLY || !dac_target;
#else
    return speaker_mode() == SPEAKER_DIGITAL_ONLY ||
           (speaker_mode() == SPEAKER_MUTE_WITH_BT && headphone_radio_has_media());
#endif
}

static void wz_audio_action(int s, int ok)
{
    if (wz_route == WZ_WARN) {
        if (ok && wz_sel) speaker_set_mode(wz_choice);
        if (ok) wz_back();
        return;
    }
    if (wz_route == WZ_ALIGN) {
        if (align_click) {
            /* The click is an explicit listening aid. Never open a muted
             * analogue path, even if the player asks to delay it. */
            if (ok && wz_sel == 3) {
                align_click = calibration.compare = 0;
                wz_sel = 6;
            } else if (ok && wz_sel == 2) calibration.compare ^= 1;
            else if (wz_sel < 2 && ok) {
                if (wz_analogue_off()) bt_say("ANALOGUE IS OFF");
                else if (!calibration.mode) bt_say("CHOOSE MANUAL OR AUTO");
                else if (wz_sel && !calibration.ticks) bt_say("CANNOT DELAY BLUETOOTH");
                else {
                    calibration.compare = 0;
                    calibration.ticks = clamp(calibration.ticks + (wz_sel ? -1 : 1), 0, ALIGN_MAX);
                }
            }
            return;
        }
        switch (wz_sel) {
        case 0: calibration.mode = bt_step(calibration.mode, s, ok, ALIGN_AUTO); break;
        case 1: case 2:
            if (s) {
                calibration.ticks = clamp(calibration.ticks + s * (wz_sel == 1 ? 5 : 1), 0, ALIGN_MAX);
                calibration.compare = 0;
            }
            break;
        case 3:
            if (ok) { align_click = 2; wz_sel = 0; }
            break;
        case 4:
            if (ok && ws_live()) { align_click = 1; wz_sel = 0; }
            break;
        case 5: if (ok) calibration.compare ^= 1; break;
        case 6: if (ok) wz_save_delay(); break;
        }
        return;
    }
    switch (wz_sel) {
    case 0:
        if (!ok) break;
        wz_choice = speaker_mode();
        wz_return = 0;
        wz_go(WZ_WARN, 0);
        break;
    case 1: fx_lowcut = settings.lowcut = bt_step(settings.lowcut, s, ok, 2); break;
    case 2: fx_usb_fixed = settings.usbfix = bt_step(settings.usbfix, s, ok, 1); break;
    case 3:
        wz_pref.guard = bt_step(fx_peak_guard, s, ok, 1);
        master_guard_set(wz_pref.guard);
        bt_st_save();
        break;
    case 4:
        if (!ok) break;
        calibration.mode = ALIGN_MODE <= ALIGN_AUTO ? ALIGN_MODE : 0;
        calibration.ticks = ALIGN_TICKS <= ALIGN_MAX ? ALIGN_TICKS : 0;
        calibration.compare = 0;
        memcpy(calibration.id, phone_db.last, 6);
        calibration.active = 1;
        wz_return = wz_sel;
        wz_go(WZ_ALIGN, 0);
        break;
    }
}

static void wz_input(uint32_t pressed)
{
    if (wz_route == WZ_PHONES) { phones_input(pressed); return; }
    if (wz_route == WZ_MIXER) { desk_input(pressed); return; }
#if FELUCCA_FLASH
    if (wz_route == WZ_PROJECTS) { projects_input(pressed); return; }
#endif
#if WZ_HANDOVER
    if (wz_route == WZ_OVERVIEW) { overview_input(pressed); return; }
#endif
    int back = (pressed >> panel.btn[B_OCTDN]) & 1u;
    int ok = (pressed >> panel.btn[B_OCTUP]) & 1u;
    int move = panel_enc(EN_SELECT), s = panel_enc(EN_K1);
    if (wz_route == WZ_CODE) {
        if (ble_fml_ready() || !pair_guided) { wz_go(WZ_SESSION, 0); return; }
        guide_input(move, ok, back);
        if (move || ok || back) ui.force = 1;
        return;
    }
    if (back) { wz_back(); return; }
    if (!move && !s && !ok) return;
    uint8_t rows[14];
    unsigned count = wz_route == WZ_SESSION ? wz_actions_for(rows) :
        wz_route == WZ_OUTPUT ? 5 : wz_route == WZ_ALIGN ? (align_click ? 4 : 7) : wz_route == WZ_DISPLAY || wz_route == WZ_CONTROLS ? 3 : 2;
    wz_sel = row_turn(wz_sel < count ? wz_sel : 0, move, count);
    if (!s && !ok) return;
    ui.force = 1;
    switch (wz_route) {
    case WZ_DISPLAY:
        if (!wz_sel) wz_pref.dim = wz_dim = bt_step(wz_dim, s, ok, 2);
        else if (wz_sel == 1) wz_pref.motion = wz_motion = bt_step(wz_motion, s, ok, 2);
        else wz_pref.no_resume = !bt_step(!wz_pref.no_resume, s, ok, 1);
        bt_st_save();
        break;
    case WZ_CONTROLS: {
        uint32_t *setting = !wz_sel ? &settings.perfpage : wz_sel == 1 ? &settings.zoom : &settings.accel;
        *setting = bt_step(*setting, s, ok, 1);
        break;
    }
    case WZ_SESSION: wz_session_action(rows[wz_sel], s, ok); break;
    case WZ_TIME: if (ok) wz_connect(wz_sel, 1, 0); break;
    case WZ_LEAVE: case WZ_FORGET:
        if (ok && wz_sel) wz_quit(wz_route == WZ_FORGET);
        else if (ok) wz_back();
        break;
    case WZ_WARN:
        if (s) { wz_choice = bt_step(wz_choice, s, 0, SPEAKER_DIGITAL_ONLY); wz_sel = 0; }
        else if (ok) wz_audio_action(0, 1);
        break;
    default: wz_audio_action(s, ok); break;
    }
}

static void wz_draw(void)
{
    if (wz_route == WZ_PHONES) { phones_draw(); return; }
    if (wz_route == WZ_MIXER) { desk_draw(); return; }
#if FELUCCA_FLASH
    if (wz_route == WZ_PROJECTS) { projects_draw(); return; }
#endif
#if WZ_HANDOVER
    if (wz_route == WZ_OVERVIEW) { overview_draw(); return; }
#endif
    static const char *const outputs[] = {"MUTE WITH BT", "PLAY WITH BT", "DIGITAL ONLY"};
    static const char *const modes[] = {"OFF", "MANUAL", "AUTO"};
    const char *rows[14] = {0}, *values[14] = {0};
    const char *title = "SESSION", *status = "CHOOSE A ROLE", *hint = "OCT+ OPEN   OCT- BACK";
    unsigned count = 2;
    char code[22], delay[8], current[8], saved[] = "SLOT A   VAR 1   TRACK 1";
    int online = ws_live();
    if (wz_route == WZ_CODE && (ble_fml_ready() || !pair_guided)) wz_go(WZ_SESSION, 0);
    if (align_click == 1 && !online) align_click = 0;
    uint32_t sig = wz_route + 16u * (online + 2u * ws.mode + 8u * replica.ready + 16u * bt_time_only() +
        32u * pair_active + 64u * headphone_radio_has_media() + 128u * wz_peer_name + 1024u * ble_fml_ready() +
        2048u * (btp.msg_t != 0) + 4096u * live.active + 8192u * align_click + 32768u * ws_layout);
    if (wz_route == WZ_SESSION) {
        sig = str_hash(sig, wz_player_name(1)) ^ ((bt_st.r.set & BT_TIME_ONLY) << 22) ^ (bt_time_peer << 29);   /* (MODE) */
        if (ws.mode == WS_EDIT) {
            status = ws_local_label();
            if (!replica.blocked && !replica.ready)
                status = replica.part >= RP_SAMPLE && replica.part < RP_PROJECT ?
                    "GUEST / SYNCING SAMPLES" : "GUEST / SYNCING PROJECT";
            else if (!replica.blocked && replica.ready && !replica.warming &&
                     bt_fml.off_ok && !(bt_fml.l_playing && !song.playing))
                status = "GUEST  /  READY";
            sig = str_hash(sig, status);
        }
    }
    if (wz_route == WZ_ALIGN) {
        if (!calibration.active) { wz_back(); bt_say("CHECK NEW HEADSET"); return; }
        sig ^= output_delay() * 7919u + !!song.playing + 2u * wz_analogue_off() + 4u * (align_peer & 1u);
    }
    if (wz_route == WZ_CODE) sig ^= fm1_ms >> 8;  /* Guided pairing: wz_list repaints changed rows only. */
    sig ^= wz_sel * 2654435761u;
    if (btp.msg_t) btp.msg_t--;
    if (!ui.force && sig == wz_sig) return;
    wz_sig = sig;
    switch (wz_route) {
    case WZ_DISPLAY:
        count = 3;
        title = "DISPLAY"; status = "LCD COLOUR SCALING";
        rows[0] = "DISPLAY DIM"; values[0] = !wz_dim ? "OFF" : wz_dim == 1 ? "25%" : "50%";
        rows[1] = "MOTION"; values[1] = !wz_motion ? "FULL" : wz_motion == 1 ? "REDUCED" : "OFF";
        rows[2] = "RESUME VIEW"; values[2] = wz_pref.no_resume ? "OFF" : "ON";
        hint = "K1 CHANGE   OCT- BACK";
        break;
    case WZ_CONTROLS:
        count = 3;
        title = "CONTROLS"; status = "LOCAL PANEL";
        rows[0] = "PERFORM"; values[0] = settings.perfpage ? "PAGE" : "HOLD";
        rows[1] = "ZOOM"; values[1] = settings.zoom ? "ON" : "OFF";
        rows[2] = "ACCEL"; values[2] = settings.accel ? "ON" : "OFF";
        hint = "K1 CHANGE   OCT- BACK";
        break;
    case WZ_RESUME:
        title = "PROJECT RECOVERY";
        saved[5] = ss_resume_slot() < 4 ? 'A' + ss_resume_slot() : '-';
        saved[13] = '1' + ss_resume_variation();
        saved[23] = '1' + ss_resume_track();
        status = saved;
        rows[0] = "RESUME RECOVERED PROJECT";
        rows[1] = "KEEP STARTUP VERSION";
        hint = "SEL CHOOSE   OCT+ CONFIRM";
        break;
    case WZ_SESSION: {
        uint8_t actions[14];
        count = wz_actions_for(actions);
        if (wz_sel >= count) wz_sel = 0;
        if (online) status = bt_time_only() ? "TIME SYNC  /  LINKED" :
            ws.mode == WS_EDIT ? status :
            ws.mode == WS_SHARE ? (live.active ? "HOST  /  READY" : "HOST  /  SHARING") : "LINKED";
        else if (pair_active || ws.mode) status = "WAITING FOR PARTNER";
        for (unsigned i = 0; i < count; ++i) {
            unsigned a = actions[i];
            rows[i] = wz_actions[a];
            if (a == WA_RETRY && pair_active) rows[i] = "PAIRING";
            if (a == WA_VIEW && online) values[i] = wz_player_name(1);
            if (a == WA_NAME) values[i] = wz_player_name(0);
            if (a == WA_AUTO) values[i] = wz_pref.manual ? "OFF" : "ON";
            if (a == WA_LAYOUT) values[i] = !ws_host_layout() ? "SHARED" : ws_host_layout() == 1 ? "1-4 / 5-8" : "5-8 / 1-4";
            if (a == WA_SHARE) values[i] = ws.mode == WS_SHARE ? "SHARING" : ws.mode == WS_EDIT ? "EDITING" : "SOLO";
            if (a == WA_MODE)
                values[i] = bt_st.r.set & BT_TIME_ONLY ? "TIME SYNC" : bt_time_peer ? "PEER SYNC" : "SESSION";
        }
        unsigned a = actions[wz_sel];
        if (a == WA_SHARE) hint = ws.mode ? "K1< STOP   OCT+ EDITOR" : "OCT+ OPEN SESSION";
        if (a == WA_MODE) hint = "K1 CHANGE   OCT- BACK";
        if (a == WA_PEEK) hint = "HOLD OCT+ TO LOOK";
        if (a == WA_HOST) {
            int slot = proj_loaded();
            if (slot < 0) status = "SHARE UNSAVED PROJECT";
            else {
                str_cpy(code, "SHARE SLOT A", sizeof code);
                code[11] = (char)('A' + slot);
                if (slot_dirty((unsigned)slot) || live_globals_edited()) str_append(code, " + EDITS", sizeof code);
                status = code;
            }
            hint = "OCT+ SHARE WORKING COPY";
        }
        if (a == WA_LAYOUT) hint = "K1 CHANGE   OCT- BACK";
        if (a == WA_AUTO) hint = "K1 AUTO JOIN ON POWER UP";
        if (a == WA_NAME) hint = "K1 PICK   OCT+ TYPE NAME";
        break;
    }
    case WZ_CODE: {
        unsigned shown;
        count = guide_draw(&title, &status, rows, values, &hint, &shown);
        wz_sel = (uint8_t)shown;
        break;
    }
    case WZ_TIME:
        title = "TIME SYNC";
        status = "SEPARATE PROJECTS";
        rows[0] = "HOST"; rows[1] = "JOIN";
        hint = "SHARE TEMPO AND TRANSPORT";
        break;
    case WZ_LEAVE: case WZ_FORGET:
        title = wz_route == WZ_LEAVE ? "LEAVE SESSION?" : "FORGET PARTNER?";
        status = "HEADPHONES STAY PAIRED";
        rows[0] = "CANCEL"; rows[1] = wz_route == WZ_LEAVE ? "LEAVE" : "FORGET";
        break;
    case WZ_WARN:
        title = "SPEAKER AND JACK";
        status = outputs[wz_choice];
        rows[0] = "CANCEL"; rows[1] = "APPLY ROUTE";
        values[1] = wz_choice == SPEAKER_DIGITAL_ONLY ? "SILENT" : "MASTER LOW!";
        hint = "K1 ROUTE  SEL  OCT+ OK";
        break;
    case WZ_ALIGN:
        if (align_click) {
            title = align_click == 2 ? "LOCAL CLICK" : "SHARED CLICK";
            status = !song.playing ? "CLICK NEEDS PLAYBACK" :
                wz_analogue_off() ? "ANALOGUE IS OFF" :
                !calibration.mode ? "DELAY MODE IS OFF" :
                calibration.mode == ALIGN_AUTO && !(align_peer & 1u) && !headphone_radio_has_media() ?
                "AUTO WAITING FOR BT" : "WHICH ARRIVES FIRST?";
            count = 4;
            rows[0] = "ANALOGUE EARLY"; values[0] = "+5 MS";
            rows[1] = "BT EARLY"; values[1] = "-5 MS";
            rows[2] = "COMPARE"; values[2] = calibration.compare ? "ORIGINAL" : "NEW";
            rows[3] = "STOP CLICK";
            fmt_int(delay, (output_delay() * 1000u + FS/2) / FS);
            str_append(delay, " MS", sizeof delay);
            values[3] = wz_analogue_off() ? "MUTED" : delay;
            hint = wz_sel < 2 ? "OCT+ STEP    OCT- CANCEL" : "OCT+ OK     OCT- CANCEL";
            break;
        }
        title = "MONITOR ALIGNMENT";
        status = output_delay() ? "DELAY ON / SHORTER ECHO" : "LOWER MASTER BEFORE CLICK";
        if (!wz_sel && phone_db.has_last) {
            if (!memcmp(phone_card.peer.addr, calibration.id, 6))
                bt_name(code, phone_card.peer.label, sizeof code);
            else code[0] = 0;
            if (!code[0]) {
                str_cpy(code, "HEADSET ", sizeof code);
                ph_suffix(code + 8, calibration.id);
            }
            status = code;
        }
        count = 7;
        rows[0] = "MODE"; values[0] = modes[calibration.mode];
        rows[1] = "COARSE 25 MS"; rows[2] = "FINE 5 MS";
        fmt_int(delay, calibration.ticks * 5);
        values[1] = delay;
        fmt_int(current, (output_delay() * 1000u + FS/2) / FS);
        values[2] = current;
        rows[3] = "LOCAL CLICK"; values[3] = align_click == 2 ? "ON" : "OFF";
        rows[4] = "SHARED CLICK"; values[4] = !online ? "OFFLINE" : align_click == 1 ? "ON" : "OFF";
        rows[5] = "COMPARE"; values[5] = calibration.compare ? "ORIGINAL" : "NEW";
        rows[6] = phone_db.has_last ? "SAVE FOR HEADSET" : "SAVE LOCALLY";
        if (wz_sel == 0) hint = "K1 MODE   OCT- CANCEL";
        else if (wz_sel < 3) hint = "JACK EARLY? K1 ADD DELAY";
        else if (wz_sel < 5) hint = "LOW MASTER   OCT+ CLICK";
        else if (wz_sel == 5) hint = "OCT+ HEAR OLD / NEW";
        else hint = "OCT+ SAVE   OCT- CANCEL";
        break;
    default:
        title = "AUDIO OUTPUT";
        status = speaker_mode() == SPEAKER_DIGITAL_ONLY ? "USB + BT / ANALOGUE OFF" :
            speaker_mode() == SPEAKER_MUTE_WITH_BT && headphone_radio_has_media() ?
            "BT LOST: SPEAKER RETURNS" : "ANALOGUE ENABLED";
        count = 5;
        rows[0] = "ROUTE"; values[0] = outputs[speaker_mode()];
        rows[1] = "SPEAKER EQ"; values[1] = SPK_EQ[settings.lowcut % 3u];
        rows[2] = "USB LEVEL"; values[2] = settings.usbfix ? "FIXED" : "MASTER";
        rows[3] = "LIMITER"; values[3] = fx_peak_guard ? "PEAK GUARD" : "CLASSIC";
        rows[4] = "MONITOR ALIGNMENT";
        hint = "K1 EDIT  OCT+ OK  OCT- UP";
        break;
    }
    if (btp.msg_t) status = btp.msg;
    wz_list(title, status, rows, values, count, wz_sel, hint);
}

/* A device label is cosmetic. Pairing and restored ownership always use the
 * authenticated peer, regardless of duplicate or changing display names. */
static void wz_name_save(const char *s)
{
    name_set(wz_pref.label, s);
    wz_announce_label = 1;
    bt_st_save();
}

static void wz_restore_view(int guest)
{
    if (wz_pref.no_resume || !wz_pref.has_view) return;
    unsigned t = wz_pref.track;
    if (t >= NTRK || !ws_local_track(t)) { home_tracks(); return; }
    track_select(t);
    /* The guest uses the native TRACKS view and session editor. Do not
     * reopen a host-only editing page or any saved transient dialog. */
    if (guest) home_tracks();
    else if (wz_pref.home) home_screen();
    else if (wz_pref.page < NPAGES && !page_hidden(wz_pref.page)) {
        ui.page = wz_pref.page;
        ui.home = 0;
        ui.fam_last[cur_fam()] = ui.page;
        page_entered();
    } else home_tracks();
}

static void wz_personal_frame(void)
{
    static uint32_t stable, last, candidate;
    static uint8_t boot_done, joined, connected;
    guide_frame();
    if (safe_start || UI_RESTORING() || ss_resume_pending()) return;
    if (!ws_live()) {
        wz_peer_label[0] = wz_peer_name = connected = 0;
    } else {
        if (!connected) { connected = 1; wz_announce_label = !!wz_pref.label[0]; }
        if (wz_announce_label || (wz_pref.label[0] && fm1_ms - wz_label_at > 5000u)) {
            uint8_t p[NAME_LEN + 2u] = {0xe7, 1};
            memcpy(p + 2, wz_pref.label, NAME_LEN);
            if (ble_fml_send(p, sizeof p)) { wz_label_at = fm1_ms; wz_announce_label = 0; }
        }
    }
    if (ui.menu || ui.confirm || name_on() || pl_on() || ui.tools || ui.mute || ui.layer || ui.cue_map) return;
    if (!boot_done) {
        boot_done = 1;
        if (!ws.mode) wz_restore_view(0);
    }
    if (!ws_guest_active()) joined = 0;
    else if (!joined) {
        if (!replica.ready) return;
        joined = 1;
        wz_restore_view(1);
    }
    if (wz_pref.no_resume || transport_busy() || ws_file_active() || !flash_ok) return;
    uint32_t view = 1u | ui.page << 1 | song.sel << 10 | ui.home << 14;
    if (candidate != view) { candidate = view; stable = fm1_ms; return; }
    if (fm1_ms - stable < 5000u || (last && fm1_ms - last < 60000u)) return;
    if (wz_pref.has_view && wz_pref.home == ui.home && wz_pref.page == ui.page && wz_pref.track == song.sel) return;
    wz_pref.home = ui.home;
    wz_pref.track = song.sel;
    wz_pref.page = ui.page;
    wz_pref.has_view = 1;
    last = fm1_ms;
    bt_st_save();
}

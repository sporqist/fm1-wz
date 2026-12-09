/* SPDX-License-Identifier: GPL-3.0-only
 * BLE MIDI: 2026 DEADACTIVE
 * Drum machine fork: 2026 DEADACTIVE */
/* FELUCCA_BLE (felucca.c includes it after ble/ble_core.h, bt_set.c, bt_midi.c, bt_fml.c and bt_devs.c; ui_menu.c
 * declares its entry points): the Bluetooth page, MENU > BLUETOOTH, ui.menu 3, in Hortator's own look (spec 2026-10-10
 * Ã‚Â§2) with felucca-ble's rows and behaviour (its docs/superpowers/specs/2026-10-22-bt-devices-design.md 5.1). A state
 * line (and the last error), the rows BLUETOOTH, AUTOSTART, ROLE (HOST, DEVICE), MODE (AUTO, SMC DAW, MIDI, FM-LINK)
 * and RECONNECT (AUTO, FAST, SLOW: bt_set.c bt_set_slow), then (HOST) the saved devices, a line each (a dot when
 * connected, a ring when not, its name, CTRL or FM-1, ON / NEAR / AWAY), and + ADD A DEVICE. SELECT moves, KNOB 1
 * changes the row, OCT+ acts, OCT- back to the menu. On a device line KNOB 1 left asks FORGET <name>? on the state line
 * (OCT+ yes, OCT- no) and OCT+ uses it now (the first of its kind); + ADD A DEVICE opens the scan list of nearby
 * devices not saved (BLE-MIDI ones first), found in BT_ADD_MS, then kept as they are: OCT+ saves and connects one,
 * OCT- goes back (NOTHING FOUND: OCT+ scans again). ROLE DEVICE: the FM-1 is the BLE-MIDI device a host connects to;
 * no device lines then.
 * BLUETOOTH ON is the only call of ble_user_start in the core (gate 3: tools/check_ble_boot.py TRIGGERS has
 * bt_page_on); it is off at every power-on unless AUTOSTART is on: then bt_autostart turns it on once, 5 s after
 * power-on, from ui_input (gate 3 CALLERS), after a clean boot only. AUTOSTART and MODE (but FM-LINK) are saved with
 * the settings when the menu closes (btset); ROLE, RECONNECT, FM-LINK and the saved devices at once (bt_set.c's
 * store). Main loop only.
 * The Wi-Fi edition (WZ_WIFI_SESSION) has no page here: MENU > HEADPHONES (wz_phones.c) carries BLUETOOTH and AUTOSTART, the
 * headphones row, volume and routes are there and under AUDIO OUTPUT, and the session rows are SESSION's (wz_panel.c).
 * Its BLE unit scans and advertises for nothing (ble.c: the session link is Wi-Fi, pairing is wz_pairing.c), so it has no
 * saved-device lines and no ADD list. BLUETOOTH there is still the radio's one switch: the headphones and the session
 * link both need it on (ble_ui_want gates wz_wifi_service). */
#if FELUCCA_HEADPHONE_AUDIO
#include "ble/headphone_radio.h"
#endif
#if WZ_WIFI_SESSION
#define BT_DEVICES 0                                /* (no saved-device lines and no ADD list on this page) */
enum { BTR_ON, BTR_AUTO, BTR_PHONES, BTR_VOLUME, BTR_SPEAKER, BTR_ALIGN, BTR_DELAY, BT_SET_ROWS };
#define BTR_HOME BTR_ON                             /* (the cursor's row after a session or pairing page) */
static const char *const BT_NAME[BT_SET_ROWS] = {"BLUETOOTH", "AUTOSTART", "HEADPHONES", "BT VOL", "SPEAKER",
                                                 "AUDIO SYNC", "DELAY MS"};
#else
#define BT_DEVICES 1
enum { BTR_ON, BTR_AUTO, BTR_ROLE, BTR_MODE, BTR_RATE, BTR_SESSION,
#if FELUCCA_HEADPHONE_AUDIO
       BTR_PHONES, BTR_VOLUME, BTR_SPEAKER, BTR_RECOVER, BTR_LAYOUT, BTR_ALIGN, BTR_DELAY,
#endif
       BT_SET_ROWS };
#define BTR_HOME BTR_SESSION
static const char *const BT_NAME[BT_SET_ROWS] = {"BLUETOOTH", "AUTOSTART", "ROLE", "MODE", "RECONNECT", "SESSION",
#if FELUCCA_HEADPHONE_AUDIO
       "HEADPHONES", "BT VOL", "SPEAKER", "RECOVERY", "LAYOUT", "AUDIO SYNC", "DELAY MS",
#endif
};
#endif
#define BT_SHOW 8u                                  /* the ADD list's lines (the scan keeps 12) */
#define BT_ADD_MS 8000u                             /* the ADD list's scan, then the list stays */
#define BT_VIS 9u                                   /* rows in view (the cursor scrolls them) */
#if WZ_WIFI_SESSION
/* The v1 MENU's look (wz_panel.c wz_list): the page in a window, rows 14 px apart, the state line under the tab. Band y
 * is screen y - 17. */
#define BT_Y0 49                                    /* band y of the first row; the state line at 23, the error at 35 */
#define BT_DY 14
#define BT_ST_X 14
#define BT_ST_Y 23
#define BT_ERR_Y 35
#define BT_KEYS_Y 179
#else
#define BT_Y0 40                                    /* band y of the first row; the state line at 2, the error at 18 */
#define BT_DY 16
#define BT_ST_X 4
#define BT_ST_Y 2
#define BT_ERR_Y 18
#define BT_KEYS_Y 196
#endif
#define BT_VX 106                                   /* leave a gap after HEADPHONES */
#define BT_LABEL 15u                                /* a device line's name: 15 characters (x 26..146) */
#if WZ_WIFI_SESSION
#define BT_HELP_Y 150                               /* the row's help lines (BLUETOOTH's), above the key hints */
#define BT_FOOT_Y 148u                              /* the band redrawn when the key hints or the help change */
#define BT_FOOT_H 50u
#else
#define BT_FOOT_Y 190u
#define BT_FOOT_H 24u
#endif
static const char *const BT_MODE_N[4] = {"AUTO", "SMC DAW", "MIDI", "FM-LINK"};
static const char *const BT_RATE_N[3] = {"AUTO", "FAST", "SLOW"};
static struct {
    uint8_t on;                                     /* BLUETOOTH ON (not saved) */
    uint8_t sel, top;                               /* the cursor (a row), the first row in view */
    uint8_t confirm;                                /* FORGET asked for saved device confirm - 1 (0: none) */
    uint8_t add, asel, atop, an;                    /* the ADD list open, its cursor, its first in view, its devices */
    uint8_t msg_t;                                  /* frames the page's message stays in the head */
    const char *msg;
    uint32_t add_t0;                                /* the ADD list's scan start (BT_ADD_MS: then it stays) */
#if BT_DEVICES
    ble_ui_dev_t adev[BT_SHOW];                     /* the ADD list as drawn: a pick takes these */
#endif
    uint32_t sig;
    uint8_t drawn_cursor, drawn_keys;
} btp;

#if WZ_WIFI_SESSION
/* JL_RAND->R64L, as used by the WL82 SDK crypto toolbox. */
#ifndef WZ_PAIR_RANDOM
#include "fm1_random.h"
#define WZ_PAIR_RANDOM() fm1_random_word()
#endif
static uint8_t pair_code[8], pair_active, pair_guided;
static uint8_t wz_route, wz_radio_request;
static void wz_connect(int join, int time, int retry);
static void guide_start(void);
static void wz_input(uint32_t pressed);
static void wz_draw(void);
static void wz_personal_frame(void);
static void wz_close(void);
static void wz_open(unsigned which);
static void wz_guest_enter(void);
#endif
static void bt_say(const char *s)
{
    btp.msg = s;
    btp.msg_t = 40;
}
static uint32_t bt_role(void) { bt_set_t s; bt_set_get(&s); return s.role; }   /* 1: ROLE DEVICE */
static uint32_t bt_page_rows(void) { return !BT_DEVICES || bt_role() ? BT_SET_ROWS : BT_SET_ROWS + bt_devs_n() + 1u; }

/* the top bar's Bluetooth icon (ui_draw.c draw_head): 0 none (Bluetooth off), 1 struck (on, nothing linked:
 * searching, reconnecting, the device role waiting), 2 lit (a link up) */
static uint32_t bt_head_icon(void)
{
    ble_ui_slot_t x;
    uint32_t i, st = ble_ui_state();
    if (!btp.on)
        return 0;
#if FELUCCA_HEADPHONE_AUDIO
    if (ws_live() && (bt_time_only() ? (bt_fml.role == FML_LEADER || bt_fml.off_ok)
                                    : ws.mode == WS_SHARE ? live.active : replica.ready))
        return 2u + ((fm1_ms >> 9) & 1u);
#endif
    if (st == BLE_ST_SUBSCRIBED || st == BLE_ST_RECEIVING)
        return 2;
    for (i = 0; i < 2u; i++)
        if (ble_ui_slot(i, &x) && x.st == BLE_LS_UP)
            return 2;
    return 1;
}

/* a name as the screen can show it: the font's characters only (a device's name is any bytes), n - 1 at most */
static void bt_name(char *o, const char *s, uint32_t n)
{
    uint32_t i;
    for (i = 0; i + 1u < n && s[i]; i++)
        o[i] = s[i] >= 0x20 && s[i] < 0x7F ? s[i] : '?';
    o[i] = 0;
}
static char *bt_hex2(char *o, uint8_t v)
{
    static const char H[] = "0123456789ABCDEF";
    *o++ = H[v >> 4];
    *o++ = H[v & 15u];
    return o;
}
/* a saved device's line text (24 B): its name; an FM-1 (they all say Felucca FM-1) FM-1 and its address' last four
 * hex digits, most significant first, as `ble list` shows the address; no name yet (carried over from the first
 * Bluetooth page, bt_st_load): DEVICE and the same four digits */
static void bt_dev_label(const bt_dev_t *d, char *o)
{
    if (d->kind == BT_KIND_FM1 || !d->name[0]) {
        str_cpy(o, d->kind == BT_KIND_FM1 ? "FM-1 " : "DEVICE ", 24);
        *bt_hex2(bt_hex2(o + str_len(o), d->addr[1]), d->addr[0]) = 0;
    } else {
        bt_name(o, d->name, BT_LABEL + 1u);
    }
}
static const char *bt_dev_value(int st) { return st == 2 ? "ON" : st ? "NEAR" : "AWAY"; }

static void bt_state_text(char *o)                  /* the state line (40 B; 29 characters shown) */
{
    uint32_t st = ble_ui_state(), code, n, i;
    const char *e = ble_ui_err(&code);
    char t[24];
    bt_dev_t d;
    if (btp.confirm && bt_devs_get(btp.confirm - 1u, &d)) {
        bt_dev_label(&d, t);
        str_cpy(o, "FORGET ", 40);
        str_cpy(o + 7, t, 32);
        str_append(o, "?", 40);
    } else if (st == BLE_ST_FAILED) {
        str_cpy(o, "FAILED ", 40);
        str_cpy(o + 7, e, 33);
    } else if (st == BLE_ST_STARTING) {
        str_cpy(o, "STARTING", 40);
    } else if (!btp.on || st == BLE_ST_OFF) {
        str_cpy(o, "OFF", 40);
    } else if (!BT_DEVICES) {                       /* the Wi-Fi edition: nothing scans or advertises, the radio is on */
        str_cpy(o, "RADIO ON", 40);
    } else if (st == BLE_ST_ADVERTISING) {
#if FELUCCA_HEADPHONE_AUDIO
        str_cpy(o, "WAITING FOR FM-1", 40);
#else
        str_cpy(o, "WAITING FOR A HOST", 40);
#endif
    } else if (st == BLE_ST_SUBSCRIBED || st == BLE_ST_RECEIVING) {   /* the device role: its host */
        str_cpy(o, "CONNECTED ", 40);
        if (ble_ui_conn_name(t))
            t[23] = 0, bt_name(o + 10, t, 30);
    } else if (btp.add) {                           /* its scan's seconds left, then what it found */
        n = BT_ADD_MS - (fm1_ms - btp.add_t0);
        if ((int32_t)n > 0) {
            str_cpy(o, "SCANNING ", 40);
            fmt_int(o + 9, (int32_t)((n + 999u) / 1000u));
            str_append(o, " S", 40);
        } else {
            str_cpy(o, btp.an ? "ADD: PICK A DEVICE" : "NOTHING FOUND", 40);
        }
    } else if (!bt_devs_n()) {
        str_cpy(o, "ON, NO DEVICE SAVED", 40);
    } else {
        for (i = 0, n = 0; i < 2u; i++) {
            ble_ui_slot_t x;
            n += ble_ui_slot(i, &x) && x.st == BLE_LS_UP;
        }
        if (n) {
            str_cpy(o, "ON, ", 40);
            fmt_int(o + 4, (int32_t)n);
            str_append(o, " CONNECTED", 40);
        } else {
            str_cpy(o, "ON, SEARCHING", 40);
        }
    }
    o[29] = 0;
}

/* the ADD list: the BLE unit's scan list without the saved devices, BLE-MIDI devices first, each part by signal, the
 * first BT_SHOW; the cursor kept on the device it was on (the list re-sorts as signals change); after BT_ADD_MS it
 * stays as it is */
#if BT_DEVICES
static int bt_saved(const uint8_t a[6])
{
    bt_dev_t d;
    uint32_t i;
    for (i = 0; bt_devs_get(i, &d); i++)
        if (!memcmp(d.addr, a, 6))
            return 1;
    return 0;
}
static void bt_add_list(void)
{
    ble_ui_dev_t d;
    uint8_t was[6];
    uint32_t i, k, pass, n = ble_ui_devs(), had = btp.asel < btp.an;
    if (fm1_ms - btp.add_t0 >= BT_ADD_MS)
        return;                                     /* (its scan is over: the list stays as it is) */
    if (had)
        memcpy(was, btp.adev[btp.asel].addr, 6);
    btp.an = 0;
    for (pass = 0; pass < 2u; pass++)
        for (i = 0; i < n; i++) {
            if (!ble_ui_dev(i, &d) || (d.midi != 0) != (pass == 0u) || bt_saved(d.addr) || btp.an >= BT_SHOW)
                continue;
            d.name[sizeof d.name - 1u] = 0;
#if FELUCCA_HEADPHONE_AUDIO
            if (bt_dev_kind(d.name) != BT_KIND_FM1)
                continue;
#endif
            btp.adev[btp.an++] = d;
        }
    for (k = 0; had && k < btp.an; k++)
        if (!memcmp(btp.adev[k].addr, was, 6))
            btp.asel = (uint8_t)k;
    if (btp.asel >= btp.an)
        btp.asel = btp.an ? (uint8_t)(btp.an - 1u) : 0u;
}
#endif
static void bt_add_close(void) { btp.add = 0; }

/* BLUETOOTH ON: links wanted, the role handed over, the stack started if it is not (the user's trigger: the only
 * call of ble_user_start in the core, gate 3; from the page's input and bt_autostart only); the saved devices are the
 * targets (bt_devs_frame) */
__attribute__((noinline)) static void bt_page_on(void)
{
    if (safe_start) {
        bt_say("NOT IN SAFE START");
        return;
    }
    if (ble_ui_state() == BLE_ST_FAILED) {          /* the stack cannot stop: only a power cycle starts it again */
        bt_say("POWER OFF AND ON TO RETRY");
        return;
    }
    if (btp.on)
        return;
#if FELUCCA_HEADPHONE_AUDIO
    headphone_radio_enable();
    bt_st_load();
    if (!transport_busy() &&
#if WZ_WIFI_SESSION
        (pair_active || (!wz_pref.left && !wz_pref.manual)) &&
#endif
        (bt_st.r.rsv[0] == 1 || bt_st.r.rsv[0] == 2)) {
        song.g[G_CLOCK] = bt_st.r.rsv[0] == 2 ? CLK_LINK : 0;
        session_clock_pinned = 1;
    }
#endif
    btp.on = 1;
    ble_ui_role((int)bt_role());                    /* (applied once the stack is up and idle) */
#if WZ_WIFI_SESSION
    if (!pair_active && !wz_pref.manual && !wz_pref.left &&
        memcmp(wifi_bond.code, (uint8_t[8]){0}, 8)) {
        memcpy(pair_code, wifi_bond.code, sizeof pair_code);
        pair_active = 1;
        ble_ui_role(bt_st.r.rsv[0] == 1);
    }
#endif
    ble_ui_want(1);
    if (ble_ui_state() == BLE_ST_OFF)
        ble_user_start();
}

/* BLUETOOTH OFF: the session left, the headphones stopped, the links no longer wanted (the page's row, and the Wi-Fi
 * edition's HEADPHONES page) */
static void bt_page_off(void)
{
    if (!btp.on)
        return;
    ws_mode(WS_OFF);
#if FELUCCA_HEADPHONE_AUDIO
    bt_session_cancel_wait();
    headphone_radio_stop();
#endif
    btp.on = 0;
    ble_ui_want(0);
}

/* AUTOSTART ON: BLUETOOTH ON once, 5 s after power-on (fm1_ms: the UI has run by then), as if chosen on the page.
 * Called every UI frame from ui_input only, never from the boot (felucca_init, drum_boot_init), the service hook or an
 * ISR (gate 3: CALLERS). Not in safe start, nor while OCT- + OCT+ are held (UPDATE MODE's count); nothing when
 * Bluetooth was started by hand before (or the stack is not OFF). Skipped, BT AUTOSTART SKIPPED in the top bar once,
 * after a boot that was not clean (bt_boot_clean: the last one failed in its first 30 s, where AUTOSTART's start
 * runs, or a hang reset the FM-1), so a Bluetooth start that crashes or hangs is not tried again by itself and the way
 * to UBOOT and the updater stays clear; BLUETOOTH ON by hand still starts it */
#ifndef BT_BOOT_CLEAN
#define BT_BOOT_CLEAN() (!bootguard.failed && !(fm1_boot.p3_rst & 4u))   /* (main.c bootguard; WDT: fm1_sys.h) */
#endif
static uint8_t bt_auto_done;                        /* the 5 s point passed (.bss: 0 at power-on) */
static uint8_t bt_boot_clean;                       /* bt_service's first pass: BT_BOOT_CLEAN (bootguard is cleared at
                                                     * 30 s) */
#if FELUCCA_HEADPHONE_AUDIO
/* A pending USB Host survives a cable swap. A manual Join choice accepts a
 * first offer in this boot; later boots require a confirmed peer identity. */
enum { BT_JOIN_NONE, BT_JOIN_SELECTED, BT_JOIN_OFFER };
static uint8_t bt_usb_wake, bt_join_wait, bt_join_addr[7];
static void bt_session_cancel_wait(void)
{
    bt_join_wait = bt_usb_wake = 0;
    bt_st_load();
    if (bt_st.r.rsv[1]) {
        bt_st.r.rsv[1] = 0;
        bt_st_save();
    }
}

#if WZ_WIFI_SESSION

int core_wifi_code(uint8_t out[8])
{
    if (!pair_active || pair_guided == 1) return 0;
    memcpy(out, pair_code, sizeof pair_code);
    return 1;
}
void core_wifi_paired(void)
{
    if (memcmp(wifi_bond.code, pair_code, sizeof pair_code)) {
        memcpy(wifi_bond.code, pair_code, sizeof pair_code);
        bt_st_save();
    }
}
#endif

static void bt_session_role(int join)
{
    song.g[G_CLOCK] = join ? CLK_LINK : 0;
    session_clock_pinned = 1;
    ble_ui_role(!join);
#if WZ_WIFI_SESSION
    bt_devs_page(0);
    btp.sel = BTR_HOME;
    pair_active = 1;
    if (wz_pref.left) { wz_pref.left = 0; bt_st_save(); }
    memset(pair_code, 0, sizeof pair_code);
    guide_start();                                  /* nobody types a code: wz_pairing.c */
#else
    bt_devs_page(join);
#endif
    btp.top = 0;
    bt_st_load();
    bt_join_wait = join ? BT_JOIN_OFFER : BT_JOIN_NONE;
    if (bt_st.r.rsv[0] != 1 + join) {
        bt_st.r.rsv[0] = (uint8_t)(1 + join);
        bt_st_save();
    }
    ui.force = 1;
}

static int bt_session_busy(int join)
{
    if (safe_start || UI_RESTORING() || ui.confirm) return 1;
    if (!join) return transport_busy();
    if (name_on() || pl_on() || chain_busy() || cue.q_slot || cue.q_var) return 1;
    return transport_busy() && !(song.g[G_CLOCK] == CLK_LINK && bt_fml.role == FML_FOLLOWER &&
                                 bt_fml.l_valid && bt_fml.l_playing && ws_live());
}

static int ws_guest_active(void) { return ws.mode == WS_EDIT; }

static int ws_panel_open(void)
{
    if (!ws.mode) return 0;
    if (ws.pending || ws.menu.op >= WS_TURN || ws.menu.queued) {
        ui_message("WAIT FOR EDIT");
        return 0;
    }
    if (ui.menu == 3u) settings_save();
    bt_devs_page(0);
    btp.sel = BTR_HOME;
    ws.track = ws.menu.cursor.track;
    ws.bank = ws.panel_bank;
    ws_menu_reset();
    song.seq_mode = 4;
    ui.menu = 4;
    ui.force = 1;
    return 1;
}

static void bt_session_open(int editor)
{
    int join = song.g[G_CLOCK] == CLK_LINK;
    if (bt_time_only()) {
        bt_say("TIME SYNC ONLY");
        return;
    }
    if (join && bt_session_busy(1)) {
        bt_say("STOP AND FINISH EDIT");
        return;
    }
    if (join && ui.menu && ui.menu != 4u) settings_save();
    ws_mode(join ? WS_EDIT : WS_SHARE);
    if (!join && bt_st.r.rsv[1] == BT_SESSION_REMEMBERED) bt_fml.announce = 1;
    if (join) {
        bt_offer = BT_OFFER_USED;
        bt_join_wait = 0;
        bt_devs_page(0);
#if WZ_WIFI_SESSION
        wz_guest_enter();
#else
        ws_native_enter();
#endif
    }
    if (editor) ws_panel_open();
}

#if WZ_WIFI_SESSION
/* A bonded guest that was EDITING (its session remembered, bt_st rsv[1]) and relinks, after a restart of either unit
 * or a link loss, waits up to BT_REJOIN_MS for its host's share offer, quiet and stopped (bt_fml.c bt_rejoin), and
 * then joins as before (bt_session_pending). With no offer by then the host is no longer sharing: the guest says so
 * and is SOLO (its own project and transport on the host's clock); the session stays remembered, so it still joins
 * once the host shares again while it is stopped. A guest that was SOLO (rsv[1] none) or in TIME SYNC (the MODE flag)
 * comes back as that. Hardware, 2026-12-08: a remembered guest that did not rejoin stayed quiet with its PLAY
 * swallowed for as long as the link lasted. */
enum { BT_REJOIN_MS = 8000 };
static uint8_t bt_rejoin_done;                       /* this link's wait is over: joined, or SOLO said */
static uint32_t bt_rejoin_at;
static void bt_session_rejoin(void)
{
    int guest = btp.on && bt_st.r.rsv[1] == BT_SESSION_REMEMBERED && song.g[G_CLOCK] == CLK_LINK && !bt_time_only();
    if (!guest || !ws_live() || ws.mode) {
        bt_rejoin_done = (uint8_t)(guest && ws_live());
        bt_rejoin = 0;
        return;
    }
    if (bt_rejoin_done) return;
    if (!bt_rejoin) {
        bt_rejoin_at = fm1_ms;
        bt_rejoin = 1;
        return;
    }
    if (fm1_ms - bt_rejoin_at < BT_REJOIN_MS) return;
    bt_rejoin = 0;
    bt_rejoin_done = 1;
    ui_message(bt_offer ? "SOLO UNTIL STOPPED" : "HOST NOT SHARING: SOLO");
    ui.force = 1;
}
#endif

static void bt_session_pending(void)
{
#if WZ_WIFI_SESSION
    bt_session_rejoin();
    if (ss_resume_pending()) return;
#endif
    if (bt_time_only()) {
        if (ws.mode && !ws_file_active()) {
            ws_mode(WS_OFF);
            song.seq_mode = 0;
            if (ui.menu == 4u) {
                ui.menu = 0;
                home_tracks();
            }
        }
        return;
    }
    unsigned intent = bt_st.r.rsv[1];
    if (!btp.on || (ws.mode && intent == BT_SESSION_REMEMBERED) || !ws_live()) return;
    uint8_t id[7];
    if (ws.mode) {
        /* Commit only after the pair has actually shared the project. An
         * interrupted initial USB Host request remains pending. */
        if ((ws.mode == WS_EDIT ? replica.ready : live.active) && ble_fml_peer(id)) {
            bt_session_peer(id, 1);
            bt_st.r.rsv[0] = ws.mode == WS_EDIT ? 2 : 1;
            bt_st.r.rsv[1] = BT_SESSION_REMEMBERED;
            bt_st_save();
        }
        return;
    }
    int remembered = intent == BT_SESSION_REMEMBERED;
#if WZ_WIFI_SESSION
    /* The link is sealed with the bond: it can only be the partner the session was shared with. (The saved address
     * is the Bluetooth edition's check; a pairing with someone else clears the remembered session, wz_connect.) */
    if (remembered && !ble_fml_peer(id)) return;
    /* A SOLO guest playing its own project is not pulled into the host's by an offer: it rejoins once stopped. */
    if (remembered && song.g[G_CLOCK] == CLK_LINK && !bt_rejoin && transport_busy()) return;
#else
    if (remembered && (!ble_fml_peer(id) || !bt_session_matches(id, id[6]))) return;
#endif
    if (song.g[G_CLOCK] == CLK_LINK && !ble_ui_role_now() && !bt_session_busy(1) &&
        (bt_offer == BT_OFFER || (remembered && bt_offer == BT_OFFER_USED)) &&
        (remembered || bt_join_wait == BT_JOIN_OFFER ||
         (bt_join_wait == BT_JOIN_SELECTED && ble_fml_peer(id) && !memcmp(id, bt_join_addr, sizeof id)))) {
        bt_session_open(ui.menu == 4u);
    } else if (song.g[G_CLOCK] != CLK_LINK && ble_ui_role_now() &&
               ((intent == BT_SESSION_HOST_PENDING && !bt_session_busy(0)) ||
                (remembered && !safe_start && !UI_RESTORING() && !ui.confirm))) {
        bt_session_open(0);
    }
}
#endif
__attribute__((noinline)) static void bt_autostart(void)
{
    bt_set_t s;
    int user_request = 0;
    uint32_t both = (1u << panel.btn[B_OCTDN]) | (1u << panel.btn[B_OCTUP]);
    if (bt_auto_done || fm1_ms < 5000u)
        return;
    bt_auto_done = 1;
    bt_set_get(&s);
#if FELUCCA_HEADPHONE_AUDIO
    user_request = bt_usb_wake;
    bt_usb_wake = 0;
    s.autostart |= user_request || (bt_st.r.set & BT_TIME_ONLY) || bt_st.r.rsv[1] == BT_SESSION_HOST_PENDING || bt_st.r.rsv[1] == BT_SESSION_REMEMBERED;
#endif
    if (!s.autostart || safe_start || btp.on || ble_ui_state() != BLE_ST_OFF || (fm1_in.buttons & both) == both)
        return;
    /* A fresh console request has the same authority as pressing BLUETOOTH
     * ON. The saved host request after a reboot is still unattended. */
    if (!bt_boot_clean && !user_request) {
        ui_message("BT AUTOSTART SKIPPED");
        return;
    }
    bt_page_on();
}

static void bt_page_open(void)                      /* MENU > BLUETOOTH, OCT+ */
{
    ui.menu = 3;
    btp.sel = btp.top = btp.confirm = 0;
    bt_add_close();
    bt_devs_page(BT_DEVICES && !bt_role());         /* (HOST: scan while the page is open: its ON / NEAR / AWAY; the Wi-Fi
                                                     * edition has no saved devices to show) */
    ui.force = 1;
}

static void bt_page_close(void)                     /* OCT- or HOME held: the page's scan and list end */
{
#if WZ_WIFI_SESSION
    wz_close();
#endif
#if FELUCCA_HEADPHONE_AUDIO
    align_click = 0;
#else
    if (ws.mode == WS_EDIT)
        ws_mode(WS_OFF);
#endif
    btp.confirm = 0;
    btp.msg_t = 0;
    bt_add_close();
    bt_devs_page(0);
}

static uint32_t bt_step(uint32_t v, int32_t s, uint32_t ok, uint32_t max)   /* a knob steps, stops at the ends; OCT+
                                                                             * wraps */
{
    return s > 0 ? (v < max ? v + 1u : max) : s < 0 ? (v ? v - 1u : 0u) : ok ? (v < max ? v + 1u : 0u) : v;
}

static void bt_page_input(uint32_t pressed)
{
#if WZ_WIFI_SESSION
    if (wz_route) {
        wz_input(pressed);
        if (wz_radio_request) {
            wz_radio_request = 0;
            bt_page_on();
        }
        return;
    }
    wz_open(MI_SESSION);                            /* (no page of its own: the radio's switches are on HEADPHONES) */
    return;
#endif
    uint32_t ok = (pressed >> panel.btn[B_OCTUP]) & 1u, back = (pressed >> panel.btn[B_OCTDN]) & 1u;
    uint32_t rows = bt_page_rows(), st = ble_ui_state(), k, n = bt_devs_n();
    int32_t s, sel;
    bt_set_t set;
    sel = panel_enc(EN_SELECT);
    s = panel_enc(EN_K1);
    if (BT_DEVICES && btp.add) {                    /* the ADD list: SELECT moves, OCT+ adds, OCT- back */
        if (sel && btp.an)
            btp.asel = (uint8_t)row_turn(btp.asel, sel, btp.an);
        if (back) {
            bt_add_close();
        } else if (ok && !btp.an) {
            btp.add_t0 = fm1_ms;                    /* (nothing found: OCT+ scans again) */
#if BT_DEVICES
        } else if (ok && btp.asel < btp.an) {
            const ble_ui_dev_t *a = &btp.adev[btp.asel];
            bt_dev_t d;
            memset(&d, 0, sizeof d);
            memcpy(d.addr, a->addr, 6);
            d.type = a->type & 1u;
            d.kind = (uint8_t)bt_dev_kind(a->name);
            bt_name(d.name, a->name, sizeof d.name);
            bt_devs_add(&d);                        /* (first of its kind: bt_devs_frame connects it) */
            bt_add_close();
            btp.sel = BT_SET_ROWS;                  /* on its line */
#endif
        }
        return;
    }
    if (BT_DEVICES && btp.confirm) {                /* FORGET <name>?: OCT+ yes, OCT- no; a knob or SELECT no */
        if (!ok && !back && !s && !sel)
            return;                                 /* (called every frame: waits for an answer) */
        k = btp.confirm - 1u;
        btp.confirm = 0;
        if (ok)
            bt_devs_forget(k);
        if (btp.sel >= bt_page_rows())
            btp.sel = (uint8_t)(bt_page_rows() - 1u);
        return;
    }
    if (back) {
        bt_page_close();
        ui.menu = 1;
        ui.force = 1;
        return;
    }
    if (sel)                                        /* one row per detent, wrapping */
        btp.sel = (uint8_t)row_turn(btp.sel, sel, (int)rows);
#if FELUCCA_HEADPHONE_AUDIO
    if (btp.sel != BTR_DELAY) align_click = 0;
#endif
    switch (btp.sel) {
#if FELUCCA_HEADPHONE_AUDIO
#if !WZ_WIFI_SESSION                                /* (the Wi-Fi edition: SESSION's LAYOUT, PEER VIEW, RECOVERY) */
    case BTR_LAYOUT:
        if (ok && ws_layout) {
            bt_page_close();
            ui.menu = 0;
            home_tracks();
            ws_peek = 1;
            song.seq_mode = 4;
            ui_message("PEER VIEW");
        } else if (s && song.g[G_CLOCK] != CLK_LINK && !ws_file_active()) {
            unsigned n = bt_step(ws_host_layout(), s, 0, 2);
            if (n != ws_host_layout()) {
                bt_st.r.set = (bt_st.r.set & ~48u) | ((n + 1u) << 4);
                bt_st_save();
                if (ws.mode == WS_SHARE) {
                    ws_split_reset();
                    bt_fml.announce = 1;
                }
            }
        }
        break;
    case BTR_RECOVER:
        if (ok && !ws.pending && ws.menu.op < WS_TURN && !ws.menu.queued) {
            ws.recovery_local = !ws.mode;
            ws.menu.cursor = (ws_cursor_t){song.sel, WS_PROJECT, WS_RECOVER_HOST, 0};
            ws.moving = 0;
            ws_menu_reset();
            ui.menu = 4;
            ui.force = 1;
        }
        break;
#endif
    case BTR_PHONES:
        if (btp.on)
            headphone_radio_select(s, ok);
        else if (ok)
            bt_say("TURN BLUETOOTH ON");
        break;
    case BTR_VOLUME:
        if (btp.on && s)
            headphone_radio_volume(s);
        break;
    case BTR_ALIGN:
        if (s || ok) {
            ALIGN_MODE = (uint8_t)bt_step(ALIGN_MODE, s, ok, ALIGN_AUTO);
            bt_st_save();
        }
        break;
    case BTR_DELAY:
        if (ok) align_click ^= 1;
        if (s) {
            ALIGN_TICKS = (uint8_t)clamp(ALIGN_TICKS + s, 0, ALIGN_MAX);
            bt_st_save();
        }
        break;
    case BTR_SPEAKER:
        speaker_set_mode(bt_step(speaker_mode(), s, ok, SPEAKER_DIGITAL_ONLY));
        break;
#endif
#if !WZ_WIFI_SESSION                                /* (the Wi-Fi edition: SESSION's SHARING row) */
    case BTR_SESSION:
#if FELUCCA_HEADPHONE_AUDIO
        if (s < 0 && (ws.mode || bt_st.r.rsv[1] || bt_join_wait)) {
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
#else
        if (ok) {
            if (ws.mode)
                ws_mode(WS_OFF);
            else if (btp.on && ws_live()) {
                ws_mode(song.g[G_CLOCK] == CLK_LINK ? WS_EDIT : WS_SHARE);
                if (ws.mode == WS_EDIT) {
                    bt_devs_page(0);
                    song.seq_mode = 4;
                    ui.menu = 4;
                    ui.force = 1;
                }
            } else bt_say("CONNECT FM-LINK FIRST");
        }
#endif
        break;
#endif
    case BTR_ON:                                   /* BLUETOOTH: KNOB 1 right ON, left OFF; OCT+ toggles */
        if (s > 0 || (ok && !btp.on)) {
            bt_page_on();
        } else if (s < 0 || ok) {
            bt_page_off();
        }
        break;
    case BTR_AUTO:                                  /* AUTOSTART: KNOB 1 right ON, left OFF; OCT+ toggles. Saved
                                                     * when the menu closes (menu_close), as MODE; acts at power-on */
        bt_set_get(&set);
        set.autostart = (uint8_t)(s > 0 ? 1u : s < 0 ? 0u : ok ? !set.autostart : set.autostart);
        bt_set_put(&set);
        break;
#if !WZ_WIFI_SESSION                                /* (the Wi-Fi edition: SESSION's HOST and JOIN, MODE) */
    case BTR_ROLE:                                  /* ROLE: KNOB 1 right DEVICE, left HOST; OCT+ toggles; saved */
#if FELUCCA_HEADPHONE_AUDIO
        if (ok || s) {
            if (ws.mode) bt_say("CLOSE SESSION FIRST");
            else if (bt_session_busy(s > 0 && song.g[G_CLOCK] == CLK_LINK)) bt_say("STOP TO CHANGE ROLE");
            else {
                int join = s ? s > 0 : song.g[G_CLOCK] != CLK_LINK;
                bt_session_cancel_wait();
                bt_session_role(join);
                if (join && bt_offer == BT_OFFER_USED) bt_offer = BT_OFFER;
            }
        }
        break;
#else
        bt_set_get(&set);
        k = s > 0 ? 1u : s < 0 ? 0u : ok ? !set.role : set.role;
        if (k != set.role) {
            ws_mode(WS_OFF);
            set.role = (uint8_t)k;
            bt_set_put(&set);
            ble_ui_role((int)k);                    /* (the BLE unit ends its links, a scan or advertising, then
                                                     * switches) */
            bt_devs_page(!k);
            btp.top = 0;
        }
        break;
#endif
    case BTR_MODE:                                  /* MODE, RECONNECT: KNOB 1 steps, stops at the ends; OCT+ wraps */
    case BTR_RATE:
#if FELUCCA_HEADPHONE_AUDIO
        if (btp.sel == BTR_MODE) {
            int current = !!(bt_st.r.set & BT_TIME_ONLY);
            if ((ok || s) && (s ? s > 0 : !current) != current) {
                if (transport_busy() || ws_file_active()) bt_say("STOP FIRST");
                else {
                    bt_st.r.set ^= BT_TIME_ONLY;
                    bt_st_save();
                    bt_fml.next_hello = fm1_ticks();
                    bt_session_pending();
                }
            }
            break;
        }
#endif
        bt_set_get(&set);
        if (btp.sel == BTR_MODE)
            set.mode = (uint8_t)bt_step(set.mode, s, ok, BT_MODE_LINK);
        else
            set.rate = (uint8_t)bt_step(set.rate, s, ok, BT_RATE_SLOW);
        bt_set_put(&set);
        break;
#endif
    default:
        if (!BT_DEVICES)
            break;
        k = btp.sel - BT_SET_ROWS;
        if (k == n) {                               /* + ADD A DEVICE */
            if (ok && st == BLE_ST_FAILED)
                bt_say("POWER OFF AND ON TO RETRY");
            else if (ok && !btp.on)
                bt_say("BLUETOOTH IS OFF");
            else if (ok) {
                btp.add = 1;
                btp.asel = btp.atop = btp.an = 0;
                btp.add_t0 = fm1_ms;
            }
        } else if (s < 0) {                         /* a device: KNOB 1 left asks FORGET */
            btp.confirm = (uint8_t)(k + 1u);
        } else if (ok) {                            /* OCT+: use it now (around, not linked) */
            int at = bt_devs_state(k);
            if (at == 1)
                bt_devs_use(k);
            else
                bt_say(at ? "CONNECTED" : "NOT AROUND");
        }
        break;
    }
}

static int32_t bt_session_lights(void)
{
    if (btp.sel != BTR_HOME || !ws.mode)
        return -1;
    if (ws.menu.cursor.section)
        return 0;
    return ws.valid || ws.pending ? ws.view.mask : 0;
}

static void bt_session_keys(uint32_t notes)
{
    uint16_t bits = 0;
    if (!notes || !ws.mode || !ws_live())
        return;
    if ((!ws.valid && !ws.pending) || fm1_ms - ws.heard >= 1000u) {
        bt_say("WAIT FOR GRID");
        return;
    }
    for (unsigned i = 0; i < ws.view.count; i++)
        if (notes & (1u << STEP_KEY[i]))
            bits |= (uint16_t)(1u << i);
    if (ws.pending) ws.queued_steps ^= bits;
    else if (bits) {
        ws_refresh();
        ws.pending = bits;
    }
}

static uint32_t bt_hash(uint32_t h, const void *p, uint32_t n)
{
    const uint8_t *b = p;
    while (n--)
        h = (h ^ *b++) * 16777619u;
    return h;
}

#include "bt_session_panel.c"

/* one line at band y: its label at x (a dot or a ring before it: dot 2 connected, 1 saved, 0 none), a tag, its value
 * at the right; the cursor's line inverted */
static void bt_line(int32_t y, int sel, const char *label, const char *tag, const char *value, int dot, int dim)
{
    uint16_t pen = sel ? C_BG : C_INK;
    int32_t x = 14;
    if (sel)
        cv_ink(2, y - 2, 236, 14);
    if (dot) {
        if (dot > 1)
            cv_rect(14, y + 1, 8, 8, pen);
        else
            cv_frame(14, y + 1, 8, 8, pen);
        x = 26;
    }
    md_label(x, y, label, pen);
    if (dim)                                        /* (unavailable: dithered, as the old SCAN) */
        cv_dither(x, y, md_width(label), 10, sel ? C_INK : C_BG);
    if (tag)
        md_label(150, y, tag, pen);
    if (value[0])
        md_label(234 - md_width(value), y, value, pen);
}

/* the key hints at y: (key, action) pairs */
static void bt_keys(const char *const *k, uint32_t n)
{
    uint32_t i;
    int32_t x = 4;
    for (i = 0; i < n; i++)
        x = cv_keycap(x, BT_KEYS_Y, k[2u * i], k[2u * i + 1u], C_INK) + 8;
}

/* the page; drawn again when its signature changes: the state line, the last error, the rows, the saved devices'
 * lines and states, the ADD list, the cursor, the head's message, the palette */
static void bt_page_draw(void)
{
#if WZ_WIFI_SESSION
    if (wz_route) { wz_draw(); return; }
    wz_open(MI_SESSION);
    return;
#endif
    static const char *const KEYS[] = {"SEL", "", "OCT+", "OK", "OCT-", "BACK"};
    static const char *const DKEYS[] = {"K1", "FORGET", "OCT+", "USE", "OCT-", "BACK"};
    static const char *const AKEYS[] = {"SEL", "", "OCT+", "ADD", "OCT-", "BACK"};
    static const char *const CKEYS[] = {"OCT+", "YES", "OCT-", "NO"};
#if FELUCCA_HEADPHONE_AUDIO
#if !WZ_WIFI_SESSION
    static const char *const SKEYS[] = {"K1<", "LEAVE", "OCT+", "OPEN", "OCT-", "BACK"};
    static const char *const LKEYS[] = {"K1", "HOST", "OCT+", "PEEK", "OCT-", "BACK"};
#endif
    static const char *const PKEYS[] = {"K1", "PICK", "OCT+", "OK", "OCT-", "BACK"};
    static const char *const SYNC_NAMES[] = {"OFF", "MANUAL", "AUTO"};
    static const char *const DELAY_KEYS[] = {"K1", "MS", "OCT+", "CLICK", "OCT-", "BACK"};
    static const char *const SPEAKER_NAMES[] = {"MUTE WITH BT", "PLAY WITH BT", "DIGITAL ONLY"};
#endif
    char st[40], err[24], lb[24], t[8];
#if WZ_WIFI_SESSION
    const char *title = "WIRELESS", *e, *const *keys = KEYS;
#else
    const char *title = "BLUETOOTH", *e, *const *keys = KEYS;
#endif
    uint32_t code, sbt = ble_ui_state(), i, pass, h, n, rows, nk = 3;
    uint8_t ds[BT_NDEV];
    bt_set_t set;
    bt_dev_t d;
    int scan_ok;
#if BT_DEVICES
    if (btp.add)
        bt_add_list();
#endif
    bt_set_get(&set);
    n = BT_DEVICES && !set.role ? bt_devs_n() : 0u;
    rows = bt_page_rows();
    if (btp.sel >= rows)                            /* (a device forgotten, the role changed) */
        btp.sel = (uint8_t)(rows - 1u);
    if (btp.sel < btp.top)
        btp.top = btp.sel;
    else if (btp.sel >= btp.top + BT_VIS)
        btp.top = (uint8_t)(btp.sel - BT_VIS + 1u);
    if (btp.asel < btp.atop)
        btp.atop = btp.asel;
    else if (btp.asel >= btp.atop + BT_VIS)
        btp.atop = (uint8_t)(btp.asel - BT_VIS + 1u);
    for (i = 0; i < n; i++)
        ds[i] = (uint8_t)bt_devs_state(i);
    bt_state_text(st);
    err[0] = 0;                                     /* the last error, under the state line (FAILED: on it) */
    e = ble_ui_err(&code);
    if (btp.on && sbt != BLE_ST_FAILED && e[0] && !btp.confirm) {
        str_cpy(err, e, 20);
        if (code && str_len(err) < 15u) {            /* DISCONNECTED 0x08 */
            uint32_t k = str_len(err);
            err[k] = ' ', err[k + 1] = '0', err[k + 2] = 'x';
            *bt_hex2(err + k + 3, (uint8_t)code) = 0;
        }
    }
    if (btp.msg_t)                                  /* messages: the page's, else the top bar's (BT CONNECTED ...) */
        btp.msg_t--, title = btp.msg;
    else if (ui.msg_t)
        ui.msg_t--, title = ui.msg;
    scan_ok = btp.on && sbt != BLE_ST_FAILED;
    if (BT_DEVICES && btp.confirm)
        keys = CKEYS, nk = 2;
    else if (BT_DEVICES && btp.add)
        keys = AKEYS;
#if FELUCCA_HEADPHONE_AUDIO
#if !WZ_WIFI_SESSION
    else if (btp.sel == BTR_SESSION && ws.mode)
        keys = SKEYS;
    else if (btp.sel == BTR_LAYOUT && ws_layout)
        keys = LKEYS;
#endif
    else if (btp.sel == BTR_DELAY)
        keys = DELAY_KEYS;
    else if (btp.sel == BTR_PHONES)
        keys = PKEYS;
#endif
    else if (btp.sel >= BT_SET_ROWS && btp.sel - BT_SET_ROWS < n)
        keys = DKEYS;
    h = bt_hash(2166136261u, st, str_len(st));
    h = bt_hash(h, err, str_len(err));
    h = bt_hash(h, title, str_len(title));
    h = bt_hash(h, &set, sizeof set);
    h = bt_hash(h, ds, n);
#if FELUCCA_HEADPHONE_AUDIO
    const char *phones = btp.on ? headphone_radio_label() : "OFF";
    char delay[12] = "CLICK ";
    fmt_int(delay + 6, ALIGN_TICKS * 5);
    unsigned applied = align_frames != 0;
    h ^= (applied << 23) | (ALIGN_TICKS << 1) | (ALIGN_MODE << 7) | align_click;
    int vol = btp.on ? headphone_radio_volume(0) : -2;
    if (vol >= 0)
        fmt_int(t, vol);
    h ^= (uint32_t)(vol + 2) << 16;
    h = bt_hash(h ^ (uint32_t)song.g[G_CLOCK], phones, str_len(phones));
#if WZ_WIFI_SESSION
    h ^= speaker_mode() << 9;
#else
    unsigned layout = song.g[G_CLOCK] == CLK_LINK ? ws_layout : ws_host_layout();
    h ^= (speaker_mode() << 9) | (layout << 12) | ((bt_st.r.set & BT_TIME_ONLY) << 10) | (bt_time_peer << 17);
#endif
#endif
    h = bt_hash(h, bt_st.r.dev, sizeof bt_st.r.dev);
#if BT_DEVICES
    for (i = 0; btp.add && i < btp.an; i++) {
        const ble_ui_dev_t *a = &btp.adev[i];
        h = bt_hash(h, a->addr, sizeof a->addr);
        h = bt_hash(h, a->name, str_len(a->name) + 1);
        h = (h ^ a->midi ^ ((uint32_t)(uint8_t)a->rssi << 8)) * 16777619u;
    }
#endif
    if (btp.add && !btp.an)
        h ^= (fm1_ms - btp.add_t0 >= BT_ADD_MS);
    {
        uint32_t v[3] = {btp.on | (uint32_t)btp.top << 16 | (uint32_t)btp.confirm << 24,
                         btp.add | (uint32_t)btp.atop << 16 | (uint32_t)btp.an << 24,
                         settings.palette | (uint32_t)scan_ok << 16 | (uint32_t)ws.mode << 24};
        h = bt_hash(h, v, sizeof v);
    }
    unsigned cursor = btp.add ? btp.asel - btp.atop : btp.sel - btp.top;
#if WZ_WIFI_SESSION
    /* the footer and the help lines above it are drawn again when the cursor reaches or leaves a row that has either */
    unsigned key_group = btp.sel == BTR_ON ? 6 : keys == PKEYS ? 3 : keys == DELAY_KEYS ? 5 : 0;
#else
    unsigned key_group = keys == DKEYS ? 1 : 0;
#if FELUCCA_HEADPHONE_AUDIO
    if (keys == SKEYS) key_group = 2;
    if (keys == PKEYS) key_group = 3;
    if (keys == LKEYS) key_group = 4;
#endif
#endif
    unsigned old_cursor = btp.drawn_cursor;
    int rows_only = !ui.force && h == btp.sig;
    int new_keys = key_group != btp.drawn_keys;
    if (rows_only && old_cursor == cursor && !new_keys)
        return;
    btp.sig = h;
    btp.drawn_cursor = (uint8_t)cursor;
    btp.drawn_keys = (uint8_t)key_group;
    if (!rows_only) {
#if WZ_WIFI_SESSION
        int forced = ui.force;
        ui.force = 1;
        draw_head();
        ui.force = forced;
#else
        cv_begin(240, H_HEAD, panel_cyan());
        md_bg(6, 3, title);
        cv_blit(0, Y_HEAD);
#endif
    }
    for (pass = 0; pass < (rows_only && new_keys ? 3u : 2u); pass++) {
        uint32_t y0 = H_HEAD + pass * 124u, hh = pass ? 240u - H_HEAD - 124u : 124u;
        if (rows_only) {
            y0 = H_HEAD + 1 + (pass == 2 ? BT_FOOT_Y : BT_Y0 + (pass ? cursor : old_cursor) * BT_DY - 2);
            hh = pass == 2 ? BT_FOOT_H : 14u;
        }
        cv_begin_at(240, hh, y0, C_BG);
        cv_oy = -(int32_t)(y0 - H_HEAD - 1u);       /* (rows from the old origin, H_HEAD + 1) */
        cv_ink(0, -1, 1, 240);
        cv_ink(239, -1, 1, 240);
        cv_ink(0, 238 - H_HEAD, 240, 1);
#if WZ_WIFI_SESSION
        cv_popup(6, 11, 228, 186, title, C_INK, C_BG);
        cv_wz_background(91, 39);
#endif
        md_ink(BT_ST_X, BT_ST_Y, st);
        if (sbt != BLE_ST_FAILED && !btp.confirm)   /* (the state not FAILED, no question: dithered) */
            cv_dither(BT_ST_X, BT_ST_Y, md_width(st), 10, C_BG);
        md_label(BT_ST_X, BT_ERR_Y, err, neon_theme() ? NEON_ACCENTS.error : C_INK);
#if !WZ_WIFI_SESSION
        if (pass == 0 && md_width(st) <= 194 && md_width(err) <= 194)
            cv_wz_initials(202, 8, multicolour ? accents->secondary : C_INK);
        cv_hdot(1, 238, 36, C_INK);
#endif
#if BT_DEVICES
        if (btp.add) {                              /* the ADD list over the rows: a device a line, BLE-MIDI tagged */
            if (!btp.an)
                cv_wz_background(130, 89);
            for (i = btp.atop; i < btp.an && i < btp.atop + BT_VIS; i++) {
                const ble_ui_dev_t *a = &btp.adev[i];
                int32_t y = BT_Y0 + (int32_t)(i - btp.atop) * BT_DY;
                if (a->name[0])
                    bt_name(lb, a->name, BT_LABEL + 1u);
                else
                    *bt_hex2(bt_hex2(bt_hex2(lb, a->addr[5]), a->addr[4]), a->addr[3]) = 0;
                fmt_int(t, a->rssi);
                bt_line(y, i == btp.asel, lb, a->midi ? "MIDI" : 0, t, 0, 0);
            }
            if (!btp.an)
                md_ink(14, BT_Y0 + 2 * BT_DY, fm1_ms - btp.add_t0 < BT_ADD_MS ? "LOOKING FOR DEVICES..." :
                        "OCT+: SCAN AGAIN");
        } else
#endif
        {
            for (i = btp.top; i < rows && i < btp.top + BT_VIS; i++) {
                int32_t y = BT_Y0 + (int32_t)(i - btp.top) * BT_DY;
                int sel = i == btp.sel;
                if (i < BT_SET_ROWS) {
#if WZ_WIFI_SESSION
                    const char *v = i == BTR_ON ? (btp.on ? "ON" : "OFF") : i == BTR_AUTO ? (set.autostart ? "ON" : "OFF")
                                  : i == BTR_PHONES ? phones
                                  : i == BTR_VOLUME ? (vol == -2 ? "N/A" : vol < 0 ? "K1 SET" : t)
                                  : i == BTR_ALIGN ? (ALIGN_MODE == ALIGN_AUTO && applied ? "AUTO ON" :
                                      SYNC_NAMES[ALIGN_MODE <= ALIGN_AUTO ? ALIGN_MODE : 0])
                                  : i == BTR_DELAY ? delay + (align_click ? 0 : 6)
                                  : SPEAKER_NAMES[speaker_mode()];
#else
                    const char *v = i == BTR_ON ? (btp.on ? "ON" : "OFF") : i == BTR_AUTO ? (set.autostart ? "ON" : "OFF")
#if FELUCCA_HEADPHONE_AUDIO
                                  : i == BTR_ROLE ? (song.g[G_CLOCK] == CLK_LINK ? "JOIN" : "HOST")
#else
                                  : i == BTR_ROLE ? (set.role ? "DEVICE" : "HOST")
#endif
#if FELUCCA_HEADPHONE_AUDIO
                                  : i == BTR_MODE ? (bt_st.r.set & BT_TIME_ONLY ? "TIME SYNC" : bt_time_peer ? "PEER SYNC" : "SESSION")
                                  : i == BTR_SESSION && bt_time_only() ? "CLOCK ONLY"
#else
                                  : i == BTR_MODE ? BT_MODE_N[set.mode & 3u]
#endif
                                  : i == BTR_RATE ? BT_RATE_N[set.rate % 3u]
#if FELUCCA_HEADPHONE_AUDIO
                                  : i == BTR_PHONES ? phones
                                  : i == BTR_VOLUME ? (vol == -2 ? "N/A" : vol < 0 ? "K1 SET" : t)
                                  : i == BTR_ALIGN ? (ALIGN_MODE == ALIGN_AUTO && applied ? "AUTO ON" :
                                      SYNC_NAMES[ALIGN_MODE <= ALIGN_AUTO ? ALIGN_MODE : 0])
                                  : i == BTR_DELAY ? delay + (align_click ? 0 : 6)
                                  : i == BTR_SPEAKER ? SPEAKER_NAMES[speaker_mode()]
                                  : i == BTR_RECOVER ? "TO SLOT"
                                  : i == BTR_LAYOUT ? (song.g[G_CLOCK] == CLK_LINK && !ws.mode ? "BY HOST" :
                                      !layout ? "SHARED" : ((layout == 2) ^ (ws.mode == WS_EDIT)) ? "SPLIT 5-8" : "SPLIT 1-4")
#endif
                                  : ws.mode == WS_SHARE ? "SHARING" : ws.mode == WS_EDIT ? "EDITING" : "SOLO";
#endif
                    uint16_t pen = sel ? C_BG : C_INK;
#if WZ_WIFI_SESSION
                    if (sel)
                        cv_rect(10, y - 2, 216, 14, panel_pink());
                    md_label(14, y, BT_NAME[i], pen);
                    md_fit(lb, v, sizeof lb, 195 - md_width(BT_NAME[i]));
                    md_label(221 - md_width(lb), y, lb, pen);
#else
                    if (sel)
                        cv_rect(2, y - 2, 236, 14, panel_pink());
                    md_label(14, y, BT_NAME[i], pen);
                    md_fit(lb, v, sizeof lb, 235 - BT_VX);
                    md_label(BT_VX, y, lb, pen);
#endif
                } else if (BT_DEVICES && i - BT_SET_ROWS < n && bt_devs_get(i - BT_SET_ROWS, &d)) {
                    uint32_t k = i - BT_SET_ROWS;
                    bt_dev_label(&d, lb);
                    bt_line(y, sel, lb, d.kind == BT_KIND_FM1 ? "FM-1" : "CTRL", bt_dev_value(ds[k]), ds[k] == 2 ? 2 : 1, 0);
                } else if (BT_DEVICES) {
                    bt_line(y, sel, "+ ADD A DEVICE", 0, "SCAN", 0, !scan_ok);
                }
            }
#if WZ_WIFI_SESSION
            if (btp.sel == BTR_ON) {                /* the one switch of the radio: what it carries (not only headphones) */
                md_ink(14, BT_HELP_Y, "THE RADIO FOR HEADPHONES");
                md_ink(14, BT_HELP_Y + 12, "AND THE SESSION LINK");
            }
#endif
        }
        bt_keys(keys, nk);
        cv_oy = 0;
        cv_blit(0, y0);
    }
}

#if WZ_WIFI_SESSION
/* The session link came up in the other role than this unit claimed (wifi/wz_link.c: the two units' saved roles
 * disagreed, so one yielded): take that role as HOST or JOIN would, keeping the bond, the mode and the partner, so the
 * host shares and the guest syncs as after any relink. Saved, so the next relink claims it firmly. */
static void bt_session_adopt(int join)
{
    if (ws.mode) {
        ws_mode(WS_OFF);
        song.seq_mode = 0;
    }
    if (join && song.playing) transport_req = 2;
    song.g[G_CLOCK] = join ? CLK_LINK : 0;
    session_clock_pinned = 1;
    bt_join_wait = join ? BT_JOIN_OFFER : BT_JOIN_NONE;
    bt_st.r.rsv[0] = (uint8_t)(1 + join);
    if (!bt_time_only()) bt_st.r.rsv[1] = join ? BT_SESSION_NONE : BT_SESSION_HOST_PENDING;
    bt_st_save();
    ui.force = 1;
}
#endif

/* the main loop's hook (felucca.c ed_service: every pass and in its 15 ms wait): the BT stack's slice (at most 5 ms,
 * ble/ble.c), then the core's own Bluetooth work, cheap while nothing changed */
static void bt_service(void)
{
    static uint8_t first = 1;
    if (first) {                                    /* (bootguard is cleared 30 s on: read it now) */
        first = 0;
        bt_boot_clean = (uint8_t)BT_BOOT_CLEAN();
    }
#if FELUCCA_HEADPHONE_AUDIO
    if (btp.on) {
#if WZ_WIFI_SESSION
        int settled = ble_ui_link_role(), join = song.g[G_CLOCK] == CLK_LINK;
        if (settled && pair_active && pair_guided != 1 && (settled == 1) != join && !ws_file_active()) {
            bt_session_adopt(settled == 1);
            join = settled == 1;
        }
        /* (a role from JOIN AT BOOT or RECONNECT without a saved one is a default: wz_link.c answers) */
        ble_ui_link_claim(bt_st.r.rsv[0] == 1 + join);
#endif
        ble_ui_role(song.g[G_CLOCK] != CLK_LINK);
    }
#endif
    ble_service();
    bt_devs_frame();                                /* the saved devices: each link's target, the scan wanted */
#if !FELUCCA_HEADPHONE_AUDIO
    bt_midi_frame();                                /* MIDI mode: what the keys and the sequencer sent, to the device */
#endif
    bt_fml_frame();                                 /* FM-Link: the role from CLK, its messages to the other FM-1 */
    ws_frame();
#if WZ_WIFI_SESSION
    wz_personal_frame();
#endif
#if FELUCCA_HEADPHONE_AUDIO
    bt_session_pending();
#endif
#if !FELUCCA_HEADPHONE_AUDIO
    smc_frame();                                    /* the SMC-Mixer's LEDs and fader positions */
#endif
    bt_st_poll();                                   /* the Bluetooth store written, once stopped */
}

#if FELUCCA_HEADPHONE_AUDIO
#include "bt_session_native.c"
#endif
#if WZ_WIFI_SESSION
#include "wz_panel.c"
#endif

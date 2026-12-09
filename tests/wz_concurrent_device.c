/* SPDX-License-Identifier: GPL-3.0-only */
/* Reuse the panel discovery stub and its two identically named receivers. */
#define main phones_standalone_main
static unsigned entropy;
#define WZ_PAIR_RANDOM() (++entropy * 37u)
#include "wz_phones_panel.c"
#undef main

static const uint8_t code[8] = {37, 74, 111, 148, 185, 222, 3, 40};
static const uint8_t other[6] = {1,2,3,4,5,6};

static void receiver(unsigned index)
{
    /* Simulate the radio callbacks, including its separate Classic key write. */
    uint8_t record[32];
    memset(record, 42 + index, sizeof record);
    memcpy(phone_db.last, found[index].addr, 6);
    phone_db.has_last = 1;
    phone_card.peer = found[index];
    assert(bt_headphone_db(index, record, sizeof record, 1) == sizeof record);
    radio.phase = HP_SENDING;
    test_media = 1;
}

int concurrent_setup(unsigned scan)
{
    /* The air link is stubbed. Supply the same accepted secret on each unit. */
    memcpy(pair_code, code, sizeof code);
    core_wifi_paired();
    if (!scan) receiver(2);
    return speaker_save_digital_only();
}

int concurrent_intact(unsigned role, unsigned index)
{
    uint8_t record[32];
    if (speaker_mode() != SPEAKER_DIGITAL_ONLY || forgets ||
        bt_st.r.rsv[0] != role || bt_st.r.rsv[1] != BT_SESSION_REMEMBERED ||
        !bt_session_matches(other, 1) || memcmp(wifi_bond.code, code, sizeof code)) return 0;
    if (!index) return !phone_db.has_last;
    if (!phone_db.has_last || memcmp(phone_db.last, found[index].addr, 6) ||
        memcmp(&phone_card.peer, &found[index], sizeof found[index]) ||
        bt_headphone_db(index, record, sizeof record, 0) != sizeof record) return 0;
    for (unsigned i = 0; i < sizeof record; ++i)
        if (record[i] != 42 + index) return 0;
    return 1;
}

void concurrent_scan(void)
{
    wz_open(MI_BT);
    assert(ph.page == PH_HOME);   /* HEADPHONES always opens on its main list; the first row, with no headset remembered, scans */
    device_button(B_OCTUP);
    assert(ph.page == PH_PREP);
    device_button(B_OCTUP);
    assert(request == HP_SCAN && ph.page == PH_FIND);
    radio.phase = HP_SEARCH;
    radio.count = 2;
    device_turn(EN_SELECT, 1);
    assert(ph.sel == 1);
}

void concurrent_choose(void)
{
    radio.count = 3;
    device_button(B_OCTUP);
    assert(ph.page == PH_DETAILS && ph.index == 1);
    device_button(B_OCTUP);
    assert(ph.page == PH_LINK && request == HP_CHOOSE && index_sent == 1);
    radio.phase = HP_AUDIO;
}

void concurrent_connect(void) { receiver(1); }
void concurrent_retry(void)
{
    assert(ph.page == PH_LISTEN);
    radio.phase = HP_IDLE;
    test_media = 0;
    device_panel();
    assert(ph.page == PH_HOME);
    device_button(B_OCTUP);
    assert(request == HP_CONNECT && ph.page == PH_LINK);
    radio.phase = HP_AUDIO;
}

void concurrent_resume(void)
{
    assert(request == HP_CONNECT && ph.page == PH_LINK);
    radio.phase = HP_SENDING;
    test_media = 1;
}

int concurrent_page(void)
{
    if (ui.menu != 3 || wz_route != WZ_PHONES || !ph.active) return -1;
    return ph.page == PH_FIND ? 1 : ph.page == PH_LINK ? 2 : ph.page == PH_LISTEN ? 3 : 0;
}
int concurrent_flush(void) { bt_st_poll(); return !bt_st.dirty; }
void concurrent_frame(void) { device_panel(); ui_draw(); }

/* Entry must clear old project gestures even when the current route survives. */
void concurrent_routes(void)
{
    static const unsigned personal[] = {MI_OUTPUT, MI_DISPLAY, MI_CONTROLS};
    for (unsigned i = 0; i < sizeof personal / sizeof *personal; ++i) {
        wz_open(personal[i]);
        unsigned route = wz_route;
        wz_sel = 1;
        ui.cue_map = ui.mute = ui.tools = 1;
        wz_guest_enter();
        assert(ui.menu == 3 && route && wz_route == route && wz_sel == 1);
        assert(!ui.cue_map && !ui.mute && !ui.tools);
        wz_close();
    }
    wz_open(MI_OUTPUT);
    wz_go(WZ_ALIGN, 1);
    calibration.active = align_click = 1;
    wz_guest_enter();
    assert(!ui.menu && !wz_route && !calibration.active && !align_click);
    wz_open(MI_PROJECTS);
    pj.confirm = 1;
    wz_guest_enter();
    assert(!ui.menu && !wz_route && !pj.confirm);
}

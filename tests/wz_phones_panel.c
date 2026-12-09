/* SPDX-License-Identifier: GPL-3.0-only */
/* Two identical discovery names, asynchronous events and the real LCD/UI. */
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
#define WZ_WIFI_SESSION 1
#define WZ_PHONES_TEST 1
#include "session_device.c"
#include <assert.h>

static hp_status_t radio = {HP_IDLE, 0, 0, -2, -1, 0};
static unsigned request, index_sent, forgets, restarts;
static hp_device_t found[3] = {
    {{1, 2, 3, 4, 5, 6}, "Two headphones with the same name"},
    {{2, 3, 4, 5, 6, 7}, "Two headphones with the same name"},
    {{3, 4, 5, 6, 7, 8}, "Third receiver"}
};
hp_status_t hp_status(void) { return radio; }
static unsigned hint;
unsigned hp_hint(void) { return hint; }
const hp_device_t *hp_device(unsigned i) { return i < radio.count ? &found[i] : NULL; }
int hp_request(unsigned op, unsigned i) { request = op; index_sent = i; return 1; }
int hp_forget(const uint8_t addr[6])
{
    assert(!memcmp(found[1].addr, addr, 6));
    forgets++;
    return 1;
}
int headphone_radio_reconnect(void) { restarts++; radio.phase = HP_AUDIO; return 1; }

static void press_oct(int button)
{
    phones_input(1u << panel.btn[button]);
    phones_draw();
}

int main(int argc, char **argv)
{
    device_init(0, NULL);
    speaker_set_mode(SPEAKER_DIGITAL_ONLY);
    phones_open();
    assert(ph.page == PH_HOME && !request);
    phones_draw();
    uint32_t sent = host_blit_px;
    phones_draw();
    assert(sent && host_blit_px == sent);
    press_oct(B_OCTUP);                             /* PAIR NEW */
    assert(ph.page == PH_PREP && !request);
    press_oct(B_OCTUP);
    assert(request == HP_SCAN && ph.page == PH_FIND);
    radio.phase = HP_SEARCH;
    radio.count = 2;
    turn(EN_SELECT, 1);
    phones_input(0);
    assert(ph.sel == 1);
    radio.count = 3;
    phones_input(0);
    phones_draw();
    if (argc > 1) shot(argv[1]);
    assert(ph.sel == 1 && request == HP_SCAN);
    press_oct(B_OCTUP);
    assert(ph.page == PH_DETAILS && ph.index == 1 && request == HP_SCAN);
    press_oct(B_OCTUP);
    assert(ph.page == PH_LINK && request == HP_CHOOSE && index_sent == 1);
    radio.phase = HP_SENDING;
    radio.volume = 51;
    fm1_ms += 301;
    phone_db.has_last = 1;
    memcpy(phone_db.last, found[1].addr, 6);
    phone_card.peer = found[1];
    phones_input(0);
    assert(ph.page == PH_LISTEN);
    phones_draw();
    unsigned off = ph.signature;
    radio.input = 1;
    phones_draw();
    unsigned quiet = ph.signature;
    radio.input = 2;
    phones_draw();
    assert(off != quiet && quiet != ph.signature && off != ph.signature);
    turn(EN_SELECT, 1);
    press_oct(B_OCTUP);
    assert(ph.page == PH_HELP);
    press_oct(B_OCTUP);
    assert(ph.page == PH_LINK && restarts == 1 && !volume_turns);
    fm1_ms += 451;
    radio.phase = HP_SENDING;
    phones_input(0);
    press_oct(B_OCTUP);
    assert(ph.page == PH_HOME);
    turn(EN_K1, 1);
    phones_input(0);
    assert(volume_turns == 1 && speaker_mode() == SPEAKER_DIGITAL_ONLY);
    radio.phase = HP_IDLE;
    phones_input(0);
    turn(EN_SELECT, 2);                              /* FORGET: BLUETOOTH and AUTOSTART follow it */
    press_oct(B_OCTUP);
    assert(ph.page == PH_FORGET && !forgets);
    press_oct(B_OCTUP);
    assert(ph.page == PH_HOME && !forgets);
    turn(EN_SELECT, 2);                              /* FORGET: BLUETOOTH and AUTOSTART follow it */
    press_oct(B_OCTUP);
    unsigned previous = request;
    memcpy(phone_db.last, found[2].addr, 6);
    turn(EN_SELECT, 1);
    press_oct(B_OCTUP);
    assert(ph.page == PH_ERROR && !forgets);
    press_oct(B_OCTUP);
    assert(ph.page == PH_HOME && request == previous && !forgets);
    memcpy(phone_db.last, found[1].addr, 6);
    turn(EN_SELECT, 2);                              /* FORGET: BLUETOOTH and AUTOSTART follow it */
    press_oct(B_OCTUP);
    turn(EN_SELECT, 1);
    press_oct(B_OCTUP);
    assert(forgets == 1);
    /* The independent name CRC must never take the session or key DB with it. */
    assert(flash_ok);
    phone_db.record[3][9] = 88;
    wifi_bond.code[2] = 42;
    bt_st_save();
    bt_st_poll();
    assert(!bt_st.dirty);
    uint32_t base = bt_st_sector(bt_st.cur);
    memset(&phone_card, 0, sizeof phone_card);
    phone_db_load(base);
    assert(!strcmp(phone_card.peer.label, found[1].label));
    hflash[base + 352] ^= 1;
    phone_db_load(base);
    assert(!phone_card.peer.label[0] && phone_db.record[3][9] == 88 && wifi_bond.code[2] == 42);
    ph_page(PH_LINK);
    radio.phase = HP_CLOSING;
    fm1_ms += 30001;
    phones_input(0);
    assert(ph.page == PH_ERROR);
    press_oct(B_OCTDN);
    assert(ph.page == PH_HOME && speaker_mode() == SPEAKER_DIGITAL_ONLY);
    /* CONNECT fails and the radio found the saved key gone: the error says so and offers PAIR AGAIN,
     * which shows the pairing-mode page first. */
    {
        phone_db.has_last = 1;
        memcpy(phone_db.last, found[1].addr, 6);
        ph.operation = HP_CONNECT;
        ph_page(PH_LINK);
        radio.phase = HP_FAILED;
        hint = HP_HINT_PAIR;
        fm1_ms += 251;
        phones_input(0);
        assert(ph.page == PH_ERROR && !strcmp(ph.error, "PAIRING LOST: PAIR AGAIN") && ph.operation == HP_REPAIR);
        phones_draw();
        ph.sel = 0;
        press_oct(B_OCTUP);
        assert(ph.page == PH_PREP && ph.operation == HP_REPAIR);
        hint = HP_HINT_BUSY;
        ph.operation = HP_CONNECT;
        ph_page(PH_LINK);
        fm1_ms += 251;
        phones_input(0);
        assert(ph.page == PH_ERROR && !strcmp(ph.error, "BUDS BUSY: CLOSE ON PHONE") && ph.operation == HP_CONNECT);
        hint = HP_HINT_NONE;
        radio.phase = HP_IDLE;
        press_oct(B_OCTDN);
    }
    puts("Headset panel, local routing, cancellation and saved-name CRC passed.");
}

/* SPDX-License-Identifier: GPL-3.0-only */
/* Keep the AC79 command surface, address assertions and HCI simulator. */
#define WZ_WIFI_SESSION 1
#define main legacy_radio_main
#include "headphone_radio_test.c"
#undef main
static hp_device_t saved;
static unsigned blocked;
unsigned hp_audio_stuck(void) { return blocked; }
unsigned hp_audio_input(void) { return 2; }
void core_headphone_name(const hp_device_t *device) { saved = *device; }

int main(void)
{
    boot_radio(a, 1);
    assert(hp_request(HP_SCAN, 0));
    headphone_radio_service();
    assert(hp_status().phase == HP_SEARCH && !hp_status().retry);
    char name[] = "Two headphones with the same name";
    report(name, sizeof name, a, 0x0400, -30);
    report(name, sizeof name, b, 0x0400, -33);
    assert(hp_status().count == 2 && !hp_device(2));
    const hp_device_t *first = hp_device(0), *second = hp_device(1);
    assert(first && second && !strcmp(first->label, name) && !memcmp(second->addr, b, 6));
    report("New\001Label", 9, a, 0x0400, -40);
    assert(!strcmp(first->label, "New?Label") && !memcmp(second->addr, b, 6));
    assert(!hp_request(HP_CHOOSE, 2));
    assert(hp_request(HP_CHOOSE, 1));
    assert(last == USER_CTRL_INQUIRY_CANCEL && !pages);
    headphone_radio_service();
    assert(!pages);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, NULL, 0);
    headphone_radio_service();
    assert(pages == 1 && !memcmp(arg, b, 6));
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_PAGE_TIMEOUT);
    assert(hp_status().phase == HP_FAILED && !memcmp(last_addr, a, 6) && !cleared);
    assert(hp_request(HP_CHOOSE, 1));
    headphone_radio_service();
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_USER_CONFIRMATION_REQUEST, b, 0);
    assert(hp_status().phase == HP_PAIRING);
    connect_b_media();
    assert(!memcmp(saved.addr, b, 6) && !strcmp(saved.label, name));
    assert(hp_status().phase == HP_SENDING && hp_status().input == 2 && hp_status().volume == -2 && !sends);
    channel |= AVCTP_CH;
    assert(hp_status().volume == -1 && hp_status().pending == -1);
    emitter_rx_vol_change(51);
    assert(headphone_radio_volume(1) == 55 && sent_volume == 55);
    assert(hp_status().volume == 55 && hp_status().pending == 55); /* the row shows the request */
    headphone_radio_volume(1);
    assert(sent_volume == 59 && hp_status().volume == 59);
    emitter_rx_vol_change(58);
    assert(hp_status().volume == 58 && hp_status().pending == -1);
    send_error = 1;
    headphone_radio_volume(-1);
    assert(hp_status().pending == -1 && hp_status().volume == 58);
    send_error = 0;
    headphone_radio_volume(-1);
    assert(hp_status().volume == 54);
    now += 1900;
    headphone_radio_service();
    /* No notification: the request is adopted, not reverted to 58. */
    assert(hp_status().pending == -1 && hp_status().volume == 54);
    /* A sink that never notifies: three K1 turns end at the start plus 12,
     * whether they come in one burst or each after the 1.8 s adoption. */
    for (unsigned i = 0; i < 3; ++i) headphone_radio_volume(1);
    assert(hp_status().volume == 66 && sent_volume == 66);
    now += 1900;
    headphone_radio_service();
    assert(hp_status().volume == 66 && hp_status().pending == -1);
    for (unsigned i = 0; i < 3; ++i) {
        headphone_radio_volume(1);
        now += 1900;
        headphone_radio_service();
    }
    assert(hp_status().volume == 78 && sent_volume == 78 && hp_status().pending == -1);
    /* A later notification still wins. */
    emitter_rx_vol_change(58);
    assert(hp_status().volume == 58);
    now += 1200;
    assert(hp_status().phase == HP_PAUSED && !hp_forget(b));
    now += 4000;
    headphone_radio_service();
    assert(media); /* silence and idle SDK polling cannot cause a restart */
    unsigned starts = hp_starts();
    blocked = 1;
    headphone_radio_service();
    assert(!media && !disconnects && hp_status().phase == HP_AUDIO);
    now += 701;
    headphone_radio_service();
    assert(media && hp_starts() == starts + 1);
    now += 8001;
    headphone_radio_service();
    assert(hp_status().phase == HP_PAUSED && media && !disconnects);
    now += 10000;
    headphone_radio_service();
    assert(hp_starts() == starts + 1 && media && !cleared);
    assert(headphone_radio_reconnect() && !disconnects && !media);
    now += 701;
    headphone_radio_service();
    assert(media);
    packets += 2;
    headphone_radio_service();
    assert(hp_status().phase == HP_SENDING);
    phones.no_restart = 0;
    headphone_radio_event(BT_EVENT_FROM_CON, BT_STATUS_AVRCP_INCOME_OPID, b, 0);
    now += 5000;
    headphone_radio_service();
    assert(media && hp_status().phase == HP_PAUSED);
    headphone_radio_stop();
    assert(!hp_status().retry && !hp_forget(b));
    acl_b = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b, 0);
    assert(!hp_forget(a) && !hp_forget(NULL) && !cleared);
    assert(hp_forget(b) && cleared == 1 && !hp_forget(b));

    boot_radio(a, 0);
    assert(hp_request(HP_SCAN, 0));
    headphone_radio_service();
    report(name, sizeof name, b, 0x0400, -41);
    assert(hp_request(HP_CHOOSE, 0));
    unsigned count = pages;
    now += 8001;
    headphone_radio_service();
    headphone_radio_service();
    assert(!phones.queued && hp_status().phase == HP_FAILED && pages == count);
    /* A deliberate CONNECT that fails keeps the automatic retry (it was switched off, the radio page still
     * reading RETRY LAST, until another press). */
    boot_radio(b, 0);
    assert(!hp_status().retry && hp_request(HP_CONNECT, 0));
    count = pages;
    headphone_radio_service();
    assert(pages == count + 1 && !memcmp(arg, b, 6) && !strcmp(headphone_radio_label(), "CONNECTING"));
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_PAGE_TIMEOUT);
    headphone_radio_service();
    assert(hp_status().phase == HP_FAILED && hp_status().retry && hp_hint() == HP_HINT_NONE);
    assert(!strcmp(headphone_radio_label(), "AUTO RETRY"));
    now += 4000;
    headphone_radio_service();
    assert(pages == count + 2);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b,
                          ERROR_CODE_CONNECTION_REJECTED_DUE_TO_LIMITED_RESOURCES);
    assert(hp_hint() == HP_HINT_BUSY);
    key_missing = 1;
    now += 8000;
    headphone_radio_service();
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_PAGE_TIMEOUT);
    headphone_radio_service();
    assert(hp_hint() == HP_HINT_PAIR && !strcmp(headphone_radio_label(), "PAIR AGAIN"));
    key_missing = 0;
    puts("Headset discovery, identity, recovery, volume and targeted forget passed.");
}

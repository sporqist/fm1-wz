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
    assert(headphone_radio_volume(1) == 51 && sent_volume == 55);
    assert(hp_status().volume == 51 && hp_status().pending == 55);
    headphone_radio_volume(1);
    assert(sent_volume == 59 && hp_status().volume == 51);
    emitter_rx_vol_change(58);
    assert(hp_status().volume == 58 && hp_status().pending == -1);
    send_error = 1;
    headphone_radio_volume(-1);
    assert(hp_status().pending == -1 && hp_status().volume == 58);
    send_error = 0;
    headphone_radio_volume(-1);
    now += 1900;
    headphone_radio_service();
    assert(hp_status().pending == -1 && hp_status().volume == 58);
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
    puts("Headset discovery, identity, recovery, volume and targeted forget passed.");
}

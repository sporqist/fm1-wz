/* SPDX-License-Identifier: GPL-3.0-only */
/* A unit's headphone radio beside its simulated Wi-Fi (tests/wifi/hp_pairing.py): the real automatic retry
 * (firmware/src/ble/headphone_radio.c) on the SDK stand-ins of headphone_radio_test.c, its remembered headset
 * switched off. The controller's page to it ends in a page timeout after page_ms, or at once when cancelled. */
#define WZ_WIFI_SESSION 1
#define main legacy_radio_main
#include "../headphone_radio_test.c"
#undef main

unsigned hp_audio_stuck(void) { return 0; }
unsigned hp_audio_input(void) { return 2; }
void core_headphone_name(const hp_device_t *device) { (void)device; }
/* The unit's Wi-Fi side (wz_wifi.c wz_wifi_busy; none before the fix had it). */
static int (*session_busy_fn)(void);
int wz_wifi_busy(void) { return session_busy_fn ? session_busy_fn() : 0; }

static unsigned page_ms, paging, seen_pages, seen_cmds;
static u32 page_at;

/* Boot with b remembered and the retry armed: the first page follows 2 s later. */
void hp_endpoint_init(int (*busy)(void), unsigned ms, unsigned at)
{
    session_busy_fn = busy;
    page_ms = ms;
    now = at;
    boot_radio(b, 1);
    paging = 0;
    seen_pages = pages;
    seen_cmds = ncmd;
}

/* One main-loop pass at ms. */
void hp_endpoint_tick(unsigned ms)
{
    now = ms;
    headphone_radio_service();
    if (paging && ncmd != seen_cmds && last == USER_CTRL_PAGE_CANCEL) {
        /* Create Connection Cancel: Unknown Connection Identifier (0x02). */
        paging = 0;
        headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, 0x02);
    }
    seen_cmds = ncmd;
    if (pages != seen_pages) {
        seen_pages = pages;
        paging = 1;
        page_at = ms;
    }
    if (paging && ms - page_at >= page_ms) {
        paging = 0;
        headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_PAGE_TIMEOUT);
    }
}

int hp_endpoint_paging(void) { return paging; }
unsigned hp_endpoint_pages(void) { return pages; }
const char *hp_endpoint_label(void) { return headphone_radio_label(); }

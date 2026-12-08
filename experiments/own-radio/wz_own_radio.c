/* SPDX-License-Identifier: GPL-3.0-only
 * Size experiment V2 (docs/experiments/vendor-libs.md): the Wi-Fi edition's radio module on fm1-base's independent
 * Bluetooth stack instead of JieLi's btctrler.a, btstack.a and wl_rf_common.a. Never installed or released.
 *
 * tools/wz_vendor_replace.py compiles this one unit with fm1-base's device/radio.c (FM1B_BLE_OWN, FM1B_BT_AUDIO) and
 * links it in place of ble.o, headphone_radio.o, headphone_audio.o and the Google SBC objects. It provides the same
 * core API (ble_core.h, headphone_radio.h, headphone_audio.h) the core links against, so felucca.o and wz_wifi.o are
 * the release objects, unchanged. The fm1-base sources stay outside this repository (fetched at a pinned revision);
 * they are MPL-2.0 and GPL-3.0-only OR MPL-2.0, with Apache-2.0 SBC and BSD-2-Clause micro-ecc parts.
 *
 * Behaviour is an approximation for the size measurement, not a qualified port: one headset at a time, the AOSP SBC
 * encoder of fm1-base instead of WZ's Google SBC queue, no RSSI, no AVRCP volume read-back and a different settings
 * record. See the experiment notes for the list. */
#include <stdint.h>
void *memset(void *d, int c, unsigned n);
void *memcpy(void *d, const void *s, unsigned n);
int memcmp(const void *a, const void *b, unsigned n);
#include "plat.h"

/* ---- what fm1-base's unity.c gives radio.c, from WZ's core */
uint32_t core_ms(void);
#define fm1_ms (core_ms())
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
#define HALF_FRAMES 256u
#define OBJ_BLE 0x42u
static uint8_t flash_ok = 1;
int core_flash_read(uint32_t off, void *buf, uint32_t n);
#define st_read core_flash_read
static unsigned str_len(const char *s)            /* (fm1-base's bsp/chip/libc.c) */
{
    unsigned n = 0;
    while (s[n])
        n++;
    return n;
}
static void str_cpy(char *d, const char *s, unsigned max)
{
    while (max > 1u && *s) {
        *d++ = *s++;
        max--;
    }
    if (max)
        *d = 0;
}

/* fm1-base keeps the link state and the audio queue in RAM (bt_own_audio.c); WZ's static RAM has no room for them */
#define BA_ATTR PLAT_POOL
#define BP_MQ_ATTR PLAT_POOL
#include "fm1_time.h"
#include "fm1_sys.h"
#include "fm1_irq.h"
#include "fm1_guard.h"
#define FM1_INPUT_HZ 10000
#include "fm1_timer.h"
#define FL_ERASE_SLICED 0
#define FL_ERASE_HELD() ((void)0)
#define FM1_FLASH_ENTER() ((void)0)
#include "fm1_flash.h"
#include "fm1_xip.h"
#include "fm1_perf.h"
#include "fm1_clock.h"
#include "radio.c"

#include "ble/ble_core.h"
#include "ble/headphone_radio.h"
#include "ble/headphone_audio.h"
#include "wifi/wz_wifi.h"

/* ---- the platform calls radio.c leaves to the platform */
/* the image's memcpy (build_headphone.py links with --wrap=memcpy), in RAM as ble_port.c's: radio code may copy while
 * the flash is busy */
__attribute__((section(".ram_text.own"), noinline)) void *__wrap_memcpy(void *d, const void *s, unsigned n)
{
    uint8_t *o = d;
    const uint8_t *i = s;
    while (n--)
        *o++ = *i++;
    return d;
}
void core_ble_mac(uint8_t mac[6]);
const uint8_t *plat_chip_uid(void)
{
    static uint8_t uid[16];
    core_ble_mac(uid);                            /* (WZ derives its radio address from the flash ID already) */
    return uid;
}
uint32_t plat_lock(void) { return irq_save(); }
void plat_unlock(uint32_t f) { irq_restore(f); }
uint32_t plat_midi_count(int port, int out) { (void)port, (void)out; return 0; }   /* no BLE MIDI in WZ */
uint32_t plat_midi_ago(int port, int out) { (void)port, (void)out; return 0xFFFFFFFFu; }
int core_headphone_db(unsigned slot, void *data, unsigned len, int write);
int plat_store_load(uint32_t obj, void *dst, uint32_t max)
{
    (void)obj;
    return core_headphone_db(0, dst, max, 0) ? (int)max : -1;
}
int plat_store_save(uint32_t obj, const void *src, uint32_t len)
{
    (void)obj;
    return core_headphone_db(0, (void *)src, len, 1) ? 0 : -1;
}

#if WZ_OWN_CRYPTO
#include "wz_own_crypto.c"                         /* V4: guided pairing's hashes without crypto_toolbox_Osize.a */
#endif

/* ---- ble_core.h for the Wi-Fi edition: FM-Link runs on wz_wifi.c; the radio only has to be up */
enum { ST_OFF, ST_STARTING, ST_IDLE };
static uint8_t want, role_want, role_now, user_on;
static uint32_t radio_peak_ms, own_starts;
static uint32_t ui_state(void) { return ble_state == BLE_READY ? ST_IDLE : ble_state == BLE_OFF ? ST_OFF : ST_STARTING; }
void ble_user_start(void)
{
    user_on = 1;
    ble_off = 1;                                  /* the radio up for Wi-Fi and headphones, no BLE advertising */
    plat_bta_on(1);                               /* the radio's start and calibration are the BLE side's (rf_share.h) */
}
void ble_service(void)
{
    uint32_t t0 = core_ms(), dt;
    if (!user_on)
        return;
    ble_poll();
    dt = core_ms() - t0;
    if (dt > radio_peak_ms)
        radio_peak_ms = dt;
    role_now = role_want;
    wz_wifi_service(ui_state() == ST_IDLE && want, role_now);
}
void ble_headphone_render_yield(void)
{
    static uint32_t last;
    if (user_on && core_ms() - last >= 5u) {
        last = core_ms();
        ble_poll();
    }
}
int ble_fml_send(const uint8_t *p, uint32_t len) { return wz_wifi_send(p, len); }
int ble_fml_ready(void) { return wz_wifi_ready(); }
int ble_fml_peer(uint8_t id[7]) { return wz_wifi_peer(id); }
uint32_t ble_ui_state(void) { return ui_state(); }
const char *ble_ui_err(uint32_t *code)
{
    *code = 0;
    return "";
}
uint32_t ble_ui_devs(void) { return 0; }
int ble_ui_dev(uint32_t i, ble_ui_dev_t *out) { (void)i, (void)out; return 0; }
void ble_ui_slot_target(uint32_t slot, const uint8_t addr[6], uint32_t type) { (void)slot, (void)addr, (void)type; }
int ble_ui_slot(uint32_t slot, ble_ui_slot_t *out) { (void)slot, (void)out; return 0; }
void ble_ui_scan_want(int on) { (void)on; }
void ble_ui_want(int on) { want = on != 0; }
int ble_ui_conn_name(char out[24]) { (void)out; return 0; }
void ble_ui_role(int device) { role_want = device != 0; }
uint32_t ble_ui_role_now(void) { return role_now; }
unsigned ble_watchdog_task(void) { return 0; }
unsigned hp_radio_peak(void) { return radio_peak_ms; }

/* ---- headphone_radio.h on bt_audio.c (fm1-base's bta_*) */
static hp_device_t found[BTA_DEVS];
static int8_t volume = -1;
static uint8_t chosen;
void headphone_radio_init(void) {}
void headphone_radio_event(int from, unsigned event, const uint8_t addr[6], uint32_t value)
{
    (void)from, (void)event, (void)addr, (void)value;
}
void headphone_radio_service(void) {}
unsigned headphone_radio_has_media(void) { return bta_state() == BTA_S_STREAMING; }
void headphone_radio_enable(void)                /* (after ble_user_start: only that starts the radio, gate 3) */
{
    own_starts++;
    if (user_on && bta.nmem)
        (void)plat_bta_reconnect(0);
}
void headphone_radio_stop(void) { plat_bta_hangup(); }
void headphone_radio_select(int direction, int press)
{
    if (direction && bta.n)
        chosen = (uint8_t)((chosen + (direction > 0 ? 1u : bta.n - 1u)) % bta.n);
    if (press && bta.n)
        plat_bta_pick(chosen);
}
int headphone_radio_volume(int direction)
{
    if (bta_state() != BTA_S_STREAMING)
        return -2;
    if (direction) {
        int next = (volume < 0 ? 90 : volume) + (direction > 0 ? 4 : -4);
        volume = (int8_t)(next < 0 ? 0 : next > 127 ? 127 : next);
        ba_avc_volume((uint32_t)volume);          /* AVRCP SetAbsoluteVolume; no read-back from the sink */
    }
    return volume;
}
int headphone_radio_reconnect(void) { return plat_bta_reconnect(0) == 0; }
int headphone_radio_pair_last(void) { return plat_bta_reconnect(0) == 0; }
unsigned headphone_radio_hci(void) { return 0; }
int headphone_radio_rssi(void) { return HEADPHONE_RSSI_UNAVAILABLE; }
const char *headphone_radio_label(void)
{
    switch (bta_state()) {
    case BTA_S_OFF: return "OFF";
    case BTA_S_SCANNING: return "SCANNING";
    case BTA_S_PAGING: return "CONNECTING";
    case BTA_S_STREAMING: return bta.nmem ? bta.mem[0].name : "STREAMING";
    case BTA_S_FAILED: case BTA_S_REFUSED: return "FAILED";
    default: return bta.nmem ? "RECONNECT" : "SCAN";
    }
}
hp_status_t hp_status(void)
{
    static const uint8_t phase[] = {HP_IDLE, HP_SEARCH, HP_RESULTS, HP_RESULTS, HP_PAGE, HP_PAIRING, HP_PAIRING,
                                    HP_SENDING, HP_FAILED, HP_FAILED, HP_FAILED, HP_AUDIO};
    uint32_t st = bta_state();
    hp_status_t s = {st < sizeof phase ? phase[st] : HP_OFFLINE, (uint8_t)bta.n, 0,
                     (int8_t)headphone_radio_volume(0), 0, (uint8_t)(ba_live ? 2 : 0)};
    if (s.phase == HP_SENDING && !bta_out_bt())
        s.phase = HP_PAUSED;
    return s;
}
const hp_device_t *hp_device(unsigned index)
{
    if (index >= bta.n)
        return 0;
    memcpy(found[index].addr, bta.d[index].addr, 6);
    str_cpy(found[index].label, bta.d[index].name, sizeof found[index].label);
    return &found[index];
}
int hp_request(unsigned action, unsigned index)
{
    if (!user_on || bta.mode == BTA_OFF)
        return 0;                                 /* (the radio starts only from BLUETOOTH ON: ble_user_start) */
    switch (action) {
    case HP_SCAN: plat_bta_scan(1); return 1;
    case HP_CHOOSE: if (index >= bta.n) return 0; plat_bta_pick((int)index); return 1;
    case HP_CONNECT: return plat_bta_reconnect(0) == 0;
    case HP_REPAIR: if (bta.nmem) plat_bta_forget(0); plat_bta_scan(1); return 1;
    }
    return 0;
}
int hp_forget(const uint8_t addr[6])
{
    uint32_t i;
    for (i = 0; i < bta.nmem; i++)
        if (!memcmp(bta.mem[i].addr, addr, 6)) {
            plat_bta_forget((int)i);
            return 1;
        }
    return 0;
}
unsigned hp_starts(void) { return own_starts; }

/* ---- headphone_audio.h: the master tap straight into fm1-base's SBC source (bt_acl.c bt_audio_feed) */
static uint32_t fed_blocks;
void headphone_audio_tap(const int32_t *stereo, unsigned frames)
{
    unsigned k, m;
    for (k = 0; k < frames; k += m) {
        m = frames - k > 32u ? 32u : frames - k;
        if (!bt_audio_feed(stereo + 2u * k, m))
            return;
        fed_blocks++;
    }
}
void headphone_audio_service(void) {}
void headphone_audio_retry_wake(uint32_t now) { (void)now; }
unsigned headphone_audio_active(void) { return ba_live; }
unsigned headphone_audio_packets(void) { return fed_blocks; }
void hp_audio_stats(unsigned out[HP_COUNT])
{
    unsigned i;
    for (i = 0; i < HP_COUNT; i++)
        out[i] = 0;
    out[HP_HZ] = ba_live ? 44100u : 0u;
}
unsigned hp_audio_stuck(void) { return 0; }
unsigned hp_audio_input(void) { return ba_live ? 2u : 0u; }

/* SPDX-License-Identifier: GPL-3.0-only
 * BLE MIDI test: 2026 DEADACTIVE
 * Drum machine fork: 2026 DEADACTIVE */
/* The core-reference build (FELUCCA_CORE_REF=1): the core's unit compiled exactly as in a BLE build (its wrappers,
 * its main-loop calls), linked with these empty entry points instead of the BLE unit and the JieLi libraries. */
#include <stdint.h>
#include "ble/ble_core.h"
void ble_service(void) {}
void ble_console(const char *args) { (void)args; }
void ble_user_start(void) {}
void ble_status(void) {}
int ble_started(void) { return 0; }
int ble_midi_send(const uint8_t *m, uint32_t n) { (void)m; (void)n; return 0; }
uint32_t ble_midi_room(void) { return 0; }
int ble_fml_send(const uint8_t *p, uint32_t len) { (void)p; (void)len; return 0; }
int ble_fml_ready(void) { return 0; }
uint32_t ble_ui_state(void) { return BLE_ST_OFF; }
const char *ble_ui_err(uint32_t *code) { *code = 0; return ""; }
uint32_t ble_ui_devs(void) { return 0; }
int ble_ui_dev(uint32_t i, ble_ui_dev_t *out) { (void)i; (void)out; return 0; }
void ble_ui_slot_target(uint32_t slot, const uint8_t addr[6], uint32_t type) { (void)slot; (void)addr; (void)type; }
int ble_ui_slot(uint32_t slot, ble_ui_slot_t *out) { (void)slot; (void)out; return 0; }
void ble_ui_scan_want(int on) { (void)on; }
void ble_ui_want(int on) { (void)on; }
int ble_ui_conn_name(char out[24]) { (void)out; return 0; }
void ble_ui_role(int device) { (void)device; }
void ble_ui_link_claim(int firm) { (void)firm; }
int ble_ui_link_role(void) { return 0; }
uint32_t ble_ui_role_now(void) { return 0; }
#if FELUCCA_HEADPHONE_AUDIO
int ble_fml_peer(uint8_t id[7]) { (void)id; return 0; }
#include "headphone_audio.h"
unsigned ble_watchdog_task(void) { return 0; }
void ble_fault_record(uint32_t w[4]) { w[0] = w[1] = w[2] = w[3] = 0; }
#include "headphone_radio.h"
unsigned headphone_audio_active(void) { return 0; }
unsigned headphone_audio_packets(void) { return 0; }
#if WZ_WIFI_SESSION
void hp_audio_stats(unsigned v[HP_COUNT]) { for (unsigned i = 0; i < HP_COUNT; i++) v[i] = 0; }
unsigned hp_radio_peak(void) { return 0; }
unsigned hp_starts(void) { return 0; }
void hp_swi_diag(uint32_t w[HP_SWI_N]) { for (unsigned i = 0; i < HP_SWI_N; i++) w[i] = 0; }
void hp_run_diag(uint32_t w[HP_RUN_N]) { for (unsigned i = 0; i < HP_RUN_N; i++) w[i] = 0; }
#endif
void headphone_audio_tap(const int32_t *p, unsigned n) { (void)p; (void)n; }
void headphone_audio_tick(void) {}
void ble_headphone_render_yield(void) {}
void ble_headphone_encode_yield(void) {}
void headphone_radio_stop(void) {}
unsigned headphone_radio_has_media(void) { return 0; }
void headphone_radio_enable(void) {}
int headphone_radio_reconnect(void) { return 0; }
int headphone_radio_pair_last(void) { return 0; }
unsigned headphone_radio_hci(void) { return 0; }
void hp_diag(uint32_t w[HP_DIAG_N]) { for (unsigned i = 0; i < HP_DIAG_N; i++) w[i] = i == 5 ? 0xFFFFFFFFu : 0; }
int headphone_radio_rssi(void) { return HEADPHONE_RSSI_UNAVAILABLE; }
void headphone_radio_select(int direction, int press) { (void)direction; (void)press; }
const char *headphone_radio_label(void) { return "OFF"; }
int headphone_radio_volume(int direction) { (void)direction; return -2; }
hp_status_t hp_status(void) { return (hp_status_t){HP_OFFLINE}; }
unsigned hp_hint(void) { return HP_HINT_NONE; }
const hp_device_t *hp_device(unsigned i) { (void)i; return 0; }
int hp_request(unsigned op, unsigned i) { (void)op; (void)i; return 0; }
int hp_forget(const uint8_t addr[6]) { (void)addr; return 0; }
#endif

/* Target image comparison links the Wi-Fi core against an empty radio. */
int wz_wifi_file_send(const uint8_t header[8], const uint8_t *data, unsigned size)
{ (void)header; (void)data; (void)size; return 0; }
#if WZ_WIFI_SESSION
#include "wifi/wz_wifi.h"
void wz_sas_open(const char *name) { (void)name; }
void wz_sas_close(void) {}
unsigned wz_sas_hosts(unsigned i, uint8_t id[6], char name[17]) { (void)i; (void)id; (void)name; return 0; }
int wz_sas_pick(const uint8_t id[6]) { (void)id; return 0; }
void wz_sas_decide(int approve) { (void)approve; }
void wz_sas_view(wz_sas_view_t *v) { *v = (wz_sas_view_t){0}; }
int wz_sas_bond(uint8_t code[8]) { (void)code; return 0; }
unsigned wz_link_diag(uint8_t *out, unsigned max, const uint8_t *arg, unsigned an)
{
    (void)out; (void)max; (void)arg; (void)an;
    return 0;
}
#endif

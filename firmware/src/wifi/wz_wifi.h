/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
void wz_wifi_service(int enabled, int host);
int wz_wifi_ready(void);
/* The linked session's role, as the link settled it (1 JOIN, 2 HOST; 0 not linked). host's bit 1 in
 * wz_wifi_service: the claimed role is the one saved with the session. */
int wz_wifi_link_role(void);
/* The coexistence table while the Wi-Fi side is on: 5 while the A2DP source (the headphone stream) runs, else 0,
 * as the vendor's Wi-Fi + emitter application selects them (wz_wifi.c). Main loop only. */
void wz_wifi_coex(unsigned table);
/* While the session needs the air (wz_wifi.c): 2 pairing with a partner, 1 linked or relinking for up to 10 s, else 0.
 * The headphone radio holds its automatic pages meanwhile, and its page scan while pairing (headphone_radio.c
 * session_busy, page_scan). Main loop only. */
int wz_wifi_busy(void);
int wz_wifi_peer(uint8_t id[7]);
int wz_wifi_send(const uint8_t *p, uint32_t len);
/* Extended file and replica replies share the same bounded 8-byte envelope.
 * Only marked RP_DATA may cross the normal 20-byte FM-Link limit. */
enum { WZ_FILE_BYTES = 192, WZ_FILE_REPLY = 0xb6, WZ_REPLICA_REPLY = 0xb3, WZ_BULK = 0x80 };
int wz_wifi_file_send(const uint8_t header[8], const uint8_t *data, unsigned size);
/* Guided pairing (wz_sas.c). Main loop only. The host advertises its name and
 * the guest picks it. Both panels then compare six digits and approve. */
enum { WZ_SAS_OFF, WZ_SAS_SEARCH, WZ_SAS_LINK, WZ_SAS_CHECK, WZ_SAS_WAIT, WZ_SAS_DONE, WZ_SAS_FAIL };
enum { WZ_SAS_LOST = 1, WZ_SAS_DECLINED, WZ_SAS_CANCELLED, WZ_SAS_MISMATCH, WZ_SAS_TIMEOUT };
typedef struct {
    uint8_t state, reason, local;
    uint32_t code;
    char name[17];
} wz_sas_view_t;
void wz_sas_open(const char *name);
void wz_sas_close(void);
unsigned wz_sas_hosts(unsigned i, uint8_t id[6], char name[17]);
int wz_sas_pick(const uint8_t id[6]);
void wz_sas_decide(int approve);
void wz_sas_view(wz_sas_view_t *v);
int wz_sas_bond(uint8_t code[8]);
/* WZ_LINK_DIAG=1 builds: the raw link's diagnostics (wz_link_diag.c) into out,
 * 0 if max is too small. arg: none, or 01 and a little-endian RX filter.
 * WZ_LINK_DIAG_BYTES: its body's length, always (the frame ring and the 'X' section included). */
enum { WZ_LINK_DIAG_BYTES = 678 };
unsigned wz_link_diag(uint8_t *out, unsigned max, const uint8_t *arg, unsigned an);

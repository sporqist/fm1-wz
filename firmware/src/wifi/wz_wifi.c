/* SPDX-License-Identifier: GPL-3.0-only
 * One Wi-Fi peer. Panel pairing supplies the bond.
 * The default transport is a raw 802.11 link with no association, IP or UDP
 * (wz_link.c). WZ_WIFI_IP=1 builds the WPA2, IPv4 and UDP transport instead
 * (wz_wifi_ip.c). Both carry the same type byte and body, so wz_sas.c and the
 * panel see one service. See docs/experiments/raw-link.md.
 */
#include "wz_wifi.h"
#ifndef WZ_WIFI_IP
#define WZ_WIFI_IP 0
#endif
#ifdef WZ_WIFI_TEST
#include "fake_mac.h"
uint32_t core_ms(void);
uint32_t fm1_ticks(void);
void core_ble_mac(uint8_t mac[6]);
void core_fml_rx(const uint8_t *, uint32_t, uint32_t);
#else
#include "ble/ble_core.h"
#include "fm1_wifi.h"
#include "fm1_random.h"
#endif
int core_wifi_code(uint8_t out[8]);
void core_wifi_paired(void);
#include "fm1_wifi_wlc.h"

enum { OFF, JOIN, HOST };
enum { CHANNEL = 6, PLAIN = 8, KEYED = 1 };
static uint8_t current_code[8];
static uint8_t mac[6], peer[6], role, connected;
static uint32_t last_rx, beacon_at, retry_at, started, hello_at;
/* Guided pairing runs a public link that never reaches FM-Link (wz_sas.c). */
static uint8_t pairing, sas_reset;
static void sas_rx(const uint8_t *p, unsigned n);
int wz_wifi_ready(void) { return connected && !pairing; }
/* Map-checked against the MAC DMA ceiling. A raw frame never exceeds 238 bytes.
 * fm1_wifi_rx leaves a frame longer than its buffer in the MAC and fails on
 * it at every later call, so the raw link's buffer holds any frame its RX
 * filter lets through from other networks: a group-addressed non-HT MPDU of
 * up to 2,346 bytes (802.11 frame body 2,312) plus the 16-byte RXWI, with a
 * margin for security headers. The IP build keeps its 1,024 bytes. */
enum { TX_MAX = WZ_WIFI_IP ? 576 : 240, RX_MAX = WZ_WIFI_IP ? 1024 : 2400 };
uint32_t wz_wifi_tx_dma[(FM1_WIFI_TX_HDR + TX_MAX) / 4];
uint32_t wz_wifi_rx_dma[(RX_MAX + 8) / 4 + 1];

static int due(uint32_t now, uint32_t deadline) { return (int32_t)(now - deadline) >= 0; }
static uint8_t *frame(void) { return (uint8_t *)wz_wifi_tx_dma + FM1_WIFI_TX_HDR; }
static int transmit(unsigned len, unsigned slot, int ack)
{
    if (!len || len > TX_MAX) return 0;
    fm1_wifi_tx_prepare(wz_wifi_tx_dma, len, slot, ack);
    return fm1_wifi_tx(wz_wifi_tx_dma) == 0;
}
#ifndef WZ_WIFI_TEST
static void random_bytes(uint8_t *p, uint8_t n)
{
    while (n) {
        uint32_t r = fm1_random_word();
        for (unsigned i = 0; i < 4 && n; ++i, --n, r >>= 8) *p++ = r;
    }
}
#else
extern void random_bytes(uint8_t *, uint8_t);
#endif

/* An authenticated payload: the type byte, then its body. A pairing link
 * carries only pairing messages, never FM-Link. */
static void payload_rx(const uint8_t *p, unsigned n)
{
    if (!n) return;
    if (p[0] == 0 && n == 1) last_rx = core_ms();
    if (pairing) {
        if (p[0] == 4) { last_rx = core_ms(); sas_rx(p + 1, n - 1); }
        return;
    }
    if ((p[0] == 1 && n > 1 && n <= 21) ||
        (p[0] == 3 && n > 9 && n <= 9 + WZ_FILE_BYTES &&
         (p[1] == WZ_FILE_REPLY || (p[1] == 0xbd && (p[2] & WZ_BULK)) ||
          (p[1] == WZ_REPLICA_REPLY && (p[2] & WZ_BULK))))) {
        last_rx = core_ms();
        core_fml_rx(p + 1, n - 1, fm1_ticks());
    }
}
/* One payload to the partner: type, then a and b. Defined by the transport. */
static int link_send(unsigned type, const uint8_t *a, unsigned an, const uint8_t *b, unsigned bn);
static void change_role(int next, uint32_t now);
#include "wz_sas.c"
/* The Wi-Fi side is on (fm1_wifi_up); nothing turns it off again. */
static int radio_up;
/* Shared start of each service pass: the role, bond and radio. 0 = off. */
static int prepare(int enabled, int host, uint32_t now)
{
    int next = enabled ? (host ? HOST : JOIN) : OFF;
    uint8_t code[8];
    if (sas_reset) {
        sas_reset = 0;
        if (role) change_role(OFF, now);
    }
    if (next && !pairing && !core_wifi_code(code)) next = OFF;
    if (next && !pairing && memcmp(code, current_code, sizeof code)) {
        if (role) change_role(OFF, now);
        memcpy(current_code, code, sizeof code);
    }
    if (next && !radio_up) {
        fm1_wifi_up(fm1_wlc_hi, fm1_wlc_c, FM1_WLC_N);
        radio_up = 1;
    }
    if (next != role) change_role(next, now);
    return role;
}
#if WZ_WIFI_IP
#include "wz_wifi_ip.c"
#else
#include "wz_link.c"
#endif

int wz_wifi_send(const uint8_t *p, uint32_t n)
{
    if (!wz_wifi_ready() || !p || !n || n > 20) return 0;
    return link_send(1, p, n, 0, 0);
}
int wz_wifi_file_send(const uint8_t header[8], const uint8_t *data, unsigned size)
{
    if (!wz_wifi_ready() || !size || size > WZ_FILE_BYTES) return 0;
    return link_send(3, header, 8, data, size);
}
int wz_wifi_peer(uint8_t id[7])
{
    if (!wz_wifi_ready()) return 0;
    memcpy(id, peer, 6);
    id[6] = 1;
    return 1;
}

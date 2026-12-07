/* SPDX-License-Identifier: GPL-3.0-only */
#include "radio.h"
#include <string.h>
#ifdef ACTION_RADIO_TEST
#include "fake_mac.h"
#else
#include "fm1_wifi.h"
#endif
#include "fm1_wifi_wlc.h"

static const uint8_t broadcast[6] = {255,255,255,255,255,255};
static const uint8_t oui[3] = {0x18,0xfe,0x34};
static const uint8_t application[] = {'W','Z','C','L',1};
enum { BODY = 39, PREFIX = BODY + sizeof(application), MAX_RX = 1024 };

int action_open(struct action_radio *r, const uint8_t own[6], const uint8_t peer[6],
                unsigned channel)
{
    if (!r || !own || !peer || !channel || channel > 11 ||
        (own[0] & 1) || (peer[0] & 1) || !memcmp(own, peer, 6)) return 0;
#ifndef ACTION_RADIO_TEST
    if ((uintptr_t)r < 0x01c08000u || (uintptr_t)r > FM1_WIFI_DMA_TOP - sizeof(*r)) return 0;
#endif
    memset(r, 0, sizeof(*r));
    memcpy(r->own, own, 6);
    memcpy(r->peer, peer, 6);
    fm1_wifi_up(fm1_wlc_hi, fm1_wlc_c, FM1_WLC_N);
    fm1_wifi_addr_wr(FM1_WIFI_ADDR_OWN, own, 0xff0000u);
    fm1_wifi_addr_wr(FM1_WIFI_ADDR_BSSID, broadcast, 0);
    fm1_wifi_set_channel(channel);
    fm1_wifi_mac_wr(FM1_WIFI_RX_FILTER, FM1_WIFI_RX_FILTER_STA);
    return 1;
}

int action_send(struct action_radio *r, const uint8_t *payload, unsigned length,
                uint32_t random_value)
{
    if (!payload || !length || length > 20) return 0;
    uint8_t *p = (uint8_t *)r->tx + FM1_WIFI_TX_HDR;
    memset(p, 0, 24);
    p[0] = 0xd0;  /* 802.11 Action management */
    memcpy(p + 4, r->peer, 6);
    memcpy(p + 10, r->own, 6);
    memcpy(p + 16, broadcast, 6);
    unsigned sequence = (r->sequence++ & 4095u) << 4;
    p[22] = sequence; p[23] = sequence >> 8;
    p[24] = 127; /* vendor-specific action */
    memcpy(p + 25, oui, 3);
    for (unsigned i = 0; i < 4; ++i) p[28+i] = random_value >> (8*i);
    p[32] = 221; /* vendor-specific element */
    p[33] = 5 + sizeof(application) + length;
    memcpy(p + 34, oui, 3);
    p[37] = 4; p[38] = 1; /* ESP-NOW type and version */
    memcpy(p + BODY, application, sizeof(application));
    memcpy(p + PREFIX, payload, length);
    fm1_wifi_tx_prepare(r->tx, PREFIX + length, 8, 1);
    return fm1_wifi_tx(r->tx) == 0;
}

unsigned action_receive(struct action_radio *r, uint8_t payload[20])
{
    int n = fm1_wifi_rx(r->rx, MAX_RX);
    if (n < (int)FM1_WIFI_RXWI || n > MAX_RX) return 0;
    const uint8_t *wi = (const uint8_t *)r->rx + 4, *p = wi + FM1_WIFI_RXWI;
    unsigned length = fm1_wifi_rx_mpdu_len(wi);
    if (length <= PREFIX || length > PREFIX + 20 || length + FM1_WIFI_RXWI > (unsigned)n)
        return 0;
    if (p[0] != 0xd0 || (p[1] & ~8u) || (p[22] & 15) ||
        memcmp(p+4, r->own, 6) || memcmp(p+10, r->peer, 6) || memcmp(p+16, broadcast, 6) ||
        p[24] != 127 || memcmp(p+25, oui, 3) || p[32] != 221 || p[33] != length-34 ||
        memcmp(p+34, oui, 3) || p[37] != 4 || p[38] != 1 ||
        memcmp(p+BODY, application, sizeof(application))) return 0;
    memcpy(payload, p + PREFIX, length - PREFIX);
    return length - PREFIX;
}

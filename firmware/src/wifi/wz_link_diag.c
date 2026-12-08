/* SPDX-License-Identifier: GPL-3.0-only
 * WZ_LINK_DIAG=1: the raw link's counters, its last frames and the MAC's
 * registers, read over USB-MIDI by the link diagnostics query (editor.c,
 * tools/linkdiag.py, docs/experiments/raw-link.md). Included by wz_link.c.
 * Main loop only: the service pass counts, wz_link_diag() reads. Nothing here
 * changes what the link sends or accepts, except the RX filter a query may
 * override until the next power-on.
 *
 * The reply body, version 1, little endian (tools/linkdiag.py decodes it):
 *    0  u8   version 1
 *    1  u8   flags: 1 diagnostics, 2 RX burst > 1, 4 MAC CCMP, 8 RX filter overridden, 16 registers read now
 *    2  u8   role (0 off, 1 join, 2 host), pairing, connected, keyed
 *    6  u8   SAS state, reason, target, hosts, have_pk, hello step
 *   12  u8   most frames taken in one pass, channel (registers read only)
 *   14  u16  RX buffer bytes
 *   16  u8[6] our address, then u8[6] the partner's
 *   28  u32  now (ms), ms since the partner's last frame, ms since the role started
 *   40  u32  the last bad RX length word as the DMA left it, the RX filter override (0 none)
 *   48  u32  x 11 registers: MAC 0x1004 0x1008 0x100C 0x1010 0x1014 0x1018 0x1400 0x1404 0x134C,
 *            then 0x14000 (RF paths) and 0x1405C (channel + 101)
 *   92  u32  x 10 the MAC's clear-on-read counters summed since power-on: CRC errors, PHY errors,
 *            false CCA, PLCP errors, duplicates, RX FIFO overflows, TX failed, beacons,
 *            TX acknowledged, TX retransmissions
 *  132  u32  x 5 TX status FIFO: entries, success, ACK required, ACK required and success, last entry
 *  152  u32  x DG_N software counters (the enum below, in order)
 *  316  8 x 36 bytes, oldest first: u32 ms, u16 MPDU length, i8 RSSI, u8 RXWI WCID, then the first
 *            28 bytes (the header and 4 body bytes) of a received frame addressed to us or carrying
 *            the wildcard BSSID
 *  604  'X', 24, then u32 x 6: transfers that found the TX DMA's done bit already set, transfers
 *            started < 2 ms after the previous one, the shortest and longest TX DMA wait (us, done
 *            transfers), the longest gap between two service passes with the link on since the
 *            previous query (ms; resets), the RX DMA's frame-waiting bit now (registers read only)
 * Later sections ('H', editor.c) follow as tag, length, data. */
enum { DG_PASS, DG_RX, DG_RX_ERR, DG_RX_SHORT, DG_BACKLOG,
       DG_NOT_DATA, DG_FLAGS, DG_BSSID, DG_GROUP_SRC, DG_SELF, DG_OTHER_UC,   /* receive()'s header checks */
       DG_BCAST, DG_TO_US, DG_PAIR_ROLE, DG_PAIR_PEER, DG_UNSEAL,
       DG_TX_BC, DG_TX_UC, DG_TX_ERR,
       DG_RX_TYPE, DG_TX_TYPE = DG_RX_TYPE + 11, DG_N = DG_TX_TYPE + 11 };
enum { DG_RING = 8, DG_SNAP = 28, DG_COUNTERS = 152, DG_FRAMES = DG_COUNTERS + 4 * DG_N,
       DG_BYTES = DG_FRAMES + DG_RING * (8 + DG_SNAP) };
enum { DX_STALE, DX_B2B, DX_TX_MIN, DX_TX_MAX, DX_GAP, DX_PEND, DX_N };
_Static_assert(DG_FRAMES == 316, "tools/linkdiag.py's layout");
static struct {
    uint32_t c[DG_N], mac[10], fifo[5], bad_word, filter, x[DX_N], tx_ms, pass_ms;
    uint8_t burst_max, ring_at;
    struct { uint32_t ms; uint16_t len; int8_t rssi; uint8_t wcid, h[DG_SNAP]; } ring[DG_RING];
} dg __attribute__((section(".pool")));
#define DIAG(i) (++dg.c[i])

static int send_frame(unsigned len, unsigned slot, int ack)
{
    unsigned t = len > HDR ? frame()[HDR] : 10;
    uint32_t now = core_ms();
    if (dg.tx_ms && now - dg.tx_ms < 2u) ++dg.x[DX_B2B];
    dg.tx_ms = now | 1u;
#ifndef WZ_WIFI_TEST
    if (fm1_wifi_rd(FM1_WIFI_WDMA1) & FM1_WIFI_TX_DONE) ++dg.x[DX_STALE];
    uint32_t t0 = FM1_T4_CNT;
#endif
    int ok = transmit(len, slot, ack);
#ifndef WZ_WIFI_TEST
    if (ok) {
        uint32_t us = (FM1_T4_CNT - t0) / FM1_TICKS_PER_US;
        if (us > dg.x[DX_TX_MAX]) dg.x[DX_TX_MAX] = us;
        if (!dg.x[DX_TX_MIN] || us < dg.x[DX_TX_MIN]) dg.x[DX_TX_MIN] = us ? us : 1u;
    }
#endif
    DIAG(DG_TX_TYPE + (t < 10 ? t : 10));
    DIAG(ack ? DG_TX_UC : DG_TX_BC);
    if (!ok) DIAG(DG_TX_ERR);
    return ok;
}
/* One received frame, judged as receive() will judge it. */
static void diag_rx(const uint8_t *rxwi, const uint8_t *p, unsigned len)
{
    unsigned to_us = !memcmp(p + 4, mac, 6), wild = !memcmp(p + 16, any, 6), t = p[HDR];
    if (to_us || wild) {
        unsigned i = dg.ring_at++ % DG_RING;
        dg.ring[i].ms = core_ms();
        dg.ring[i].len = (uint16_t)len;
        dg.ring[i].rssi = (int8_t)rxwi[8];
        dg.ring[i].wcid = rxwi[0];
        memset(dg.ring[i].h, 0, DG_SNAP);
        memcpy(dg.ring[i].h, p, len < DG_SNAP ? len : DG_SNAP);
    }
    if (p[0] != 0x08) { DIAG(DG_NOT_DATA); return; }
    if (p[1] & ~0x48u) { DIAG(DG_FLAGS); return; }
    if (!wild) { DIAG(DG_BSSID); return; }
    if (p[10] & 1) { DIAG(DG_GROUP_SRC); return; }
    if (!memcmp(p + 10, mac, 6)) { DIAG(DG_SELF); return; }
    if (!to_us && memcmp(p + 4, any, 6)) { DIAG(DG_OTHER_UC); return; }
    DIAG(to_us ? DG_TO_US : DG_BCAST);
    DIAG(DG_RX_TYPE + (t < 10 ? t : 10));
    if (pairing && (t == 0 || t == 4) && to_us) {
        if (role != HOST && !sas.target) DIAG(DG_PAIR_ROLE);
        else if ((connected || role != HOST) && memcmp(peer, p + 10, 6)) DIAG(DG_PAIR_PEER);
    }
}
static void diag_pass(unsigned taken)
{
    uint32_t now = core_ms();
    if (taken > dg.burst_max) dg.burst_max = (uint8_t)taken;
    if (dg.pass_ms && now - dg.pass_ms > dg.x[DX_GAP]) dg.x[DX_GAP] = now - dg.pass_ms;
    dg.pass_ms = now | 1u;
#ifndef WZ_WIFI_TEST
    if (fm1_wifi_rd(FM1_WIFI_WDMA1) & FM1_WIFI_RX_PEND) DIAG(DG_BACKLOG);   /* a frame still waits */
#endif
}
static uint8_t *put32(uint8_t *o, uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i) *o++ = (uint8_t)(v >> 8 * i);
    return o;
}
/* The reply body into o (max bytes); 0 if it does not fit. arg: none, or 01 and
 * a little-endian RX filter, written now and after every role change (0: the
 * link's own filter again). */
#ifndef WZ_WIFI_TEST
int ble_started(void);
#else
static int ble_started(void) { return 0; }
#endif
unsigned wz_link_diag(uint8_t *o, unsigned max, const uint8_t *arg, unsigned an)
{
    static const uint16_t regs[9] = {0x1004, 0x1008, 0x100C, 0x1010, 0x1014, 0x1018, 0x1400, 0x1404, 0x134C};
    uint32_t now = core_ms(), v;
    uint8_t *w;
    int hw;
    if (max < DG_BYTES + 2u + 4u * DX_N) return 0;
    if (an == 5 && arg[0] == 1) {
        dg.filter = (uint32_t)arg[1] | (uint32_t)arg[2] << 8 | (uint32_t)arg[3] << 16 | (uint32_t)arg[4] << 24;
        if (role) fm1_wifi_mac_wr(FM1_WIFI_RX_FILTER, dg.filter ? dg.filter : FM1_WIFI_RX_FILTER_STA);
    }
    hw = role && fm1_wifi_is_up();                  /* the MAC is clocked and set up by the link */
    memset(o, 0, DG_BYTES);
    o[0] = 1;
    o[1] = (uint8_t)(1 | (RX_BURST > 1 ? 2 : 0) | (WZ_LINK_HW_CCMP ? 4 : 0) | (dg.filter ? 8 : 0) | (hw ? 16 : 0) |
                     (ble_started() ? 32 : 0) | (radio_up ? 64 : 0));
    o[2] = role; o[3] = pairing; o[4] = connected; o[5] = keyed;
    o[6] = sas.state; o[7] = sas.reason; o[8] = sas.target; o[9] = sas.hosts; o[10] = sas.have_pk;
    o[11] = hs.step; o[12] = dg.burst_max;
    o[14] = (uint8_t)RX_MAX; o[15] = (uint8_t)(RX_MAX >> 8);
    memcpy(o + 16, mac, 6);
    memcpy(o + 22, peer, 6);
    w = put32(o + 28, now);
    w = put32(w, now - last_rx);
    w = put32(w, now - started);
    w = put32(w, dg.bad_word);
    w = put32(w, dg.filter);
    if (hw) {
        for (unsigned i = 0; i < 9; ++i) w = put32(w, fm1_wifi_mac_rd(regs[i]));
#ifndef WZ_WIFI_TEST
        o[13] = (uint8_t)fm1_wifi_channel();
        w = put32(w, fm1_wifi_rd(FM1_WL_EN));
        w = put32(w, fm1_wifi_rd(FM1_WIFI_CHAN));
#else
        w += 8;
#endif
        /* RX_STA_CNT0..2 and TX_STA_CNT0..1 (Ralink's, clear on read), low and high halves */
        for (unsigned i = 0; i < 5; ++i) {
            v = fm1_wifi_mac_rd(0x1700u + 4u * i);
            dg.mac[2 * i] += v & 0xFFFFu;
            dg.mac[2 * i + 1] += v >> 16;
        }
        /* TX_STA_FIFO, one entry per read: bit 0 valid, 5 success, 7 ACK required */
        for (unsigned i = 0; i < 32; ++i) {
            v = fm1_wifi_mac_rd(0x1718u);
            if (!(v & 1)) break;
            dg.fifo[0]++;
            dg.fifo[1] += v >> 5 & 1;
            dg.fifo[2] += v >> 7 & 1;
            dg.fifo[3] += v >> 5 & v >> 7 & 1;
            dg.fifo[4] = v;
        }
    } else {
#ifndef WZ_WIFI_TEST
        if (ble_started()) put32(w + 36, fm1_wifi_rd(FM1_WL_EN));   /* RF paths: bit 0 BT, bit 1 Wi-Fi */
#endif
        w += 44;
    }
    for (unsigned i = 0; i < 10; ++i) w = put32(w, dg.mac[i]);
    for (unsigned i = 0; i < 5; ++i) w = put32(w, dg.fifo[i]);
    for (unsigned i = 0; i < DG_N; ++i) w = put32(w, dg.c[i]);
    for (unsigned k = 0; k < DG_RING; ++k) {
        unsigned i = (dg.ring_at + k) % DG_RING;
        w = put32(w, dg.ring[i].ms);
        *w++ = (uint8_t)dg.ring[i].len;
        *w++ = (uint8_t)(dg.ring[i].len >> 8);
        *w++ = (uint8_t)dg.ring[i].rssi;
        *w++ = dg.ring[i].wcid;
        memcpy(w, dg.ring[i].h, DG_SNAP);
        w += DG_SNAP;
    }
#ifndef WZ_WIFI_TEST
    dg.x[DX_PEND] = hw ? (fm1_wifi_rd(FM1_WIFI_WDMA1) & FM1_WIFI_RX_PEND) != 0 : 0;
#endif
    *w++ = 'X';
    *w++ = 4u * DX_N;
    for (unsigned i = 0; i < DX_N; ++i) w = put32(w, dg.x[i]);
    dg.x[DX_GAP] = 0;
    return (unsigned)(w - o);
}

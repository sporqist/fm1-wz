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
/* TIMER4 ticks spent in the audio ISR since power-on (audio.c): a main-loop call it preempted is charged without it */
#ifdef WZ_WIFI_TEST
volatile uint32_t core_audio_isr_ticks;
#else
extern volatile uint32_t core_audio_isr_ticks;
#endif
void core_wifi_paired(void);
#include "fm1_wifi_wlc.h"

enum { OFF, JOIN, HOST };
enum { CHANNEL = 6, PLAIN = 8, KEYED = 1 };
static uint8_t current_code[8];
static uint8_t mac[6], peer[6], role, connected;
/* claim_firm: the panel's role is the one saved with the session (wz_link.c answers). settled: a bonded link came up
 * in the other role than the panel claimed; the link keeps it until the panel has taken it (wz_wifi_link_role). */
static uint8_t claim_firm, settled;
static uint32_t last_rx, beacon_at, retry_at, started, hello_at;
/* Guided pairing runs a public link that never reaches FM-Link (wz_sas.c). */
static uint8_t pairing, sas_reset;
static void sas_rx(const uint8_t *p, unsigned n);
int wz_wifi_ready(void) { return connected && !pairing; }
int wz_wifi_link_role(void) { return connected && !pairing ? role : 0; }
/* Map-checked against the MAC DMA ceiling. A raw frame never exceeds 238 bytes.
 * fm1_wifi_rx leaves a frame longer than its buffer in the MAC and fails on
 * it at every later call, so the raw link's buffer holds any frame its RX
 * filter lets through from other networks: a group-addressed non-HT MPDU of
 * up to 2,346 bytes (802.11 frame body 2,312) plus the 16-byte RXWI, with a
 * margin for security headers. The IP build keeps its 1,024 bytes. */
enum { TX_MAX = WZ_WIFI_IP ? 576 : 240, RX_MAX = WZ_WIFI_IP ? 1024 : 2400 };
/* The transmit path (docs/experiments/raw-link.md, "Transmit path"). The TX DMA reads a frame's buffer until its
 * done bit comes, and the MAC takes a transfer only when its packet buffer has room: a transfer started into a full
 * one stalls for as long as the air stays busy. So, as the vendor driver does (fm1_wifi.h fm1_wifi_tx_room), a
 * transfer starts only when the MAC has room, and a buffer is written again only after its done bit came.
 * TXQ buffers form a ring: frame() is always one that is neither queued nor the DMA's; transmit() queues it and
 * returns; tx_pump() starts the oldest queued frame when no transfer is open and the MAC has room, and frees buffers
 * when the open transfer completes. Nothing waits for the air: with TXQ - 1 frames queued or open, a frame is refused
 * and counted. One call costs at most TXQ - 1 starts, each followed by TX_SPIN_US of done-bit polling (a transfer
 * into a MAC with room takes microseconds), plus a few register reads. A transfer still open after TX_GIVE_UP_MS is
 * abandoned and counted; its buffer is used again. */
enum { TXQ = 4, TX_WORDS = (FM1_WIFI_TX_HDR + TX_MAX + 3) / 4, TX_SPIN_US = 40, TX_SPIN_POLLS = 400,
       TX_GIVE_UP_MS = 100 };
uint32_t wz_wifi_tx_dma[TXQ][TX_WORDS];
uint32_t wz_wifi_rx_dma[(RX_MAX + 8) / 4 + 1];
/* The transmit path's counters (since power-on; WZ_LINK_DIAG reports them): frames queued, refused (queue full),
 * transfers started, completed, frames that waited for MAC room, transfers abandoned, starts that found the done bit
 * set, the deepest queue, the shortest and longest transfer (us, start to the done bit seen), the longest main-loop
 * time in one transmit or service call (us; the query resets it), the MAC's TXRXQ_PCNT, TXRXQ_STA and PBF_DBG when
 * a frame last had to wait, then TX_STA_FIFO: entries, successes, ACK required, ACK required and success, the last;
 * then the longest such call by the wall clock (us; the query resets it). TXC_COST_US leaves out the time the audio ISR
 * took while the call ran: on hardware (2026-12-08) the wall-clock maximum was 944..1,070 us on every query while the
 * code between the two clock reads is register reads and at most TXQ - 1 spins of TX_SPIN_US, so the 1 ms was the
 * audio ISR rendering a half (5.8 ms budget) in the middle of a call, not the transmit path. */
enum { TXC_QUEUED, TXC_BUSY, TXC_STARTED, TXC_DONE, TXC_WAITED, TXC_ABANDONED, TXC_STALE, TXC_QMAX, TXC_US_MIN,
       TXC_US_MAX, TXC_COST_US, TXC_PCNT, TXC_STA, TXC_PBF, TXC_FIFO, TXC_FIFO_OK = TXC_FIFO + 1,
       TXC_FIFO_ACK, TXC_FIFO_ACK_OK, TXC_FIFO_LAST, TXC_WALL_US, TXC_N };
static struct {
    uint8_t put, start, free, open, waited;     /* ring positions (buffer = position % TXQ): [free, start) the open
                                                 * transfer, [start, put) queued, put the frame being built */
    uint32_t t0, ms0, c[TXC_N];
} txq;

static int due(uint32_t now, uint32_t deadline) { return (int32_t)(now - deadline) >= 0; }
static uint8_t *frame(void) { return (uint8_t *)wz_wifi_tx_dma[txq.put % TXQ] + FM1_WIFI_TX_HDR; }
/* 1 if no transfer is open: an open one is checked and, once done (or abandoned), its buffer freed */
static int tx_idle(void)
{
    if (!txq.open) return 1;
    if (fm1_wifi_tx_done()) {
        uint32_t us = (fm1_ticks() - txq.t0) / 24u;
        ++txq.c[TXC_DONE];
        if (us > txq.c[TXC_US_MAX]) txq.c[TXC_US_MAX] = us;
        if (!txq.c[TXC_US_MIN] || us < txq.c[TXC_US_MIN]) txq.c[TXC_US_MIN] = us ? us : 1u;
    } else if (core_ms() - txq.ms0 >= TX_GIVE_UP_MS) {
        fm1_wifi_tx_abort();
        ++txq.c[TXC_ABANDONED];
    } else return 0;
    txq.open = 0;
    txq.free = txq.start;
    return 1;
}
static void tx_pump(void)
{
    while (tx_idle() && txq.start != txq.put) {
        const uint32_t *b = wz_wifi_tx_dma[txq.start % TXQ];
        if (!fm1_wifi_tx_room(b)) {
            if (!txq.waited) {
                txq.waited = 1;
                ++txq.c[TXC_WAITED];
                txq.c[TXC_PCNT] = fm1_wifi_mac_rd(FM1_WIFI_TXRXQ_PCNT);
                txq.c[TXC_STA] = fm1_wifi_mac_rd(FM1_WIFI_TXRXQ_STA);
                txq.c[TXC_PBF] = fm1_wifi_mac_rd(FM1_WIFI_PBF_DBG);
            }
            return;
        }
        if (fm1_wifi_tx_done_bit()) ++txq.c[TXC_STALE];   /* (fm1_wifi_tx_start clears it first) */
        txq.waited = 0;
        fm1_wifi_tx_start(b);
        ++txq.start;
        ++txq.c[TXC_STARTED];
        txq.open = 1;
        txq.t0 = fm1_ticks();
        txq.ms0 = core_ms();
        for (unsigned i = 0; i < TX_SPIN_POLLS && fm1_ticks() - txq.t0 < TX_SPIN_US * 24u; ++i)
            if (fm1_wifi_tx_done_bit()) break;
    }
}
static void tx_cost(uint32_t t0, uint32_t isr0)
{
    uint32_t wall = fm1_ticks() - t0, isr = core_audio_isr_ticks - isr0;
    uint32_t us = (wall - (isr < wall ? isr : wall)) / 24u;
    if (us > txq.c[TXC_COST_US]) txq.c[TXC_COST_US] = us;
    if (wall / 24u > txq.c[TXC_WALL_US]) txq.c[TXC_WALL_US] = wall / 24u;
}
/* 1 (counted) if the queue cannot take another frame now */
static int tx_full(void)
{
    tx_pump();
    if ((uint8_t)(txq.put - txq.free) < TXQ - 1) return 0;
    ++txq.c[TXC_BUSY];
    return 1;
}
/* The frame built at frame(), queued: 1, or 0 if refused. It goes out in order; nothing writes it again before
 * its transfer completed. */
static int transmit(unsigned len, unsigned slot, int ack)
{
    uint32_t t0 = fm1_ticks(), isr0 = core_audio_isr_ticks;
    unsigned depth;
    if (!len || len > TX_MAX || tx_full()) return 0;
    fm1_wifi_tx_prepare(wz_wifi_tx_dma[txq.put % TXQ], len, slot, ack);
    ++txq.put;
    ++txq.c[TXC_QUEUED];
    depth = (uint8_t)(txq.put - txq.free);
    if (depth > txq.c[TXC_QMAX]) txq.c[TXC_QMAX] = depth;
    tx_pump();
    tx_cost(t0, isr0);
    return 1;
}
/* Each service pass (radio up): finish and start transfers, and drain the MAC's TX status FIFO. */
static void tx_service(void)
{
    uint32_t t0 = fm1_ticks(), isr0 = core_audio_isr_ticks;
    tx_pump();
    for (unsigned i = 0; i < 16; ++i) {
        uint32_t v = fm1_wifi_mac_rd(FM1_WIFI_TX_STA_FIFO);
        if (!(v & 1)) break;
        ++txq.c[TXC_FIFO];
        txq.c[TXC_FIFO_OK] += v >> 5 & 1;
        txq.c[TXC_FIFO_ACK] += v >> 7 & 1;
        txq.c[TXC_FIFO_ACK_OK] += v >> 5 & v >> 7 & 1;
        txq.c[TXC_FIFO_LAST] = v;
    }
    tx_cost(t0, isr0);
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
/* The coexistence table (the vendor's wlc.c, cpu.a, linked: switch_rf_coexistence_config_table writes table n's
 * priority and weight words to the WLC port while both RF paths are on). fm1_wifi_up writes table 0's words as
 * captured from wlc_main (fm1_wifi_wlc.h), the SDK's default. The SDK's own Wi-Fi + A2DP source application
 * (apps/wifi_story_machine/bt_ble/bt_decode.c, "audio bt emitter server open") switches to table 5 when its SBC
 * encoder opens; rf_coexistence_config.h: 5 = balanced mode 3, for EDR connected and mostly sending (0 = balanced
 * mode 1, Wi-Fi up and no EDR link; 6 the A2DP sink's; 7 while paging a device). The FM-1 is that source. */
#ifdef WZ_WIFI_TEST
unsigned wz_coex_switches, wz_coex_last = 0xff;
static void switch_rf_coexistence_config_table(uint8_t index) { ++wz_coex_switches; wz_coex_last = index; }
#else
void switch_rf_coexistence_config_table(uint8_t index);
#endif
static uint8_t coex_table;
void wz_wifi_coex(unsigned table)
{
    if (!radio_up || table == coex_table) return;
    switch_rf_coexistence_config_table((uint8_t)table);
    coex_table = (uint8_t)table;
}
/* Shared start of each service pass: the role, bond and radio. 0 = off. host: bit 0 the panel's role (HOST),
 * bit 1 that role is the one saved with the session (claim_firm). */
static int prepare(int enabled, int host, uint32_t now)
{
    int next = enabled ? (host & 1 ? HOST : JOIN) : OFF;
    uint8_t code[8];
    claim_firm = (uint8_t)(host >> 1 & 1);
    if (radio_up) tx_service();
    if (settled && (next == role || !connected)) settled = 0;
    if (settled && next) next = role;               /* the panel has not taken the settled role yet */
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
        coex_table = 0;                             /* (fm1_wifi_up: table 0's words) */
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
    if (!wz_wifi_ready() || !p || !n || n > 20 || tx_full()) return 0;   /* (full: refused before sealing) */
    return link_send(1, p, n, 0, 0);
}
int wz_wifi_file_send(const uint8_t header[8], const uint8_t *data, unsigned size)
{
    if (!wz_wifi_ready() || !size || size > WZ_FILE_BYTES || tx_full()) return 0;
    return link_send(3, header, 8, data, size);
}
/* The session needs the air: 2 a pairing with a partner picked (keys, comparison, approvals); 1 the link up, and for
 * BUSY_GRACE_MS after an approval or a drop the link on its way (back) up. 0 while a host waits for a guest, and once a
 * unit has waited that long for a partner (JOIN AT BOOT with the partner off). Called every main-loop pass. */
enum { BUSY_GRACE_MS = 10000 };
static uint32_t busy_at;
int wz_wifi_busy(void)
{
    uint32_t now = core_ms();
    if (pairing) {
        busy_at = 0;
        return sas.state >= WZ_SAS_LINK && sas.state <= WZ_SAS_DONE ? 2 : 0;
    }
    if (sas_bonded_at) {
        busy_at = sas_bonded_at;
        sas_bonded_at = 0;
    }
    if (connected) busy_at = now | 1u;
    else if (!role || (busy_at && now - busy_at >= BUSY_GRACE_MS)) busy_at = 0;
    return busy_at != 0;
}
int wz_wifi_peer(uint8_t id[7])
{
    if (!wz_wifi_ready()) return 0;
    memcpy(id, peer, 6);
    id[6] = 1;
    return 1;
}

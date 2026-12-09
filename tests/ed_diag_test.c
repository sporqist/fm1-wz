/* SPDX-License-Identifier: GPL-3.0-only */
/* The diagnostics reply (firmware/src/ed_diag.c) on the host, at its largest: the link's body with a full frame ring
 * and its 'X' section, every headphone counter at its widest, the reset record, and the remote panel's text at its
 * limit. Built under AddressSanitizer and UBSan (tests/ed_diag_test.py), with ed_diag and ed_diag_wire as ordinary
 * globals, so a write past either one fails. Checks the wire message: F0, 7-bit data, F7, within ed_diag_wire; the
 * unpacked reply's length, checksum and sections (the link's body, X, H, R, V); and that the headphone stream is
 * served while the reply waits for the USB queue (ota_idle). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define WZ_WIFI_SESSION 1
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
#define ED_DIAG_POOL
#ifndef ED_DIAG_SRC
#define ED_DIAG_SRC "ed_diag.c"
#endif

/* ---- what the reply reads: the core's counters and the radio's, every one at its widest ---- */
static uint32_t fm1_ms = 0xFFFFFFF0u;
#define FM1_TICKS_PER_US 24u
static struct {
    uint32_t prev_rst, boots, prev_stage, prev_page, prev_home, prev_frames, late, max_us, halves;
} felucca_dbg = {4, 77, 7, 3, 1, 5000, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
static struct { uint32_t rst_src, wdt_con; } fm1_boot = {0x20, 0x4D};
static volatile uint32_t audio_gap_max = 0xFFFFFFFFu, audio_max_us = 0xFFFFFFFFu;
static struct { uint32_t cpu_q8; } song = {0xFFFFFFFFu};
#include "ble/headphone_audio.h"
#include "ble/headphone_radio.h"
#include "wifi/wz_wifi.h"
void hp_audio_stats(unsigned v[HP_COUNT]) { for (unsigned i = 0; i < HP_COUNT; i++) v[i] = 0xFFFFFFFFu - i; }
unsigned hp_radio_peak(void) { return 0xFFFFFFFFu; }
unsigned hp_starts(void) { return 0xFFFFFFFFu; }
unsigned headphone_audio_packets(void) { return 0xFFFFFFFFu; }
unsigned headphone_audio_active(void) { return 1; }
int headphone_radio_rssi(void) { return -127; }
const char *headphone_radio_label(void) { return "RE-PAIR LAST ++++"; }   /* longer than the 15 bytes kept */
void hp_diag(uint32_t w[HP_DIAG_N]) { for (unsigned i = 0; i < HP_DIAG_N; i++) w[i] = 0xFFFFFFFFu - i; }
void hp_swi_diag(uint32_t w[HP_SWI_N]) { for (unsigned i = 0; i < HP_SWI_N; i++) w[i] = 0xFFFFFF00u + i; }
void hp_run_diag(uint32_t w[HP_RUN_N]) { for (unsigned i = 0; i < HP_RUN_N; i++) w[i] = 0xFFFFFE00u + i; }
#define ED_DIAG_STORE() 0xFFFFFFFFu
/* the supply registers the reset record reads (fm1_ble_hal.h on the device) */
static void fm1_irq_off(void) {}
static void fm1_irq_on(void) {}
static uint32_t fm1_p33_read(uint32_t reg) { return 0xA0u + reg; }
static unsigned yields;
void ble_headphone_render_yield(void) { ++yields; }

/* the link's body: exactly WZ_LINK_DIAG_BYTES, the frame ring full, its 'X' section last (wz_link_diag.c; its
 * length is checked against the real one in tests/wifi/linkdiag_test.py) */
unsigned wz_link_diag(uint8_t *o, unsigned max, const uint8_t *arg, unsigned an)
{
    (void)arg;
    (void)an;
    if (max < WZ_LINK_DIAG_BYTES) return 0;
    memset(o, 0xA5, WZ_LINK_DIAG_BYTES);
    o[0] = 1;
    o[WZ_LINK_DIAG_BYTES - 74] = 'X';
    o[WZ_LINK_DIAG_BYTES - 73] = 72;
    return WZ_LINK_DIAG_BYTES;
}

/* the remote panel (remote_panel.c): its reply as long as it may be */
enum { RP_BODY = 825 };
static const char *rp_cmd(const uint8_t *p, unsigned n) { (void)p; (void)n; return "ok"; }
static uint32_t rp_reply(uint8_t *o, uint32_t cap, const char *ack)
{
    (void)ack;
    memset(o, 'x', cap);
    return cap;
}

/* the update protocol's framing (ota.c), and a USB queue the host reads slowly */
static uint32_t ota_rd24(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16; }
static uint32_t ota_pack7(const uint8_t *in, uint32_t n, uint8_t *out)
{
    uint32_t acc = 0, nb = 0, o = 0;
    while (n--) {
        acc |= (uint32_t)*in++ << nb;
        nb += 8u;
        while (nb >= 7u) {
            out[o++] = (uint8_t)(acc & 0x7Fu);
            acc >>= 7;
            nb -= 7u;
        }
    }
    if (nb)
        out[o++] = (uint8_t)(acc & 0x7Fu);
    return o;
}
static uint32_t ota_unpack7(const uint8_t *in, uint32_t n, uint8_t *out, uint32_t max)
{
    uint32_t acc = 0, nb = 0, o = 0;
    while (n--) {
        acc |= (uint32_t)(*in++ & 0x7Fu) << nb;
        nb += 7u;
        if (nb >= 8u) {
            if (o < max)
                out[o] = (uint8_t)acc;
            o++;
            acc >>= 8;
            nb -= 8u;
        }
    }
    return o;
}
static int frame_done;
static void ota_frame_done(void) { ++frame_done; }
static int ed_ota_frame(const uint8_t *p, uint32_t n) { return n >= 3u && p[0] == 0x00u && p[1] == 0x32u && (p[2] & 3u) == 1u; }
static volatile uint8_t ota_idle_media;
static void ota_idle(void) { if (ota_idle_media) ble_headphone_render_yield(); }   /* (felucca.c's, the WDT fed too) */
static uint8_t sent[2048];
static uint32_t sent_n;
static int ota_wire_send(const uint8_t *p, uint32_t n)
{
    /* 64 packets queued, then a wait per packet as the host reads (usb_app8.c) */
    assert(n <= sizeof sent);
    memcpy(sent, p, n);
    sent_n = n;
    for (uint32_t k = 0; k * 3u < n; ++k)
        if (k >= 64u) ota_idle();
    return 0;
}

/* the vector-fault record (vec_diag.c) on a fake table and registers: the reply carries its 'V' section */
int ble_ui_link_role(void) { return 2; }
int ble_fml_ready(void) { return 1; }
unsigned headphone_radio_has_media(void) { return 1; }
static uint32_t vd_table[128], vd_rec_area[24];
enum { FM1_DIAG_ICFG63, FM1_DIAG_CACHE_CON, FM1_DIAG_SFC_CON, FM1_DIAG_C0_WR_ERR, FM1_DIAG_PRP_WR_ERR, FM1_DIAG_PRP_WR_ID,
       FM1_DIAG_AXI_RD_INV, FM1_DIAG_AXI_WR_INV };   /* (hal/fm1_ble_hal.h fm1_diag_reg) */
static uint32_t vd_fake_rd(uint32_t id) { return 0xA0u + id; }
#define VD_RD(id) vd_fake_rd(id)
#define VD_T4() 0u
#define VD_VEC(i) vd_table[(i)]
#define VD_REC ((vd_rec_t *)(void *)vd_rec_area)
#define VD_POOL
#include "vec_diag.c"

#include ED_DIAG_SRC

static uint32_t reply(const uint8_t *query, unsigned qn, uint8_t *body, unsigned cmd)
{
    uint8_t msg[1536];
    sent_n = 0;
    assert(ed_link_diag(query, qn));
    assert(sent_n >= 2 && sent[0] == 0xF0 && sent[sent_n - 1] == 0xF7 && sent_n <= sizeof ed_diag_wire);
    for (uint32_t i = 1; i + 1 < sent_n; ++i) assert(sent[i] < 0x80);
    uint32_t m = ota_unpack7(sent + 1, sent_n - 2, msg, sizeof msg);
    assert(m <= sizeof msg && m >= 7 && msg[0] == 0 && msg[1] == 0x59 && msg[2] == cmd);
    uint32_t n = msg[3] | (uint32_t)msg[4] << 8, s = 0;
    assert(m == n + 7 || m == n + 8);                   /* (the last 7-bit group may carry a spare byte) */
    for (uint32_t i = 0; i < n; ++i) s += msg[6 + i];
    assert((uint8_t)~s == msg[6 + n]);
    memcpy(body, msg + 6, n);
    return n;
}

int main(void)
{
    /* tools/linkdiag.py query() and the remote panel's read (tests/wifi/remote_test.py frames), between F0 and F7 */
    static const uint8_t link_query[] = {0x00, 0x32, 0x49, 0x00, 0x00, 0x00, 0x40, 0x7F};
    uint8_t panel_query[16], raw[8] = {0x00, 0x59, 0x13, 0x01, 0x00, 0x00, 0x00, 0xFF};
    unsigned pn = ota_pack7(raw, sizeof raw, panel_query);
    uint8_t body[1536];
    for (int round = 0; round < 3; ++round) {
        uint32_t n = reply(link_query, sizeof link_query, body, 0x12);
        printf("link reply: %u body bytes, %u on the wire (buffer %zu), %u headphone services while it waited\n",
               (unsigned)n, (unsigned)sent_n, sizeof ed_diag_wire, yields);
        assert(n == WZ_LINK_DIAG_BYTES + ED_DIAG_H + ED_DIAG_R + ED_DIAG_V && ED_DIAG_V == 2 + 4 * VD_WIRE);
        assert(body[0] == 1);                           /* the link's body */
        unsigned at = WZ_LINK_DIAG_BYTES - 74;
        char tags[8] = {0};
        unsigned k = 0;
        while (at + 2 <= n && k < 7) {
            tags[k++] = (char)body[at];
            at += 2u + body[at + 1];
        }
        assert(at == n && !strcmp(tags, "XHRV"));
        assert(body[n - ED_DIAG_V - ED_DIAG_R] == 'R' && body[n - ED_DIAG_V - ED_DIAG_R + 1] == 4 * ED_RESET_N);
        assert(body[n - ED_DIAG_V] == 'V' && body[n - ED_DIAG_V + 1] == 4 * VD_WIRE);
        assert(yields > 0 && !ota_idle_media);
        n = reply(panel_query, pn, body, 0x13);
        assert(n == RP_BODY);
    }
    printf("ok  the diagnostics reply at its largest stays within ed_diag and ed_diag_wire, carries X, H, R and V, and "
           "serves the headphone stream while it waits for USB\n");
    return 0;
}

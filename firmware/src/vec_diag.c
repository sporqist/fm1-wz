/* SPDX-License-Identifier: GPL-3.0-only */
/* WZ_LINK_DIAG=1 only: the vector-fault record (docs/experiments/vecfault.md). Since 2026-12-08 every CPU exception
 * recorded was the TIMER5 entry (VEC[63] = isr_timer5) landing on that address with high bits wrong (0x0000046e,
 * 0x0240046e, 0x02c0846e). lcd.c's scan looks at the top byte of each entry only. This adds, read-only and cheap:
 *
 *   - a shadow of the whole vector table, taken once after boot attached its vectors (the first main-loop pass,
 *     editor.c ed_service) and kept up to date by core_irq_attach (the only runtime attach: the BT/Wi-Fi libraries'
 *     request_irq and the headphone SWI); at the fault every entry is compared against it;
 *   - VEC[63]'s raw word at the fault, and the ICFG word that holds vector 63;
 *   - when the last SFC-off window ended (the flash driver switches XIP off: st_read's 256-byte reads, erase,
 *     program, the handshake's JEDEC read), in microseconds, and the last erase or program in milliseconds;
 *   - the radio state (Wi-Fi role and link, headphone stream and media channel);
 *   - read-only bus status: CACHE_CON, SFC_CON, the AXI invalid-access ids, the write-limit error counts and id.
 *
 * The record survives the reboot at the top of the pool region, above the last .pool object (app.ld and crt0 are
 * frozen, .noinit is full): nothing at runtime uses that headroom and main.c zeroes only up to _pool_end. A magic,
 * the exception count it belongs to (fm1_crash.count) and a checksum say whether it is this crash's. The diagnostics
 * reply carries it as section 'V' (ed_diag.c, tools/linkdiag.py VFIELDS), with the live comparison at query time.
 *
 * VD_RD / VD_T4 / VD_VEC / VD_REC are the device's registers (fm1_ble_hal.h fm1_diag_reg), TIMER4, table and record;
 * tests/vec_diag_test.c redefines them. */
#include <stdint.h>
#if FELUCCA_BLE
int ble_ui_link_role(void);                          /* ble/ble_core.h: the Wi-Fi link role (0 off, 1 join, 2 host) */
int ble_fml_ready(void);                             /* ble/ble_core.h: the link is up */
#endif
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
#include "ble/headphone_audio.h"
#include "ble/headphone_radio.h"
#endif

enum { VD_NVEC = 128, VD_T5 = 63 };
#define VD_MAGIC 0x31434556u                         /* "VEC1" */
enum { VD_SFC_READ = 1, VD_SFC_ERASE = 2, VD_SFC_PROG = 3, VD_SFC_ID = 4 };
enum { VD_SHADOW = 1, VD_SHADOW_OK = 2 };            /* vd_rec_t.cmp flags (bits 24..31) */
#define VD_NONE 0xFFFFFFFFu

typedef struct {
    uint32_t magic, count;   /* count: the fm1_crash.count this record belongs to */
    uint32_t vec63;          /* VEC[63] as read at the fault */
    uint32_t cmp;            /* entries unlike the shadow | first index << 8 | second index << 16 | flags << 24 */
    uint32_t bad1, exp1, bad2, exp2;   /* the first two such entries: the word read, the shadow's */
    uint32_t sfc_us;         /* us since the last SFC-off window ended (VD_NONE: none, or over 170 s) */
    uint32_t sfc;            /* that window's kind | windows since boot << 8 */
    uint32_t wr_ms;          /* ms since the last erase or program (VD_NONE: none since boot) */
    uint32_t radio;          /* Wi-Fi role (0 off, 1 join, 2 host) | link up << 2 | headphone stream << 8 | media << 9 */
    uint32_t attach;         /* runtime attaches | last index << 8 | ICFG at that attach << 16 */
    uint32_t attach_ms;      /* ms since that attach (VD_NONE: none) */
    uint32_t icfg63;         /* the ICFG word holding vector 63 (enable, priority) */
    uint32_t cache_con, sfc_con, axi_rd_inv, axi_wr_inv, c0_wr_err, prp_wr_err, prp_wr_id;
    uint32_t uptime_ms;      /* fm1_ms at the fault */
    uint32_t sum;
} vd_rec_t;
enum { VD_REC_WORDS = sizeof(vd_rec_t) / 4u };
_Static_assert(sizeof(vd_rec_t) == 4u * 24u, "24 words");

#ifndef VD_RD
#define VD_RD(id) fm1_diag_reg(id)
#define VD_T4() fm1_ticks()
#define VD_VEC(i) fm1_vec_read(i)
/* the pool region's last 128 bytes: app.ld POOL ends where the stack guard _guard0 starts */
extern uint32_t _pool_end[];
#define VD_REC_AT ((uintptr_t)_guard0 - 128u)
#define VD_REC ((uintptr_t)_pool_end <= VD_REC_AT ? (vd_rec_t *)VD_REC_AT : (vd_rec_t *)0)
#endif
#ifndef VD_POOL
#define VD_POOL __attribute__((section(".pool")))
#endif

/* runtime state: .pool (zeroed at boot), none of it in .data/.bss */
static struct {
    uint32_t shadow[VD_NVEC], sum, taken;
    uint32_t sfc_t4, sfc_ms, sfc_n, sfc_kind, wr_ms, wr_any;
    uint32_t att_n, att_last, att_icfg, att_ms;
} vd VD_POOL;

static uint32_t vd_sum(const uint32_t *w, uint32_t n)
{
    uint32_t s = 0x5A5A5A5Au, i;
    for (i = 0; i < n; i++)
        s = ((s << 5) | (s >> 27)) ^ w[i];
    return s;
}

/* after boot attached its vectors (editor.c ed_service, first pass) */
static void vd_snap(void)
{
    uint32_t i;
    if (vd.taken)
        return;
    for (i = 0; i < VD_NVEC; i++)
        vd.shadow[i] = VD_VEC(i);
    vd.sum = vd_sum(vd.shadow, VD_NVEC);
    vd.taken = 1;
}

/* core_ble_api.c core_irq_attach, after the write: the value attached is the value expected from now on */
static void vd_attached(uint32_t n, uint32_t h, uint32_t icfg, uint32_t now_ms)
{
    vd.att_n++;
    vd.att_last = n & 127u;
    vd.att_icfg = icfg & 0xFFFFu;
    vd.att_ms = now_ms;
    if (vd.taken) {
        vd.shadow[n & 127u] = h;
        vd.sum = vd_sum(vd.shadow, VD_NVEC);
    }
}

/* the end of an SFC-off window (XIP back on), still inside its IRQ-off section: felucca.c st_read, st_erase,
 * st_prog, ota_erase, ota_prog; ed_ident.c */
static void vd_sfc(uint32_t kind, uint32_t now_ms)
{
    vd.sfc_t4 = VD_T4();
    vd.sfc_ms = now_ms;
    vd.sfc_n++;
    vd.sfc_kind = kind;
    if (kind == VD_SFC_ERASE || kind == VD_SFC_PROG) {
        vd.wr_ms = now_ms;
        vd.wr_any = 1;
    }
}

/* every entry against the shadow: the mismatch count and the first two (index, word read, shadow's) */
static uint32_t vd_compare(uint32_t out[4])
{
    uint32_t i, n = 0, first = 0, second = 0;
    out[0] = out[1] = out[2] = out[3] = 0;
    if (!vd.taken)
        return 0;
    for (i = 0; i < VD_NVEC; i++) {
        uint32_t v = VD_VEC(i);
        if (v == vd.shadow[i])
            continue;
        if (!n) {
            first = i;
            out[0] = v;
            out[1] = vd.shadow[i];
        } else if (n == 1u) {
            second = i;
            out[2] = v;
            out[3] = vd.shadow[i];
        }
        n++;
    }
    return (n > 255u ? 255u : n) | first << 8 | second << 16 |
           (uint32_t)(VD_SHADOW | (vd_sum(vd.shadow, VD_NVEC) == vd.sum ? VD_SHADOW_OK : 0u)) << 24;
}

static uint32_t vd_since_us(uint32_t t4_then, uint32_t ms_then, uint32_t ms_now)
{
    if (ms_now - ms_then > 170000u)                  /* TIMER4 wraps every 178.96 s */
        return VD_NONE;
    return (VD_T4() - t4_then) / 24u;
}

static uint32_t vd_radio(void)
{
    uint32_t r = 0;
#if FELUCCA_BLE
    r |= (uint32_t)ble_ui_link_role() & 3u;
    r |= (uint32_t)!!ble_fml_ready() << 2;
#endif
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
    r |= (uint32_t)!!headphone_audio_active() << 8;
    r |= (uint32_t)!!headphone_radio_has_media() << 9;
#endif
    return r;
}

/* the whole record, its checksum last; count: the exception it is for */
static void vd_fill(vd_rec_t *r, uint32_t count, uint32_t now_ms)
{
    uint32_t c[4];
    r->magic = VD_MAGIC;
    r->count = count;
    r->vec63 = VD_VEC(VD_T5);
    r->cmp = vd_compare(c);
    r->bad1 = c[0];
    r->exp1 = c[1];
    r->bad2 = c[2];
    r->exp2 = c[3];
    r->sfc_us = vd.sfc_n ? vd_since_us(vd.sfc_t4, vd.sfc_ms, now_ms) : VD_NONE;
    r->sfc = vd.sfc_kind | (vd.sfc_n & 0xFFFFFFu) << 8;
    r->wr_ms = vd.wr_any ? now_ms - vd.wr_ms : VD_NONE;
    r->radio = vd_radio();
    r->attach = (vd.att_n & 0xFFu) | vd.att_last << 8 | vd.att_icfg << 16;
    r->attach_ms = vd.att_n ? now_ms - vd.att_ms : VD_NONE;
    r->icfg63 = VD_RD(FM1_DIAG_ICFG63);
    r->cache_con = VD_RD(FM1_DIAG_CACHE_CON);
    r->sfc_con = VD_RD(FM1_DIAG_SFC_CON);
    r->axi_rd_inv = VD_RD(FM1_DIAG_AXI_RD_INV);
    r->axi_wr_inv = VD_RD(FM1_DIAG_AXI_WR_INV);
    r->c0_wr_err = VD_RD(FM1_DIAG_C0_WR_ERR);
    r->prp_wr_err = VD_RD(FM1_DIAG_PRP_WR_ERR);
    r->prp_wr_id = VD_RD(FM1_DIAG_PRP_WR_ID);
    r->uptime_ms = now_ms;
    r->sum = vd_sum(&r->magic, VD_REC_WORDS - 1u);
}

/* lcd.c lcd_vecscan_take: main.c fm1_fault's red screen, IRQs off, right after fm1_fault_c filled fm1_crash */
static void vd_fault(uint32_t count, uint32_t now_ms)
{
    vd_rec_t *r = VD_REC;
    if (r)
        vd_fill(r, count, now_ms);
}

/* the stored record is the last exception's: its magic, its checksum, and fm1_crash.count */
static int vd_valid(const vd_rec_t *r, uint32_t count)
{
    return r && r->magic == VD_MAGIC && r->count == count && count && r->sum == vd_sum(&r->magic, VD_REC_WORDS - 1u);
}

/* the 'V' section's words (ed_diag.c): the stored record's words 1..22 (count .. uptime_ms; all 0 when it is not this
 * exception's), then now: the comparison word, VEC[63], SFC-off windows since boot, the runtime attaches */
enum { VD_WIRE = (VD_REC_WORDS - 2) + 4 };
static void vd_words(uint32_t w[VD_WIRE], uint32_t crash_count, uint32_t now_ms)
{
    const vd_rec_t *r = VD_REC;
    uint32_t i, c[4], secs = vd.att_n ? (now_ms - vd.att_ms) / 1000u : 0xFFFFu;
    const uint32_t *s = r ? &r->count : 0;
    int ok = vd_valid(r, crash_count);
    for (i = 0; i < VD_REC_WORDS - 2u; i++)
        w[i] = ok ? s[i] : 0u;
    w[VD_REC_WORDS - 2u] = vd_compare(c);
    w[VD_REC_WORDS - 1u] = VD_VEC(VD_T5);
    w[VD_REC_WORDS] = vd.sfc_n;
    w[VD_REC_WORDS + 1u] = (vd.att_n & 0xFFu) | vd.att_last << 8 | (secs > 0xFFFFu ? 0xFFFFu : secs) << 16;
}

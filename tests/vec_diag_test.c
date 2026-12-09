/* SPDX-License-Identifier: GPL-3.0-only */
/* The vector-fault record (firmware/src/vec_diag.c) on the host, under AddressSanitizer and UBSan (tests/vec_diag_test.py):
 * a fake vector table, fake registers and a fake record area stand in for FM1_VEC, the SFRs and the pool's top. Checks
 * that the comparison finds the corrupted entries the hardware records showed (VEC[63] 0x0200046e read as 0x0000046e,
 * 0x0240046e, 0x02c0846e) with the shadow's value next to them; that a runtime attach moves the shadow; that a damaged
 * shadow is flagged; the SFC-off and erase/program times across a TIMER4 wrap; the radio bits; and that the reply's
 * words carry the stored record only when it is the last exception's (magic, count, checksum) and zeros otherwise. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define WZ_WIFI_SESSION 1
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
static int role = 2, ready = 1, hp_active = 1, hp_media = 0;
int ble_ui_link_role(void) { return role; }
int ble_fml_ready(void) { return ready; }
unsigned headphone_audio_active(void) { return (unsigned)hp_active; }
unsigned headphone_radio_has_media(void) { return (unsigned)hp_media; }

static uint32_t table[128], t4, icfg7 = 0x9u << 28, sfc_con = 0x0000020Fu;
static uint32_t rec_area[24];
static int rec_room = 1;
enum { FM1_DIAG_ICFG63, FM1_DIAG_CACHE_CON, FM1_DIAG_SFC_CON, FM1_DIAG_C0_WR_ERR, FM1_DIAG_PRP_WR_ERR, FM1_DIAG_PRP_WR_ID,
       FM1_DIAG_AXI_RD_INV, FM1_DIAG_AXI_WR_INV };   /* (hal/fm1_ble_hal.h fm1_diag_reg) */
static uint32_t fake_rd(uint32_t id)
{
    switch (id) {
    case FM1_DIAG_ICFG63: return icfg7;
    case FM1_DIAG_CACHE_CON: return 0x4000u;
    case FM1_DIAG_SFC_CON: return sfc_con;
    case FM1_DIAG_AXI_RD_INV: return 0x11u;
    case FM1_DIAG_AXI_WR_INV: return 0x22u;
    case FM1_DIAG_C0_WR_ERR: return 3u;
    case FM1_DIAG_PRP_WR_ERR: return 4u;
    case FM1_DIAG_PRP_WR_ID: return 5u;
    default: assert(!"a register vec_diag.c does not list"); return 0;
    }
}
#define VD_RD(id) fake_rd(id)
#define VD_T4() t4
#define VD_VEC(i) table[(i)]
#define VD_REC (rec_room ? (vd_rec_t *)(void *)rec_area : (vd_rec_t *)0)
#define VD_POOL
#include "vec_diag.c"

static const uint32_t STUBS = 0x02001000u, T5 = 0x0200046Eu;
static void boot_table(void)
{
    for (uint32_t i = 0; i < 128u; i++)
        table[i] = STUBS + 6u * i;             /* fm1_irq_init: every vector a fatal stub */
    table[11] = 0x02000480u;                   /* ALNK0 */
    table[63] = T5;                            /* TIMER5 */
}

int main(void)
{
    uint32_t c[4], w[VD_WIRE];
    _Static_assert(VD_WIRE == 26, "tools/linkdiag.py VFIELDS: 22 stored words, 4 live");
    boot_table();

    /* before the shadow: nothing compared, no flag */
    assert(vd_compare(c) == 0 && !c[0]);
    vd_snap();
    assert(vd_compare(c) == (uint32_t)(VD_SHADOW | VD_SHADOW_OK) << 24);
    table[63] = 0xDEADu;
    vd_snap();                                 /* once only: a second call does not retake it */
    assert(vd.shadow[63] == T5);
    table[63] = T5;

    /* the faulting values of 2026-12-08/09, one at a time */
    static const uint32_t seen[] = {0x0000046Eu, 0x0240046Eu, 0x02C0846Eu};
    for (unsigned k = 0; k < 3u; k++) {
        table[63] = seen[k];
        uint32_t r = vd_compare(c);
        assert((r & 0xFFu) == 1u && (r >> 8 & 0xFFu) == 63u && r >> 24 == (VD_SHADOW | VD_SHADOW_OK));
        assert(c[0] == seen[k] && c[1] == T5 && !c[2] && !c[3]);
    }
    /* two and three entries: the count is all of them, the first two are kept */
    table[5] = 0x1234u;
    table[63] = 0x0000046Eu;
    table[100] = 0u;
    uint32_t r = vd_compare(c);
    assert((r & 0xFFu) == 3u && (r >> 8 & 0xFFu) == 5u && (r >> 16 & 0xFFu) == 63u);
    assert(c[0] == 0x1234u && c[1] == STUBS + 30u && c[2] == 0x0000046Eu && c[3] == T5);
    boot_table();

    /* a runtime attach (request_irq through core_irq_attach): the table and the shadow move together */
    table[29] = 0x02050000u;
    vd_attached(29, 0x02050000u, 0x1A5u, 5000u);
    assert((vd_compare(c) & 0xFFu) == 0u);
    assert(vd.att_n == 1u && vd.att_last == 29u && vd.att_icfg == 0x1A5u);

    /* a damaged shadow is flagged, its own mismatch reported */
    vd.shadow[7] ^= 1u;
    r = vd_compare(c);
    assert(r >> 24 == VD_SHADOW && (r & 0xFFu) == 1u && (r >> 8 & 0xFFu) == 7u);
    vd.shadow[7] ^= 1u;

    /* SFC-off window and erase / program times; TIMER4 (24 MHz) wraps */
    t4 = 0xFFFFFF00u;
    vd_sfc(VD_SFC_READ, 10000u);
    t4 = 0x00000100u + 24u * 100u;             /* 0x200 ticks across the wrap, then 100 us */
    vd_rec_t *rec = (vd_rec_t *)(void *)rec_area;
    vd_fault(1u, 10001u);
    assert(rec->sfc_us == (0x200u + 2400u) / 24u && (rec->sfc & 0xFFu) == VD_SFC_READ && rec->sfc >> 8 == 1u);
    assert(rec->wr_ms == VD_NONE);             /* reads only so far */
    vd_fault(1u, 10000u + 170001u);            /* too long ago for TIMER4 to say */
    assert(rec->sfc_us == VD_NONE);
    vd_sfc(VD_SFC_ERASE, 20000u);
    vd_sfc(VD_SFC_READ, 20010u);
    vd_fault(1u, 20500u);
    assert(rec->wr_ms == 500u && (rec->sfc & 0xFFu) == VD_SFC_READ && rec->sfc >> 8 == 3u);
    vd_sfc(VD_SFC_PROG, 20600u);
    vd_fault(1u, 20601u);
    assert(rec->wr_ms == 1u);

    /* the record at a fault: VEC[63], the comparison, radio, attach, registers, checksum */
    role = 1, ready = 0, hp_active = 0, hp_media = 1;
    table[63] = 0x0240046Eu;
    vd_fault(7u, 30000u);
    assert(rec->magic == VD_MAGIC && rec->count == 7u && rec->vec63 == 0x0240046Eu);
    assert((rec->cmp & 0xFFu) == 1u && rec->bad1 == 0x0240046Eu && rec->exp1 == T5);
    assert(rec->radio == (1u | 1u << 9));
    assert(rec->attach == (1u | 29u << 8 | 0x1A5u << 16) && rec->attach_ms == 25000u);
    assert(rec->icfg63 == icfg7 && rec->cache_con == 0x4000u && rec->sfc_con == sfc_con);
    assert(rec->axi_rd_inv == 0x11u && rec->axi_wr_inv == 0x22u && rec->c0_wr_err == 3u && rec->prp_wr_err == 4u &&
           rec->prp_wr_id == 5u && rec->uptime_ms == 30000u);
    assert(vd_valid(rec, 7u) && !vd_valid(rec, 6u) && !vd_valid(rec, 0u));
    table[63] = T5;                            /* (the fault reboots; the table is whole again) */

    /* the reply's words: the stored record for its exception, the live state after it */
    vd_words(w, 7u, 31000u);
    assert(w[0] == 7u && w[1] == 0x0240046Eu && w[3] == 0x0240046Eu && w[4] == T5 && w[21] == 30000u);
    assert(w[22] == (uint32_t)(VD_SHADOW | VD_SHADOW_OK) << 24 && w[23] == T5 && w[24] == vd.sfc_n);
    assert(w[25] == (1u | 29u << 8 | 26u << 16));
    vd_words(w, 8u, 31000u);                   /* a later exception without a record of its own */
    for (unsigned i = 0; i < 22u; i++) assert(!w[i]);
    rec_area[5] ^= 1u;                         /* a damaged record */
    vd_words(w, 7u, 31000u);
    for (unsigned i = 0; i < 22u; i++) assert(!w[i]);
    rec_room = 0;                              /* the pool grew into the record's place: nothing written or read */
    vd_fault(9u, 32000u);
    vd_words(w, 9u, 32000u);
    for (unsigned i = 0; i < 22u; i++) assert(!w[i]);
    assert(w[23] == T5);
    printf("ok  vec_diag: the shadow comparison finds 0x0000046e / 0x0240046e / 0x02c0846e in VEC[63] with the attached "
           "value beside them, follows runtime attaches, flags a damaged shadow; SFC and erase times across the TIMER4 "
           "wrap; the reply carries the record only for its own exception\n");
    return 0;
}

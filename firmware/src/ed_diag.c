/* SPDX-License-Identifier: GPL-3.0-only */
/* WZ_LINK_DIAG=1 (a Wi-Fi diagnostics build): the reply to the raw link's diagnostics query (command 0x12) and to the
 * remote panel (0x13), included by editor.c. Its own file so tests/ed_diag_test.c can build it on the host, under
 * AddressSanitizer, against stubs of the radio, headphone and USB calls it makes. */
#include "wifi/wz_wifi.h"
#include "ble/headphone_audio.h"
#include "ble/headphone_radio.h"
#ifndef HP_EXTRA_START
#define HP_EXTRA_START 0
#endif
/* After the link's body, the headphone stream's counters, the console's `phones stats`
 * (docs/experiments/headphone-queues.md): 'H', the length, then little-endian u32s: now (ms), the HP_COUNT
 * hp_audio_stats() values (hz frame_b pcm_f sbc_b pcm_max sbc_max drops full early source age_ms pull_ms
 * pull_max_ms gap_ms encode_us prev_drops prev_full prev_pull_ms), radio_ms, starts, dma_late, dma_gap_us
 * (since the previous query: it resets, as the console's does), mix_us (since boot), mix_q_us (the longest
 * render since the previous query; resets), cpu_q8 (render load, 256 = a whole half), halves, packets, active,
 * the ACL RSSI (-127: none), extra_start, then the appended hp_audio_stats() values (bitpool bitpool_min
 * low_frames shed shed_events drop_events queue_ms queue_max_ms), the BR/EDR power level (HP_BT_TX_LEVEL), then
 * the reconnect record (headphone_radio.h hp_diag: last failure, failure counts, last disconnect, key, retry_ms,
 * next attempt, state, ms in state), the Bluetooth store (dirty | copy in charge << 8 | failed writes << 16: a key
 * not yet in flash shows dirty 1), the encoder's software interrupt (headphone_audio.h hp_swi_diag: runs, the longest
 * run in us, main-loop fallback pends, runs put off by a pull, the longest gap between pulls since the previous query),
 * the longest SDK run since the previous query (hp_run_diag: us, what, its timer or callback, a PC inside it, where
 * its time went), then the state label (16 bytes, NUL padded). Older readers take the words they know and the label
 * at the end. 59 words is the most the one-byte length allows. */
#ifndef ED_DIAG_STORE
#define ED_DIAG_STORE() ((uint32_t)bt_st.dirty | (uint32_t)bt_st.cur << 8 | (uint32_t)bt_st.fails << 16)
#endif
enum { ED_PHONES_N = 1 + HP_COUNT + 13 + HP_DIAG_N + 1 + HP_SWI_N + HP_RUN_N };
_Static_assert(4u * ED_PHONES_N + 16u <= 255u, "one-byte section length");
_Static_assert(HP_DIAG_N == 8 && HP_SWI_N == 5 && HP_RUN_N == 5 && ED_PHONES_N <= 59,
               "tools/linkdiag.py PHONES: the reconnect record's 9 words, the software interrupt's 5, the run's 5");
static uint32_t ed_diag_phones(uint8_t *o)
{
    unsigned v[HP_COUNT];
    uint32_t w[ED_PHONES_N], n = 0, i;
    const char *label = headphone_radio_label();
    hp_audio_stats(v);
    w[n++] = fm1_ms;
    for (i = 0; i < HP_WIRE_OLD; i++)
        w[n++] = v[i];
    w[n++] = hp_radio_peak();
    w[n++] = hp_starts();
    w[n++] = felucca_dbg.late;
    w[n++] = audio_gap_max / FM1_TICKS_PER_US;
    audio_gap_max = 0;
    w[n++] = felucca_dbg.max_us;
    w[n++] = audio_max_us;
    audio_max_us = 0;
    w[n++] = song.cpu_q8;
    w[n++] = felucca_dbg.halves;
    w[n++] = headphone_audio_packets();
    w[n++] = headphone_audio_active();
    w[n++] = (uint32_t)headphone_radio_rssi();
    w[n++] = HP_EXTRA_START;
    for (i = HP_WIRE_OLD; i < HP_COUNT; i++)
        w[n++] = v[i];
    w[n++] = HP_BT_TX_LEVEL;
    hp_diag(w + n);
    n += HP_DIAG_N;
    w[n++] = ED_DIAG_STORE();
    hp_swi_diag(w + n);
    n += HP_SWI_N;
    hp_run_diag(w + n);
    n += HP_RUN_N;
    o[0] = 'H';
    o[1] = (uint8_t)(4u * ED_PHONES_N + 16u);
    for (i = 0; i < 4u * ED_PHONES_N; i++)
        o[2 + i] = (uint8_t)(w[i / 4u] >> 8u * (i % 4u));
    for (i = 0; i < 16u; i++)
        o[2 + 4u * ED_PHONES_N + i] = 0;
    for (i = 0; label && i < 15u && label[i]; i++)
        o[2 + 4u * ED_PHONES_N + i] = (uint8_t)label[i];
    return 2u + 4u * ED_PHONES_N + 16u;
}
/* Then why the unit last restarted ('R', 52 bytes, little-endian u32s): the P33 reset source found at this boot (bit 0
 * power-on, 2 watchdog, 6 soft), RST_SRC (bit 5 soft), the boot count, the main loop's breadcrumbs as the reset left
 * them (stage, page, home, UI frames: felucca_dbg prev_*), and the watchdog record (audio.c wz_wdt: the boot that
 * captured it, the radio step it was in, the BT task, the interrupted PC and its UI frame; 0 when none). */
/* ... then the CPU exception record (fm1_irq.h fm1_crash, .noinit: fm1_fault_c fills it, main.c fm1_fault shows it
 * red for 4 s and reboots "soft"; the console was its only reader): count, vector, PC, RETS, EMU_MSG, DBG_MSG, SP,
 * uptime at the fault, the last four branch-trace PCs; all 0 when no exception was ever recorded. */
enum { ED_RESET_N = 63 };   /* at most 63: the length byte */
_Static_assert(4 * ED_RESET_N <= 255, "the R section's length is one byte");
/* (lcd.c lcd_vecscan: the vector table as the last exception found it) */
static uint32_t ed_diag_reset(uint8_t *o)
{
    uint32_t w[ED_RESET_N] = {felucca_dbg.prev_rst, fm1_boot.rst_src, felucca_dbg.boots, felucca_dbg.prev_stage,
                              felucca_dbg.prev_page, felucca_dbg.prev_home, felucca_dbg.prev_frames};
    uint32_t i;
#if defined(__PI32V2__) && FELUCCA_BLE
    w[7] = wz_wdt.boot;
    w[8] = wz_wdt.saved_op;
    w[9] = wz_wdt.saved_task;
    w[10] = wz_wdt.saved_pc;
    w[11] = wz_wdt.saved_frame;
#endif
    w[12] = fm1_boot.wdt_con;
#if defined(__PI32V2__) && FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
    ble_fault_record(w + 13);                      /* a BT library assert or reset request reboots "soft" (ble_port.c) */
#endif
#ifdef FM1_CRASH_MAGIC
    if (fm1_crash.magic == FM1_CRASH_MAGIC) {
        w[17] = fm1_crash.count;
        w[18] = fm1_crash.vec;
        w[19] = fm1_crash.pc;
        w[20] = fm1_crash.rets;
        w[21] = fm1_crash.emu;
        w[22] = fm1_crash.dbg;
        w[23] = fm1_crash.sp;
        w[24] = fm1_crash.uptime_ms;
        for (i = 0; i < 4u; i++)
            w[25 + i] = fm1_crash.etm[i];
        w[29] = fm1_crash.psr << 16 | (fm1_crash.icfg & 0xFFFFu);
        if (lcd_vecscan.count == fm1_crash.count) {
            w[30] = lcd_vecscan.bad;
            w[31] = lcd_vecscan.first;
            w[32] = lcd_vecscan.val;
            w[33] = lcd_vecscan.prev;
            w[34] = lcd_vecscan.next;
        }
        w[35] = lcd_vecscan.count;
    }
#endif
    {   /* the analog supply settings now (P33 P3_ANA_CON0..9, then P3_VLVD_CON 0x11; vendor p33.h): bytes, low first */
        uint32_t k;
        fm1_irq_off();
        for (k = 0; k < 11u; k++)
            w[36 + k / 4u] |= (uint32_t)fm1_p33_read(k < 10u ? k : 0x11u) << 8u * (k % 4u);
        fm1_irq_on();
    }
#if defined(__PI32V2__) && FELUCCA_BLE
    {   /* the attached interrupt vectors now (fm1_ble_hal.h fm1_vec_read): index << 24 | the low 24 bits of the
         * handler, the unattached ones (fm1_irq.h fatal stubs, 6 bytes each) left out; up to 24 */
        uint32_t k, n = 0, stubs = (uint32_t)(uintptr_t)fm1_fatal_stubs;
        for (k = 0; k < 128u && n < 24u; k++) {
            uint32_t v = fm1_vec_read(k);
            if (v >= stubs && v < stubs + 6u * 128u)
                continue;
            w[39 + n++] = k << 24 | (v & 0xFFFFFFu);
        }
    }
#endif
    o[0] = 'R';
    o[1] = (uint8_t)(4u * ED_RESET_N);
    for (i = 0; i < 4u * ED_RESET_N; i++)
        o[2 + i] = (uint8_t)(w[i / 4u] >> 8u * (i % 4u));
    return 2u + 4u * ED_RESET_N;
}
/* Then the vector-fault record ('V', vec_diag.c vd_words: little-endian u32s): the stored record of the last exception
 * (all 0 when the stored one is not fm1_crash.count's), then the live comparison against the shadow, VEC[63] now, the
 * SFC-off windows since boot and the runtime attaches. Only where vec_diag.c is part of the build. */
#ifdef VD_MAGIC
enum { ED_DIAG_V = 2 + 4 * VD_WIRE };
_Static_assert(4 * VD_WIRE <= 255, "the V section's length is one byte");
static uint32_t ed_diag_vec(uint8_t *o)
{
    uint32_t w[VD_WIRE], i;
#ifdef FM1_CRASH_MAGIC
    vd_words(w, fm1_crash.magic == FM1_CRASH_MAGIC ? fm1_crash.count : 0u, fm1_ms);
#else
    vd_words(w, 0u, fm1_ms);
#endif
    o[0] = 'V';
    o[1] = (uint8_t)(4u * VD_WIRE);
    for (i = 0; i < 4u * VD_WIRE; i++)
        o[2 + i] = (uint8_t)(w[i / 4u] >> 8u * (i % 4u));
    return 2u + 4u * VD_WIRE;
}
#else
enum { ED_DIAG_V = 0 };
#endif
/* The whole reply always fits: the link's body (WZ_LINK_DIAG_BYTES), then 'H' and 'R' (hardware, 2026-12-08: the 'H'
 * fields had grown past the old 880-byte buffer and the reset record was left out without a word). The wire buffer
 * holds the reply packed seven bits a byte, between F0 and F7. */
enum { ED_DIAG_H = 2 + 4 * ED_PHONES_N + 16, ED_DIAG_R = 2 + 4 * ED_RESET_N,
       ED_DIAG_BODY = WZ_LINK_DIAG_BYTES + ED_DIAG_H + ED_DIAG_R + ED_DIAG_V, ED_DIAG_WIRE = 2 + ((7 + ED_DIAG_BODY) * 8 + 6) / 7 };
_Static_assert(ED_DIAG_BODY >= RP_BODY && ED_DIAG_BODY < 65536, "ed_diag holds either reply");
#ifndef ED_DIAG_POOL
#define ED_DIAG_POOL __attribute__((section(".pool")))
#endif
static uint8_t ed_diag[7 + ED_DIAG_BODY] ED_DIAG_POOL, ed_diag_wire[ED_DIAG_WIRE] ED_DIAG_POOL;
_Static_assert(ED_DIAG_WIRE >= 2 + ((7 + ED_DIAG_BODY) * 8 + 6) / 7, "F0, the packed reply, F7");
static int ed_link_diag(const uint8_t *p, uint32_t n)
{
    uint8_t q[16];
    uint32_t d, i, s = 0;
    if (n < 8u || n > 20u || !ed_ota_frame(p, n))
        return 0;
    d = ota_unpack7(p, n, q, sizeof q);
    if (d < 7u || d > sizeof q || q[1] != 0x59u || (q[2] != 0x12u && q[2] != 0x13u) || ota_rd24(q + 3) + 7u != d)
        return 0;
    for (i = 6; i + 1u < d; i++)
        s += q[i];
    if ((uint8_t)~s != q[d - 1u])
        return 0;
    ota_frame_done();                      /* decoded: the slot is free while the reply goes out */
    if (q[2] == 0x13u) {
        const char *ack = rp_cmd(q + 6, d - 7u);
        n = rp_reply(ed_diag + 6, RP_BODY, ack);
        if (n > RP_BODY) n = RP_BODY;
    } else {
        n = wz_link_diag(ed_diag + 6, WZ_LINK_DIAG_BYTES, q + 6, d - 7u);
        if (n > WZ_LINK_DIAG_BYTES) n = 0;     /* (never: wz_link_diag writes exactly WZ_LINK_DIAG_BYTES or nothing) */
        if (n) {
            n += ed_diag_phones(ed_diag + 6 + n);
            n += ed_diag_reset(ed_diag + 6 + n);
#ifdef VD_MAGIC
            n += ed_diag_vec(ed_diag + 6 + n);
#endif
        }
    }
    ed_diag[0] = 0;
    ed_diag[1] = 0x59;
    ed_diag[2] = q[2];
    ed_diag[3] = (uint8_t)n;
    ed_diag[4] = (uint8_t)(n >> 8);
    ed_diag[5] = 0;
    for (i = 0, s = 0; i < n; i++)
        s += ed_diag[6 + i];
    ed_diag[6 + n] = (uint8_t)~s;
    ed_diag_wire[0] = 0xF0;
    i = 1u + ota_pack7(ed_diag, 7u + n, ed_diag_wire + 1);
    ed_diag_wire[i++] = 0xF7;
    /* About 330 USB-MIDI packets through a 64-packet queue: the main loop waits here for the host to read (about
     * 20 ms, at most 200 ms: ota_wire_send gives up). The headphone stream is served meanwhile (ota_idle). */
    ota_idle_media = 1;
    ota_wire_send(ed_diag_wire, i);
    ota_idle_media = 0;
    return 1;
}

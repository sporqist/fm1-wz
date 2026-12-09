/* SPDX-License-Identifier: GPL-3.0-only
 * BLE MIDI test: 2026 DEADACTIVE
 * Drum machine fork: 2026 DEADACTIVE */
/* The BLE module: its own compilation unit (tools/build.py, FELUCCA_BLE=1), so the core's unit compiles exactly as
 * without BLE (gate 5: tools/check_default_build.sh). It reaches the core only through ble_core.h
 * (firmware/src/core_ble_api.c). No screen of its own: the console's `ble` reports (ble_status, ble_central.c). */
#include <stdint.h>
#include "fm1_time.h"
#include "fm1_ble_hal.h"
#include "ble/ble_core.h"
#include "ble/ble_sdk_abi.h"
#include "ble/ble_sdk.h"
#if FELUCCA_HEADPHONE_AUDIO
#include "ble/headphone_audio.h"
#include "ble/headphone_radio.h"
static uint32_t ble_media_checkpoint(uint32_t now);
#define BLE_OS_CHECKPOINT(now) ble_media_checkpoint(now)
/* While streaming, a BT task hands back before its next queued message once it has run 2 ms (ble_os.c). */
#define BLE_OS_SLICE_TICKS() (headphone_audio_active() ? 2000u * FM1_TICKS_PER_US : 0u)
#if WZ_WIFI_SESSION
/* One run's start: the clock, the encoder's PC samples, the audio ISR's and the encoder's ticks, messages taken. */
typedef struct { uint32_t t0, seen, isr, swi, msgs; } media_mark_t;
static void ble_media_mark(media_mark_t *m);
static void ble_media_ran(const media_mark_t *m, uint32_t what, uint32_t arg);
#define BLE_OS_TIMED(task, what, arg, call)                                                         \
    do {                                                                                            \
        media_mark_t m_;                                                                            \
        ble_media_mark(&m_);                                                                        \
        call;                                                                                       \
        ble_media_ran(&m_, (uint32_t)(task) | (what), (arg));                                      \
    } while (0)
#endif
#endif
uint32_t ble_os_now_ms(void) { return core_ms(); }
#define BLE_RETAIN_FATAL (FELUCCA_HEADPHONE_AUDIO && !BLE_CONSOLE)
#if BLE_RETAIN_FATAL
#define BLE_DIAG_MAGIC 0xB1E0D1A7u
#else
#define BLE_DIAG_MAGIC 0xB1E0D1A6u
#endif
static struct {
    uint32_t magic, stage, task, starts, trim;
#if BLE_RETAIN_FATAL
    /* A radio start after a warm reset must preserve which run and task failed. */
    volatile uint32_t fatal_start, fatal_task, fatal_return_pc;
    uint32_t reserved;
#else
    uint32_t delays, last_us, t4_stalls, irq_leaks;
#endif
    uint32_t fatal;
    uint32_t heap_high, alloc_fails, irq_lowered;
} ble_diag __attribute__((section(".noinit"), unused));
static __attribute__((unused)) void ble_stage(uint32_t s)
{
    if (ble_diag.magic != BLE_DIAG_MAGIC) {
        ble_diag.magic = BLE_DIAG_MAGIC;
        ble_diag.starts = 0;
        ble_diag.fatal = 0;
    }
    if (s == 1u) {
        ble_diag.starts++;
#if BLE_RETAIN_FATAL
        ble_diag.trim = 0;
#else
        ble_diag.trim = ble_diag.delays = ble_diag.last_us = ble_diag.t4_stalls = ble_diag.irq_leaks = ble_diag.fatal = 0;
        ble_diag.heap_high = ble_diag.alloc_fails = ble_diag.irq_lowered = 0;
#endif
    }
    ble_diag.stage = s;
}
#include "ble/ble_os.c"
#undef BLE_OS_CHECKPOINT
#include "ble/ble_midi.c"
#include "ble/ble_scan.c"
#include "ble/ble_vm.c"
#include "ble/ble_port.c"
/* the BT libraries' heap, in .pool: the measured high-water + 25 % (budget, user-approved 2026-10-09): 10824 B on the
 * FM-1 started, connected to the SMC-Mixer and receiving (docs/ble/DEVICE_STEPS.md), so 13530, rounded up to 512 B;
 * with two links at once (ROLE HOST + LINK) 17920 B ran out (measured on the FM-1 2026-10-22: 17880 B high with the
 * controller and an FM-1 linked; a link lost, then the whole heap in use and a library assert, `fatal 1`): 23552 B,
 * what the pool kept (8 KB spare, 2 KB since 2026-12-08: tools/build.py POOL_RESERVE) with the BT task table one
 * slot smaller (ble_os.c NTASK) */
#if FELUCCA_HEADPHONE_AUDIO
/* One FM-Link peer and one local A2DP sink. The physical host peaked at
 * 15,384 bytes through pairing and shared playback. Keep >25% headroom;
 * the other 4 KiB absorb stereo PCM while the radio or display is busy. */
#define BLE_HEAP_BYTES 19456u
#else
#define BLE_HEAP_BYTES 23552u
#endif
static uint8_t ble_heap[BLE_HEAP_BYTES] __attribute__((section(".pool")));
static uint8_t ble_on;
int ble_started(void) { return ble_on; }
/* how far the last run got, kept over a crash reboot (.noinit) for the console's `ble`: stage 1 OS ready, 2 stack
 * window, 3 MAC set, 4 in btstack_init, 5 btstack_init returned, 6 profile init, 7 BT_STATUS_INIT_OK; trim = 1 in
 * the radio calibration, 2 after it (ble_port.c's RAM hooks); task = the BT task running (+1), 0 = the core;
 * delays / last_us = delay_us calls and the last one's length; t4_stalls = delays during which TIMER4 did not move;
 * irq_leaks = times a BT task handed back with interrupts still off (ble_port.c re-enables them); fatal = 1 a
 * library assert, 2 a library reset request, 3 a task's stack overflow (`task` names it) (ble_port.c ble_fatal);
 * heap_high / alloc_fails = the heap's most in use and its refused requests; irq_lowered = BT IRQ requests above
 * priority 2, attached at 2 (ble_port.c request_irq) */

#include "ble/ble_gatt.c"                      /* the device role's GATT table and advertising data */
#if WZ_WIFI_SESSION
#include "wifi/wz_wifi.h"
#endif
#include "ble/ble_central.c"
#if FELUCCA_HEADPHONE_AUDIO
static uint32_t media_serviced;
static uint32_t media_encoded_at __attribute__((section(".pool")));
static uint8_t media_busy;
static volatile uint32_t media_gap_max_ms __attribute__((section(".pool")));
static volatile uint32_t media_radio_max_ms __attribute__((section(".pool")));
#if WZ_WIFI_SESSION
unsigned hp_radio_peak(void) { return media_radio_max_ms; }
/* The longest single SDK task run or inline timer while streaming (hp_run_diag; BLE_OS_TIMED in ble_os.c): the radio
 * slice's budget is checked only between runs, so one run holds the main loop, and the SDK's sends with it. */
static struct { uint32_t ticks, what, arg, pc, share; } media_run __attribute__((section(".pool")));
extern volatile uint32_t core_audio_isr_ticks;  /* audio.c: the audio ISR's ticks since power-on */
/* The interrupts' totals grow when one ends: the start reads the clock first and the end reads it last, so an
 * interrupt between the reads stays in the wall time, never only in the share (headphone_audio_swi). */
static void ble_media_mark(media_mark_t *m)
{
    m->t0 = fm1_ticks();
    m->seen = headphone_audio_sample(0);
    m->isr = core_audio_isr_ticks;
    m->swi = headphone_audio_swi_ticks();
    m->msgs = ble_os_msgs;
}
static uint32_t ms_field(uint32_t ticks, uint32_t max)
{
    uint32_t ms = ticks / (1000u * FM1_TICKS_PER_US);
    return ms < max ? ms : max;
}
static void ble_media_ran(const media_mark_t *m, uint32_t what, uint32_t arg)
{
    uint32_t isr = core_audio_isr_ticks - m->isr, enc = headphone_audio_swi_ticks() - m->swi;
    uint32_t msgs = ble_os_msgs - m->msgs, ticks = fm1_ticks() - m->t0, pc;
    if (ticks <= media_run.ticks || !headphone_audio_active())
        return;
    media_run.ticks = ticks;
    media_run.what = what;
    media_run.arg = arg;
    media_run.pc = headphone_audio_sample(&pc) != m->seen ? pc : 0;   /* a sample inside this run, or none */
    media_run.share = ms_field(isr, 4095u) | ms_field(enc, 1023u) << 12 | (msgs < 1023u ? msgs : 1023u) << 22;
}
void hp_run_diag(uint32_t w[HP_RUN_N])
{
    w[0] = media_run.ticks / FM1_TICKS_PER_US;
    w[1] = media_run.what;
    w[2] = media_run.arg;
    w[3] = media_run.pc;
    w[4] = media_run.share;
    media_run.ticks = 0;
}
#endif
unsigned ble_watchdog_task(void) { return ble_diag.task; }
/* The BT libraries' last fault (ble_port.c ble_fatal: 1 an assert, 2 a reset request, 3 a task's stack overflow; kept
 * over its reboot in .noinit), for the diagnostics reply's reset record (ed_diag.c): w[0] the fault | its task << 8 |
 * the radio start it came in << 16 (low byte) | this boot's radio starts << 24 (low byte), w[1] the SDK return PC at
 * the fault, w[2] the heap's high-water | refused requests << 16 as they were at the fault, w[3] the same for this
 * run so far. Zero before the first radio start. */
void ble_fault_record(uint32_t w[4])
{
    w[0] = w[1] = w[2] = w[3] = 0;
    if (ble_diag.magic != BLE_DIAG_MAGIC) return;
    uint32_t fails = ble_diag.alloc_fails > 0xFFFFu ? 0xFFFFu : ble_diag.alloc_fails, now = ble_os_alloc_fails();
    w[0] = (ble_diag.fatal & 0xFFu) | (ble_diag.starts & 0xFFu) << 24;
#if BLE_RETAIN_FATAL
    w[0] |= (ble_diag.fatal_task & 0xFFu) << 8 | (ble_diag.fatal_start & 0xFFu) << 16;
    w[1] = ble_diag.fatal_return_pc;
#endif
    w[2] = (ble_diag.heap_high & 0xFFFFu) | fails << 16;
    w[3] = (ble_os_heap_high() & 0xFFFFu) | (now > 0xFFFFu ? 0xFFFFu : now) << 16;
}

static void ble_media_encode(uint32_t now)
{
    media_encoded_at = now;
    WZ_BT_MARK(WZ_BT_SBC);
    headphone_audio_service();
}

/* A ready SDK task or inline timer may take a long time to return. Feed
 * the encoder between dispatches without entering the scheduler again. */
static uint32_t ble_media_checkpoint(uint32_t now)
{
    if (now - media_encoded_at < 5u || !headphone_audio_active())
        return 0;
    ble_media_encode(now);
    WZ_BT_MARK(WZ_BT_TASKS);
    return 0;
}

static void ble_media_service(uint32_t now, uint32_t radio_us)
{
    unsigned active = headphone_audio_active();
    media_busy = 1;
    uint32_t gap = now - media_serviced;
    if (active && gap > media_gap_max_ms)
        media_gap_max_ms = gap;
    if (!active)
        media_gap_max_ms = media_radio_max_ms = 0;
    media_serviced = now;
    ble_media_encode(now);
    headphone_audio_retry_wake(now);
    WZ_BT_MARK(WZ_BT_TASKS);
    uint32_t radio_at = active ? core_ms() : 0;
    /* While streaming, return to controls between short bursts of radio
     * work. The LCD already supplies a tighter 1 ms budget. */
    ble_os_service(active && radio_us > 1500u ? 1500u : radio_us);
    now = core_ms();
    if (active) {
        uint32_t radio_ms = now - radio_at;
        if (radio_ms > media_radio_max_ms)
            media_radio_max_ms = radio_ms;
    }
    /* A packet pull may have freed a full encoded ring. Drain pending PCM
     * now, before the next panel, USB, or FM-Link work delays our return. */
    ble_media_encode(now);
    WZ_BT_MARK(WZ_BT_CORE);
    media_busy = 0;
}

/* A whole screen over 12 MHz SPI takes longer than the PCM ring. Service
 * media and the radio between DMA chunks. The panel and session dispatch
 * still run only in the main loop, after the current paint is complete. */
void ble_headphone_render_yield(void)
{
    if (!ble_on || media_busy || cur >= 0 || fm1_ble_in_irq() || !headphone_audio_active()) return;
    uint32_t now = core_ms();
    if (now - media_serviced >= 5u)
        ble_media_service(now, 1000);
}

/* The encoder alone, no radio, between other pieces of main-loop work. In a Wi-Fi session the PCM ring (46 ms)
 * overflowed 3 times a second while the loop went 57-81 ms between encoder services (2026-12-09, unit B): the
 * headset's state, the link's frames and the session's messages all ran between two ble_media_service calls.
 * mark: the watchdog step to restore. */
static void ble_media_encode_due(uint32_t mark)
{
    uint32_t now = core_ms();
    (void)mark;
    if (media_busy || !headphone_audio_active() || now - media_encoded_at < 5u) return;
    ble_media_encode(now);
    WZ_BT_MARK(mark);
}

/* For the Wi-Fi link's receive loop (wz_link.c), inside ble_service after the headset's state. */
void ble_headphone_encode_yield(void)
{
    if (ble_on && cur < 0 && !fm1_ble_in_irq()) ble_media_encode_due(WZ_BT_LINK);
}
#endif
void ble_service(void)                             /* the main loop (ed_service): a 5 ms slice for the BT tasks */
{
    static uint8_t kept;
    uint32_t pkt;
#if BLE_CONSOLE
    ble_loop_note(&loop, core_ui_frames(), core_ms());   /* BT off too: the period to compare with */
#endif
    if (!kept) {                                  /* once a power-on, BT off too: the radio calibration found in flash
                                                   * handed to the firmware to keep (core_rf_keep_put) before its own
                                                   * data can cover the store; a flash scan, no Bluetooth started */
        kept = 1;
        (void)ble_rf_trim_load();
    }
    if (!ble_on)
        return;
#if FELUCCA_HEADPHONE_AUDIO
    ble_media_service(core_ms(), 5000);
    WZ_BT_MARK(WZ_BT_HEADPHONES);
    headphone_radio_service();
    WZ_BT_MARK(WZ_BT_LINK);
    ble_media_encode_due(WZ_BT_LINK);
#else
    ble_os_service(5000);
#endif
#if BLE_CONSOLE
    ble_diag.heap_high = ble_os_heap_high();       /* (.noinit: kept over a crash reboot, for the heap's size) */
    ble_diag.alloc_fails = ble_os_alloc_fails();
#endif
    ble_tick();                                    /* the start's deadline */
#if WZ_WIFI_SESSION
    role_now = role_want;
    wz_wifi_service(st == BLE_IDLE && want, (int)role_now | link_firm << 1);
#if FELUCCA_HEADPHONE_AUDIO
    wz_wifi_coex(headphone_audio_active() ? 5u : 0u);   /* (wz_wifi.c: the vendor's table while its emitter runs) */
    ble_media_encode_due(WZ_BT_LINK);              /* (before the core's session work that follows this call) */
#endif
#else
    ble_auto();                                    /* the role; the host's slots and scanner or the device role; the
                                                    * MIDI link up / down to the core */
#if !FELUCCA_HEADPHONE_AUDIO
    ble_out_flush();                               /* MIDI out (ble_midi_send) as write-without-response packets */
    while (ble_midi_take(&pkt))                    /* to the core while linked (after core_ble_link(1)); a drop's */
        if (ble_linked())                          /* leftovers are discarded (the core heard core_ble_link(0)) */
            core_ble_midi_in(pkt);
#endif
    for (; fq_t != fq_h; fq_t++)                   /* FM-Link in, with the tick each came at (the same while linked) */
        if (ble_fml_ready())
            core_fml_rx(fq[fq_t & 15u].b, fq[fq_t & 15u].len, fq[fq_t & 15u].t);
#endif /* WZ_WIFI_SESSION */
#if FELUCCA_HEADPHONE_AUDIO
    WZ_BT_MARK(WZ_BT_CORE);
#endif
}

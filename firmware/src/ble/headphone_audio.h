/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef FM1_HEADPHONE_AUDIO_H
#define FM1_HEADPHONE_AUDIO_H
#include <stdint.h>

/* Values stored in this unit's Bluetooth settings record. */
enum { SPEAKER_MUTE_WITH_BT, SPEAKER_PLAY_WITH_BT, SPEAKER_DIGITAL_ONLY };

/* Q15 stereo after this FM-1's master fader, before its DAC conversion. */
void headphone_audio_tap(const int32_t *stereo, unsigned frames);
void headphone_audio_service(void);
#ifndef HP_SWI
/* 1: the encoder runs in a software interrupt (priority 1: below the BT, audio and TIMER5 interrupts, above the main
 * loop and the BT tasks), pended by the tap, a pull, TIMER5 and the main loop. 0: on the main loop, as before. */
#ifdef __PI32V2__
#define HP_SWI 1
#else
#define HP_SWI 0
#endif
#endif
void headphone_audio_swi(uint32_t pc); /* the interrupt's body (hal/fm1_ctx.S isr_hp_swi): pc, where it came in */
/* Samples of the main-loop PC the interrupt came in at: the count, and *pc (if given) the latest. A pull pends the
 * interrupt itself, which then came in right after that pend every time (0x204b90c in e3b97da, the only PC the
 * 2026-12-09 readings showed): those runs are not samples. */
uint32_t headphone_audio_sample(uint32_t *pc);
/* The encoder interrupt's TIMER4 ticks since power-on, less the audio ISR's inside it (ble.c: a run's share). */
uint32_t headphone_audio_swi_ticks(void);
void headphone_audio_tick(void); /* TIMER5 (felucca.c): pend it if PCM waits and it has not run for 2 ms */
void fm1_swi_pend(void);         /* hal/fm1_ctx.S */
void headphone_audio_retry_wake(uint32_t now);
unsigned headphone_audio_active(void);
/* Nonempty SBC payloads pulled by the SDK in this encoder session. */
unsigned headphone_audio_packets(void);
#ifndef HP_EXTRA_START
/* Whole packets held back before the first pull of an encoder session, on top
 * of the one packet every pull needs. Each adds one packet of latency for the
 * whole session (4 x 119-byte frames: 11.61 ms) and as much slack against a
 * late encoder. 0 in the release (docs/experiments/headphone-queues.md). */
#define HP_EXTRA_START 0
#endif
#ifndef HP_BT_TX_LEVEL
/* Classic BR/EDR transmit power ceiling, 0..11 (btctrler RF.c bt_max_pwr_set, applied in ble_port.c).
 * The controller library's own default is level 0, its lowest. The SDK's user_cfg.c sets 8. */
#define HP_BT_TX_LEVEL 8
#endif
#if WZ_WIFI_SESSION
enum { HP_TAP = 32 }; /* frames per audio_block() */
/* The first 18 keep the original wire order. The rest are appended (editor.c, console.c, tools/linkdiag.py):
 * current and lowest SBC bitpool, SBC frames encoded below the negotiated bitpool, PCM frames discarded as whole
 * queued packets and the number of those discards (each one splice), rejected tap blocks (each one splice), the
 * queued SBC audio in ms and its maximum. */
enum { HP_HZ, HP_BYTES, HP_PCM, HP_SBC, HP_PCM_MAX, HP_SBC_MAX, HP_DROP, HP_FULL,
       HP_EMPTY, HP_SOURCE, HP_AGE, HP_PULL, HP_PEAK_PULL, HP_GAP, HP_ENCODE, HP_LAST_DROP,
       HP_LAST_FULL, HP_LAST_PULL, HP_BITPOOL, HP_BITPOOL_MIN, HP_LOW_FRAMES, HP_SHED, HP_SHED_EVENTS,
       HP_DROP_EVENTS, HP_QUEUE_MS, HP_QUEUE_MAX_MS, HP_COUNT };
enum { HP_WIRE_OLD = HP_BITPOOL }; /* counters in the original wire position */
void hp_audio_stats(unsigned out[HP_COUNT]);
/* The software interrupt's record (ed_diag.c, after the reconnect record): runs that encoded, the longest of them in
 * us less the audio ISR's time inside it, main-loop services that found PCM waiting with no run for 5 ms (the
 * fallback pended it), and runs put off by a pull in progress. */
enum { HP_SWI_N = 5 };
void hp_swi_diag(uint32_t w[HP_SWI_N]);
/* The longest single SDK task run or inline timer while streaming, since the previous call (ble.c; it resets): us,
 * what (task + 1, 0 a timer | the task queue's head message type << 8 | its argument count << 24), the timer or the
 * message's first argument (a callback's address), the main-loop PC the encoder interrupt last sampled in it (pulls'
 * own pends left out), then where its time went: the audio ISR's ms inside it (bits 0-11), the encoder interrupt's
 * ms (12-21) and the messages the task's pends took in it (22-31), each saturating. A run whose wall time is mostly
 * the first two was starved; one with many messages was a chain the slice (ble_os.c) now cuts. */
enum { HP_RUN_N = 5 };
void hp_run_diag(uint32_t w[HP_RUN_N]);
unsigned hp_audio_stuck(void);
unsigned hp_audio_input(void);
unsigned hp_radio_peak(void);
unsigned hp_starts(void);
#endif
void ble_headphone_render_yield(void);
/* The encoder alone (no radio), from main-loop work inside ble_service: the Wi-Fi link's receive loop. */
void ble_headphone_encode_yield(void);

#if defined(__PI32V2__) && FELUCCA_BLE
/* Latest watchdog event. boot identifies the reboot that captured it.
 * Compare saved_frame with dbg.prev_frames to date the interrupted PC. */
struct wz_wdt_record {
    uint32_t magic, op, pc, frame, boot, saved_op, saved_task, saved_pc, saved_frame;
};
extern volatile struct wz_wdt_record wz_wdt;
enum { WZ_BT_CORE, WZ_BT_SBC, WZ_BT_TASKS, WZ_BT_HEADPHONES, WZ_BT_LINK };
#define WZ_BT_MARK(value) (wz_wdt.op = (value))
unsigned ble_watchdog_task(void);
void ble_fault_record(uint32_t w[4]); /* the BT libraries' last fault and heap (ble.c), for the diagnostics reply */
#else
#define WZ_BT_MARK(value) ((void)0)
#endif

/* JieLi AC79 emitter callbacks (demo_edr/bt_decode.c). A null setup closes. */
int a2dp_sbc_encoder_init(void *setup);
int a2dp_sbc_encoder_get_data(uint8_t *packet, uint16_t capacity, int *frame_size);
#endif

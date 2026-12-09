/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef FM1_HEADPHONE_RADIO_H
#define FM1_HEADPHONE_RADIO_H
#include <stdint.h>

void headphone_radio_init(void);
void headphone_radio_event(int from, unsigned event, const uint8_t addr[6], uint32_t value);
void headphone_radio_service(void);
unsigned headphone_radio_has_media(void); /* Selected headset's media channel is open. */
void headphone_radio_enable(void); /* BLUETOOTH ON, including a power-on autostart. */
void headphone_radio_stop(void);
void headphone_radio_select(int direction, int press);
/* Zero reads without sending. -2 unavailable, -1 unknown, else 0..127. */
int headphone_radio_volume(int direction);
int headphone_radio_reconnect(void);
int headphone_radio_pair_last(void);
unsigned headphone_radio_hci(void); /* Selected peer's event << 8 | status/reason. */
enum { HEADPHONE_RSSI_UNAVAILABLE = -127 };
int headphone_radio_rssi(void); /* Selected Classic ACL's RSSI, or HEADPHONE_RSSI_UNAVAILABLE. */
const char *headphone_radio_label(void);
/* Diagnostics (ed_diag.c 'H'): last failure (HCI event << 8 | status, or 0xF001 page refused by the SDK,
 * 0xF002 page timed out, 0xF003 audio did not start, 0xF004 profiles closed while opening, 0xF005 a queued
 * request dropped after a cancel timed out, 0xF006 a link the SDK still lists answered no disconnect; bits 16-31: the
 * controller's record of the target at the last "ACL already exists", bit 15 set once one came: bit 8 a record,
 * bits 0-7 its flags (bit 3 detaching), bits 9-10 its detach step, bit 11 a handle), consecutive failures | detaches
 * forced << 8 | total failures << 16, last disconnect (event << 8 | reason) | the last forced detach's view << 16
 * (headphone_radio.c stall_view: bits 0-7 reason, 8-9 step, 10 supervision disarmed, 11 an ACL-U packet the host
 * never freed, 12 one never handed over, 13 receive queue busy, 14 transmit queues busy, 15 set), key (bit 0
 * remembered, 1 key stored, 2 PAIR AGAIN, 3 page scan on, 4-7 links the remembered headset opened to us while the
 * retry wanted it (up to 15), 8-15 keys erased during an attempt, 16-23 the controller's detach reason at the last
 * "ACL already exists", 24-31 stuck detaches a re-check ended), retry_ms, ms to the next automatic attempt
 * (0xFFFFFFFF none), state | scan << 8 | queued << 16 | pairing << 24, ms in that state. */
enum { HP_DIAG_N = 8 };
void hp_diag(uint32_t w[HP_DIAG_N]);
int core_headphone_last(uint8_t addr[6], int save);

/* Stage 1 panel. Discovery order is append-only until the next scan. */
typedef struct { uint8_t addr[6]; char label[34]; } hp_device_t;
enum { HP_IDLE, HP_BOOT, HP_SEARCH, HP_RESULTS, HP_PAGE, HP_PAIRING, HP_AUDIO, HP_SENDING,
       HP_PAUSED, HP_CLOSING, HP_FAILED, HP_OFFLINE, HP_VOLUME };
enum { HP_SCAN = 1, HP_CHOOSE, HP_CONNECT, HP_REPAIR };
typedef struct {
    uint8_t phase, count, retry;
    int8_t volume, pending;
    uint8_t input; /* 0 encoder closed, 1 quiet, 2 recent signal */
} hp_status_t;
hp_status_t hp_status(void);
/* Why the remembered headset is not reconnecting: its key is gone (PAIR AGAIN), or it refused for lack
 * of resources (0x0D: another source holds its links). */
enum { HP_HINT_NONE, HP_HINT_PAIR, HP_HINT_BUSY };
unsigned hp_hint(void);
const hp_device_t *hp_device(unsigned index);
int hp_request(unsigned action, unsigned index);
int hp_forget(const uint8_t addr[6]);
void core_headphone_name(const hp_device_t *device);
#endif

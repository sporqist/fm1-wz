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
const hp_device_t *hp_device(unsigned index);
int hp_request(unsigned action, unsigned index);
int hp_forget(const uint8_t addr[6]);
void core_headphone_name(const hp_device_t *device);
#endif

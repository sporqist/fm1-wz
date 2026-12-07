/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

/* Experimental unencrypted ESP-NOW v1 action frames. Both peers must already
 * know each other's radio MAC and share a channel. Open after Classic startup.
 * Allocate this context below FM1_WIFI_DMA_TOP in device builds. */
struct action_radio {
    uint32_t tx[28], rx[258];
    uint8_t own[6], peer[6];
    uint16_t sequence;
};

int action_open(struct action_radio *radio, const uint8_t own[6], const uint8_t peer[6],
                unsigned channel);
int action_send(struct action_radio *radio, const uint8_t *payload, unsigned length,
                uint32_t random_value);
/* Returns 1..20 FM-Link bytes or zero for empty queue/unrelated frame. */
unsigned action_receive(struct action_radio *radio, uint8_t payload[20]);

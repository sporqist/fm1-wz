/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
void wz_wifi_service(int enabled, int host);
int wz_wifi_ready(void);
int wz_wifi_peer(uint8_t id[7]);
int wz_wifi_send(const uint8_t *p, uint32_t len);
/* Extended project replies carry the existing 8-byte file header. */
enum { WZ_FILE_BYTES = 192, WZ_FILE_REPLY = 0xb6 };
int wz_wifi_file_send(const uint8_t header[8], const uint8_t *data, unsigned size);

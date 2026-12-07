/* SPDX-License-Identifier: GPL-3.0-only */
#define WZ_WIFI_TEST 1
#include "../../firmware/src/wifi/wz_wifi.c"

static uint8_t code[8];
void endpoint_code(const uint8_t value[8]) { memcpy(code, value, 8); }
int core_wifi_code(uint8_t out[8]) { memcpy(out, code, 8); return 1; }
void core_wifi_paired(void) {}
static uint32_t clock_ms, identity, rng;
static void (*deliver)(const uint8_t *, unsigned);
uint32_t core_ms(void) { return clock_ms; }
uint32_t fm1_ticks(void) { return clock_ms * 24000; }
void random_bytes(uint8_t *p, uint8_t n)
{
    while (n--) { rng = rng * 1664525u + 1013904223u; *p++ = rng >> 24; }
}
void core_ble_mac(uint8_t mac[6]) { memset(mac, 0, 6); mac[5] = identity; }
void core_fml_rx(const uint8_t *p, uint32_t n, uint32_t t) { (void)t; deliver(p, n); }
void endpoint_init(unsigned id, int (*tx)(const uint8_t *, unsigned, unsigned, unsigned),
                   int (*rx)(uint32_t *, unsigned), void (*msg)(const uint8_t *, unsigned))
{
    identity = rng = id;
    fm1_fake_tx = tx; fm1_fake_rx = rx; deliver = msg;
}
void endpoint_tick(unsigned now, int enabled, int host)
{
    clock_ms = now;
    wz_wifi_service(enabled,host);
}

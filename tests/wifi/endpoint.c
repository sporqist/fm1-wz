/* SPDX-License-Identifier: GPL-3.0-only */
#define WZ_WIFI_TEST 1
#include "../../firmware/src/wifi/wz_wifi.c"

static uint8_t code[8], have_code = 1;
static void (*paired_hook)(void);
/* NULL leaves the radio without a session code, as a panel between sessions. */
void endpoint_code(const uint8_t *value)
{
    have_code = value != 0;
    if (value) memcpy(code, value, 8);
}
void endpoint_paired(void (*hook)(void)) { paired_hook = hook; }
/* Record the MAC register writes (linkdiag_test.py). */
void endpoint_mac_wr(void (*fn)(uint32_t r, uint32_t v)) { fm1_fake_mac_wr = fn; }
int core_wifi_code(uint8_t out[8]) { memcpy(out, code, 8); return have_code; }
void core_wifi_paired(void) { if (paired_hook) paired_hook(); }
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
int endpoint_pairing(void) { return pairing; }
/* Restart the nonce source, as a unit whose generator repeats (rawlink.py). */
void endpoint_seed(unsigned seed) { rng = seed; }
/* 0 raw link sealed in software, 1 raw link sealed by the MAC, 2 WPA2 and IP. */
int endpoint_transport(void)
{
#if WZ_WIFI_IP
    return 2;
#else
    return WZ_LINK_HW_CCMP;
#endif
}

/* The target links the vendor P-192, SHA-256 and HMAC already used for
 * Classic pairing. The host substitutes the reference in sas_crypto.py. */
static int (*crypto_pub)(const uint8_t *, uint8_t *);
static int (*crypto_dh)(const uint8_t *, const uint8_t *, uint8_t *);
static void (*crypto_mac)(const void *, int, const void *, int, uint8_t *);
void endpoint_crypto(int (*pub)(const uint8_t *, uint8_t *), int (*dh)(const uint8_t *, const uint8_t *, uint8_t *),
                     void (*mac)(const void *, int, const void *, int, uint8_t *))
{
    crypto_pub = pub; crypto_dh = dh; crypto_mac = mac;
}
struct HashAlgo { int unused; };
const struct HashAlgo sha256HashAlgo = {0};
uECC_Curve uECC_secp192r1(void) { return 0; }
int uECC_compute_public_key(const uint8_t *private_key, uint8_t *public_key, uECC_Curve curve)
{
    (void)curve;
    return crypto_pub(private_key, public_key);
}
int uECC_shared_secret(const uint8_t *public_key, const uint8_t *private_key, uint8_t *secret, uECC_Curve curve)
{
    (void)curve;
    return crypto_dh(public_key, private_key, secret);
}
int uECC_valid_public_key(const uint8_t *public_key, uECC_Curve curve)
{
    (void)curve;
    return crypto_dh(public_key, 0, 0);
}
int sha256Compute(const void *data, int length, uint8_t *digest)
{
    crypto_mac(0, -1, data, length, digest);
    return 0;
}
int hmacCompute(const struct HashAlgo *hash, const void *key, int key_length, const void *data, int length,
                uint8_t *digest)
{
    (void)hash;
    crypto_mac(key, key_length, data, length, digest);
    return 0;
}

/* The transmit path on a stand-in MAC that keeps each frame's buffer (fake_mac.h, txpath.py): it holds a transfer
 * for ms on this endpoint's clock, its packet buffer has room or not, the open transfer never completes (stuck). */
void endpoint_mac_hold(unsigned ms, unsigned room, unsigned stuck)
{
    fm1_fake_clock = core_ms;
    fm1_fake_hold_ms = ms;
    fm1_fake_room = room;
    fm1_fake_stuck = stuck;
}
/* What the stand-in MAC saw: 0 transfers altered after the hand-off, 1 starts while one was open, 2 starts while the
 * packet buffer was full, 3 starts, 4 completions, 5 aborts, 6 done-bit reads (completing), 7 transfers open now. */
unsigned endpoint_mac_seen(unsigned which)
{
    const uint32_t v[] = {fm1_fake_altered, fm1_fake_overlap, fm1_fake_full_starts, fm1_fake_starts,
                          fm1_fake_completed, fm1_fake_aborted, fm1_fake_polls, fm1_fake_dma != 0};
    return which < sizeof v / sizeof *v ? v[which] : 0;
}
/* The transmit path's counters (wz_wifi.c TXC_*), then (TXC_N) the frames queued or open now. */
unsigned endpoint_txq(unsigned i) { return i < TXC_N ? txq.c[i] : (uint8_t)(txq.put - txq.free); }

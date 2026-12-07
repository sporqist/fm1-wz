/* SPDX-License-Identifier: GPL-3.0-only */
#define ACTION_RADIO_TEST
#include "radio.c"
#include <assert.h>

static uint8_t air[80];
static unsigned available;
static int transmit(const uint8_t *p, unsigned n, unsigned key, unsigned ack)
{
    assert(n <= sizeof air && key == 8 && ack);
    memcpy(air, p, n);
    available = n;
    return 0;
}
static int32_t receive(uint32_t *buf, unsigned max)
{
    if (!available) return 0;
    assert(available + FM1_WIFI_RXWI <= max);
    uint8_t *wi = (uint8_t *)buf + 4;
    wi[2] = available;
    memcpy(wi + FM1_WIFI_RXWI, air, available);
    int size = available + FM1_WIFI_RXWI;
    available = 0;
    return size;
}
int main(void)
{
    struct action_radio a, b;
    uint8_t mac_a[6] = {2,0,0,0,0,1}, mac_b[6] = {2,0,0,0,0,2};
    uint8_t source[20] = {1,2,3}, dest[20];
    assert(action_open(&a, mac_a, mac_b, 6) && action_open(&b, mac_b, mac_a, 6));
    fm1_fake_tx = transmit;
    fm1_fake_rx = receive;
    for (unsigned i = 1; i <= 20; ++i) {
        assert(action_send(&a, source, i, 0xaabbccddu));
        assert(air[24] == 127 && air[28] == 0xdd && air[32] == 221 && air[33] == 10+i);
        assert(action_receive(&b, dest) == i && !memcmp(dest, source, i));
        assert(action_send(&b, dest, i, 0x1234));
        assert(action_receive(&a, dest) == i && !memcmp(dest, source, i));
    }
    /* The vendor/element bytes are independent of MAC RX/TX helpers. */
    const uint8_t expected[] = {
        127, 0x18, 0xfe, 0x34, 0xdd, 0xcc, 0xbb, 0xaa,
        221, 12, 0x18, 0xfe, 0x34, 4, 1, 'W', 'Z', 'C', 'L', 1, 1, 2
    };
    assert(action_send(&a, source, 2, 0xaabbccddu));
    assert(!memcmp(air+24, expected, sizeof expected));
    assert(!action_send(&a, source, 21, 0));
    fm1_fake_lost_pct = 100;
    available = 0;
    assert(action_send(&a, source, 2, 9));
    assert(!action_receive(&b, dest));
    fm1_fake_lost_pct = 0;
    const unsigned corrupt[] = {0,1,4,10,16,24,25,32,33,34,37,38,39};
    for (unsigned i = 0; i < sizeof corrupt / sizeof corrupt[0]; ++i) {
        assert(action_send(&a, source, 20, i));
        air[corrupt[i]] ^= 1;
        assert(!action_receive(&b, dest));
    }
    for (unsigned i = 1; i < PREFIX + 20; ++i) {
        assert(action_send(&a, source, 20, i));
        available = i;
        assert(!action_receive(&b, dest));
    }
}

/* SPDX-License-Identifier: GPL-3.0-only */
/* The per-unit USB serial number (iSerialNumber). Pure: host-tested (tests/usb_serial_test.c).
 *
 * Source: the Bluetooth address the stock M-VAVE firmware gave this FM-1. It keeps it as item 102 (the SDK's
 * CFG_BT_MAC_ADDR) of its config store, the JieLi VM in the plain flash 0xE5000..0xFBFFF; on the two units we have
 * the item is the first record of the sector at 0xE9000. The app never writes that area, so the address survives
 * every update and the way back to V15, and it is not the radio's own address (the one the radio uses is made by
 * bt_devs.c on the first Bluetooth start and lives in this app's settings store, which an erase loses).
 * A record is [CRC16(data) low byte][id low byte][u16 LE: len << 4 | id >> 8][len data bytes] (ble_vm.c); this one is
 * [crc][0x66][0x60][0x00][6 address bytes]. The serial is the six bytes in stored order, as 12 hex digits, upper case.
 * No valid record (a unit that never ran the stock firmware) gives no serial: iSerialNumber 0, as before. */
#define USBS_ID 102u
#define USBS_CHARS 12u
#define USBS_FROM 0xE5000u                              /* the stock config store's flash range */
#define USBS_TO 0xFC000u
#define USBS_REC 10u                                    /* header 4 + address 6 */

static uint32_t usbs_crc16(const uint8_t *p, uint32_t n)   /* CRC-16/XMODEM, init 0 */
{
    uint32_t c = 0, k;
    while (n--) {
        c ^= (uint32_t)*p++ << 8;
        for (k = 0; k < 8u; k++)
            c = c & 0x8000u ? ((c << 1) ^ 0x1021u) & 0xFFFFu : (c << 1) & 0xFFFFu;
    }
    return c;
}

/* the last valid address record in p[0..n) into mac; 1 if found. An all-0x00 or all-0xFF address is erased or
 * unwritten flash, not an identity. */
static int usbs_find(const uint8_t *p, uint32_t n, uint8_t mac[6])
{
    uint32_t i, k, found = 0;
    for (i = 0; i + USBS_REC <= n; i++) {
        const uint8_t *d = p + i + 4u;
        uint32_t same0 = 1, same1 = 1;
        if (p[i + 1u] != (USBS_ID & 0xFFu) || p[i + 2u] != (uint8_t)(6u << 4 | USBS_ID >> 8) || p[i + 3u] != 0)
            continue;
        if (p[i] != (usbs_crc16(d, 6u) & 0xFFu))
            continue;
        for (k = 0; k < 6u; k++) {
            same0 &= d[k] == 0x00u;
            same1 &= d[k] == 0xFFu;
        }
        if (same0 || same1)
            continue;
        for (k = 0; k < 6u; k++)
            mac[k] = d[k];
        found = 1;
    }
    return (int)found;
}

/* the 12 digits (UTF-16LE into out[2 + 2 * USBS_CHARS], a string descriptor) */
static void usbs_string(const uint8_t mac[6], uint8_t *out)
{
    uint32_t i;
    out[0] = (uint8_t)(2u + 2u * USBS_CHARS);
    out[1] = 3u;
    for (i = 0; i < 6u; i++) {
        uint32_t hi = mac[i] >> 4, lo = mac[i] & 15u;
        out[2u + 4u * i] = (uint8_t)(hi < 10u ? '0' + hi : 'A' + hi - 10u);
        out[3u + 4u * i] = 0;
        out[4u + 4u * i] = (uint8_t)(lo < 10u ? '0' + lo : 'A' + lo - 10u);
        out[5u + 4u * i] = 0;
    }
}

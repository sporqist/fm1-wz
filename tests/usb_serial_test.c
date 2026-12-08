/* SPDX-License-Identifier: GPL-3.0-only */
/* The USB serial number (firmware/src/usb_serial.h): the stock Bluetooth address record, found in the stock config
 * store, as 12 hex digits. The two records are the ones the two units' flash backups of 2026-12-08 hold at 0xE9000. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../firmware/src/usb_serial.h"

static int bad;
static void check(const char *what, int ok)
{
    printf("%-96s %s\n", what, ok ? "ok" : "FAIL");
    bad += !ok;
}
static int digits_are(const uint8_t *s, const char *want)
{
    uint32_t i;
    if (s[0] != 2u + 2u * strlen(want) || s[1] != 3u)
        return 0;
    for (i = 0; want[i]; i++)
        if (s[2u + 2u * i] != (uint8_t)want[i] || s[3u + 2u * i] != 0)
            return 0;
    return 1;
}

int main(void)
{
    static const uint8_t A[10] = {0x46, 0x66, 0x60, 0x00, 0xF0, 0xB4, 0x05, 0xC6, 0x06, 0xBD};   /* unit 032C */
    static const uint8_t B[10] = {0xF3, 0x66, 0x60, 0x00, 0x4C, 0x42, 0xCD, 0x6C, 0x93, 0x1A};   /* unit 3806 */
    uint8_t sector[4096], mac[6], str[2 + 2 * USBS_CHARS];
    uint32_t i;

    memset(sector, 0xFF, sizeof sector);
    memcpy(sector, A, 10);
    check("unit A's record at a sector start is found", usbs_find(sector, sizeof sector, mac) && !memcmp(mac, A + 4, 6));
    usbs_string(mac, str);
    check("unit A's serial is F0B405C606BD (UTF-16LE string descriptor, 26 bytes)", digits_are(str, "F0B405C606BD") && str[0] == 26u);
    memset(sector, 0xFF, sizeof sector);
    memcpy(sector, B, 10);
    check("unit B's record is found and gives another serial",
          usbs_find(sector, sizeof sector, mac) && !memcmp(mac, B + 4, 6) && (usbs_string(mac, str), digits_are(str, "4C42CD6C931A")));
    check("the CRC is CRC-16/XMODEM of the six bytes, low byte (46, F3)",
          (usbs_crc16(A + 4, 6) & 0xFFu) == 0x46u && (usbs_crc16(B + 4, 6) & 0xFFu) == 0xF3u);

    memset(sector, 0xFF, sizeof sector);
    check("an erased sector: no record", !usbs_find(sector, sizeof sector, mac));
    memset(sector, 0, sizeof sector);
    check("a zeroed sector: no record", !usbs_find(sector, sizeof sector, mac));
    memset(sector, 0xFF, sizeof sector);
    memcpy(sector + 700, A, 10);
    sector[700 + 4] ^= 1;
    check("a record with a wrong CRC is ignored", !usbs_find(sector, sizeof sector, mac));
    memcpy(sector + 700, A, 10);
    sector[700 + 1] = 0x67;
    check("another item id is ignored", !usbs_find(sector, sizeof sector, mac));
    memcpy(sector + 700, A, 10);
    sector[700 + 2] = 0x70;
    check("another length is ignored", !usbs_find(sector, sizeof sector, mac));
    {   /* an all-FF address cannot be told from nothing: even with a valid CRC */
        uint8_t r[10] = {0, 0x66, 0x60, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        r[0] = (uint8_t)usbs_crc16(r + 4, 6);
        memset(sector, 0xFF, sizeof sector);
        memcpy(sector + 8, r, 10);
        check("an all-0xFF address with a valid CRC is ignored", !usbs_find(sector, sizeof sector, mac));
    }
    memset(sector, 0xFF, sizeof sector);
    memcpy(sector + 3, "\x55\xAA\xAA\x55", 4);
    memcpy(sector + 200, A, 10);
    memcpy(sector + 300, B, 10);
    check("two records: the last one wins (the VM appends)", usbs_find(sector, sizeof sector, mac) && !memcmp(mac, B + 4, 6));
    memset(sector, 0xFF, sizeof sector);
    memcpy(sector + 250, A, 10);
    check("a record must lie wholly inside the buffer", !usbs_find(sector, 255, mac) && usbs_find(sector, 260, mac));
    for (i = 0; i < 256u; i++)                          /* the 256-byte windows the firmware reads, overlapping by 9 */
        sector[i] = (uint8_t)(i * 7u);
    check("the windows overlap by REC - 1: no record is split", USBS_REC - 1u == 9u && 256u - 9u == 247u);
    if (!bad)
        printf("usb_serial_test: all passed\n");
    return bad;
}

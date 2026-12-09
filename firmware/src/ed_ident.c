/* SPDX-License-Identifier: GPL-3.0-only */
/* The unit id in the update handshake's reply (tools/fm1_ident.py reads it). Included by felucca.c after ota.c and
 * usb_app8.c and before editor.c, which calls ed_ident() from ed_service() when ED_HAS_IDENT is set.
 *
 * The update handshake (cmd 0x11, the one ota.c answers). ota.c is frozen and its reply is the package identity alone
 * ("FM-1_900" and NULs, a 27-byte body). This reply is the same body with, after the product string's terminating NUL:
 *   3 bytes  the flash JEDEC id (manufacturer, type, capacity: unit A 85 60 14, unit B B3 60 14), as WZ Trapez
 *            appends it; read from the chip now (fl_jedec_ram, as at boot): 00 00 00 when the chip does not answer
 *   6 bytes  the unit serial, the stock Bluetooth address the USB serial number string carries (usb_serial.h), read
 *            back from that string (no copy, no RAM); 00 x 6 when the unit has none (usb_ser_on is 0)
 * A reader that takes the product up to the first NUL reads old and new replies alike. Inside an update session
 * ota.c answers, in the old format. */
#define ED_HAS_IDENT 1
static int ed_hexval(uint32_t c)
{
    return c >= 'A' ? (int)(c - 'A' + 10u) : (int)(c - '0');
}
static int ed_ident(const uint8_t *p, uint32_t n)
{
    static const char ID[] = FELUCCA_ID;
    uint8_t q[16], id[27];
    uint32_t d, i, j, f;
    _Static_assert(sizeof ID + 3u + 6u <= sizeof id, "the product, its NUL, the flash id and the serial fit the identity");
    if (n < 8u || n > 20u)
        return 0;
    d = ota_unpack7(p, n, q, sizeof q);
    if (d != 7u || q[0] != 0 || q[1] != 0x59u || q[2] != 0x11u || ota_rd24(q + 3) != 0 || q[6] != 0xFFu)
        return 0;
    ota_frame_done();
    for (i = 0; i < sizeof id; i++)
        id[i] = i < sizeof ID - 1u ? (uint8_t)ID[i] : 0;
    f = irq_save();
    j = FL_FAR(fl_jedec_ram)();
    irq_restore(f);
    id[sizeof ID] = (uint8_t)(j >> 16);          /* sizeof ID - 1 is the NUL */
    id[sizeof ID + 1u] = (uint8_t)(j >> 8);
    id[sizeof ID + 2u] = (uint8_t)j;
    if (usb_ser_on)
        for (i = 0; i < 6u; i++)                 /* the serial string: 12 UTF-16 hex digits behind a 2-byte header */
            id[sizeof ID + 3u + i] = (uint8_t)(ed_hexval(usb_ser_str[2u + 4u * i]) << 4 |
                                               ed_hexval(usb_ser_str[4u + 4u * i]));
    ota_send_msg(0x11, id, sizeof id);
    return 1;
}

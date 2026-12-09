/* SPDX-License-Identifier: GPL-3.0-only */
/* The unit id in the update handshake's reply (firmware/src/ed_ident.c) on the host, with the frozen ota.c beside it:
 * the host's handshake query F0 00 32 45 00 00 00 40 7F F7 is answered with the 34-byte identity message, the product
 * string, zeros, the serial at body 16..21 and the flash JEDEC id at 24..26 (A 85 60 14, B B3 60 14, a dead chip 00 00 00) and the unit serial; anything else is not taken.
 * ota.c's own reply (inside an update session) stays the old format and still carries the same product.
 *   cc -Ifirmware/src -o ed_ident_test tests/ed_ident_test.c && ./ed_ident_test */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define FELUCCA_ID "FM-1_900"

static uint8_t sent[256];
static uint32_t sent_n, freed;
static int ota_wire_send(const uint8_t *p, uint32_t n) { memcpy(sent, p, n); sent_n = n; return 0; }
static int ota_frame_get(const uint8_t **p, uint32_t *n) { (void)p; (void)n; return 0; }
static void ota_frame_done(void) { ++freed; }
static uint32_t ota_now_ms(void) { return 0; }
static void ota_idle(void) {}
static int ota_erase(uint32_t off) { (void)off; return -1; }
static int ota_prog(uint32_t off, const void *p, uint32_t n) { (void)off; (void)p; (void)n; return -1; }
static int ota_fread(uint32_t off, void *p, uint32_t n) { (void)off; (void)p; (void)n; return -1; }
static void ota_show(uint32_t step, int32_t code) { (void)step; (void)code; }
static void ota_commit(const uint8_t *parm) { (void)parm; }

static uint32_t host_jedec = 0x856014u;
static uint8_t usb_ser_on = 1;
static uint8_t usb_ser_str[26] = {26, 3, 'F',0,'2',0,'0',0,'E',0,'C',0,'C',0,'2',0,'4',0,'2',0,'1',0,'D',0,'4',0};
#define FL_FAR(fn) (fn)
static uint32_t fl_jedec_ram(void) { return host_jedec; }
static uint32_t irq_save(void) { return 0; }
static void irq_restore(uint32_t f) { (void)f; }

#include "../firmware/src/ota.c"
#include "../firmware/src/ed_ident.c"

static int fails;
static void check(const char *what, int ok)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        fails++;
}

/* the message on the wire -> its 27-byte body; 0 when it is not a well-formed 0x11 message */
static int body_of(uint8_t *body)
{
    uint8_t d[64];
    uint32_t n, i, s = 0;
    if (sent_n < 2 || sent[0] != 0xF0 || sent[sent_n - 1] != 0xF7)
        return 0;
    n = ota_unpack7(sent + 1, sent_n - 2, d, sizeof d);
    if (n != 34 || d[0] != 0 || d[1] != 0x59 || d[2] != 0x11 || d[3] != 27 || d[4] || d[5])
        return 0;
    for (i = 6; i < 33; i++)
        s += d[i];
    if ((uint8_t)~s != d[33])
        return 0;
    memcpy(body, d + 6, 27);
    return 1;
}

int main(void)
{
    static const uint8_t HS[] = {0x00, 0x32, 0x45, 0x00, 0x00, 0x00, 0x40, 0x7F};      /* between F0 and F7 */
    static const uint8_t DIAG[] = {0x00, 0x32, 0x49, 0x00, 0x00, 0x00, 0x40, 0x7F};    /* linkdiag's query: not ours */
    uint8_t b[27], bad[8];
    sent_n = freed = 0;
    check("handshake answered and its frame freed", ed_ident(HS, sizeof HS) == 1 && freed == 1 && body_of(b));
    check("product first, NUL after it", !memcmp(b, "FM-1_900", 8) && b[8] == 0);
    check("flash id A after the NUL", b[24] == 0x85 && b[25] == 0x60 && b[26] == 0x14);
    check("serial f20ecc2421d4 (the USB serial string, read back) after the flash id",
          !memcmp(b + 16, (uint8_t[6]){0xF2, 0x0E, 0xCC, 0x24, 0x21, 0xD4}, 6));
    check("the rest (9..15, 22, 23) is zero", !memcmp(b + 9, (uint8_t[7]){0}, 7) && !b[22] && !b[23]);
    host_jedec = 0xB36014u;
    sent_n = 0;
    check("flash id B", ed_ident(HS, sizeof HS) && body_of(b) && b[24] == 0xB3 && b[25] == 0x60 && b[26] == 0x14);
    host_jedec = 0;
    sent_n = 0;
    check("a dead chip reads 000000, the product is still right",
          ed_ident(HS, sizeof HS) && body_of(b) && !memcmp(b, "FM-1_900", 9) && !b[24] && !b[25] && !b[26]);
    usb_ser_on = 0;
    sent_n = 0;
    check("no serial: six zero bytes", ed_ident(HS, sizeof HS) && body_of(b) && !memcmp(b + 16, (uint8_t[6]){0}, 6));
    sent_n = 0;
    check("another command is not taken", !ed_ident(DIAG, sizeof DIAG) && sent_n == 0);
    memcpy(bad, HS, sizeof bad);
    bad[7] = 0x00;                                                   /* checksum byte wrong */
    check("a bad checksum is not taken", !ed_ident(bad, sizeof bad) && sent_n == 0);
    check("too short is not taken", !ed_ident(HS, 3) && sent_n == 0);
    /* ota.c's own reply (the old format) carries the same product string */
    sent_n = 0;
    ota_reply_identity();
    check("ota.c reply: same product, no flash id",
          body_of(b) && !memcmp(b, "FM-1_900", 9) && !memcmp(b + 9, (uint8_t[18]){0}, 18));
    printf(fails ? "ed_ident_test: %d FAILED\n" : "ed_ident_test: all passed\n", fails);
    return fails ? 1 : 0;
}

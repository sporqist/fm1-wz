/* SPDX-License-Identifier: GPL-3.0-only */
/* Host-only. Reuse the USB SysEx peer and simulated NOR, then include a
 * second copy of the unmodified loader with interruptible board hooks. */
#include <assert.h>
#ifdef NDEBUG
#error "Build this test with assertions enabled"
#endif
#include <setjmp.h>
#define main original_loader_suite
#include "ldr_test.c"
#undef main

enum { DISCONNECT, ERASED, TORN, WRITTEN, VERIFIED, NPOINTS };
static jmp_buf power_off;
static unsigned point, sector, payload;

static int cut_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    if (point == DISCONNECT && addr == payload + sector + 2048) return -1;
    return ota_read(addr, buf, len);
}
static int cut_erase(uint32_t off)
{
    int rc = ldr_erase(off);
    if (off == sector && point == ERASED) longjmp(power_off, 1);
    return rc;
}
static int cut_prog(uint32_t off, const void *p, uint32_t n)
{
    if (point == TORN && off == sector + 2048) {
        ldr_prog(off, p, n / 2);
        longjmp(power_off, 1);
    }
    int rc = ldr_prog(off, p, n);
    if (point == WRITTEN && off + n == sector + 4096) longjmp(power_off, 1);
    return rc;
}
static void cut_progress(uint32_t done, uint32_t total)
{
    if (point == VERIFIED && done + LDR_APP_LO == sector + 4096) longjmp(power_off, 1);
    ldr_progress(done, total);
}

#define ldr_erase cut_erase
#define ldr_prog cut_prog
#define ldr_progress cut_progress
#define ota_read cut_read
#define ldr_chip_key cut_key
#define ldr_sfc cut_sfc
#define ldr_session cut_session
#include "../firmware/loader/ldr_core.c"
#undef ldr_session
#undef ldr_sfc
#undef ldr_chip_key
#undef ota_read
#undef ldr_progress
#undef ldr_prog
#undef ldr_erase

static uint8_t before[sizeof nor], expected[sizeof nor];

static void run_cut(void)
{
    memcpy(nor, before, sizeof nor);
    record_cleared = erases = requests = f0_asked = 0;
    if (setjmp(power_off) == 0) {
        int rc = cut_session();
        assert(point == DISCONNECT && rc == -7);
    }
    assert(!bad_range && !record_cleared && !f0_asked);
    assert(!memcmp(nor, before, LDR_APP_LO));
    assert(!memcmp(nor + LDR_APP_HI, before + LDR_APP_HI, sizeof nor - LDR_APP_HI));
    /* The flash record survived. Assume SPL and a working USB loader return,
     * then the original host offers the exact same file. No Wi-Fi service. */
    rx_len = rx_full = now_ms = erases = 0;
    unsigned remaining = 0;
    for (unsigned i = LDR_APP_LO; i < LDR_APP_HI; i += 4096)
        remaining += memcmp(nor + i, expected + i, 4096) != 0;
    int rc = ldr_session();
    if (rc || !record_cleared || !f0_asked || bad_range)
        fprintf(stderr, "cut %u at %#x rc %d clear %u final %u range %u erases %u\n",
                point, sector, rc, record_cleared, f0_asked, bad_range, erases);
    assert(!rc && record_cleared && f0_asked && !bad_range);
    assert(erases == remaining + 1); /* release the update record last */
    assert(!memcmp(nor, expected, sizeof nor));
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    /* The legacy test helper expects a complete file. Bound input before
     * stripping the first 20 identity markers and interpreting the header. */
    FILE *fp = fopen(argv[1], "rb");
    if (!fp || fseek(fp, 0, SEEK_END)) return 2;
    long size = ftell(fp);
    fclose(fp);
    if (size < 20 + 0x400 + LDR_APP_HI || size > 0x200000) return 2;
    logical = load_logical(argv[1], &logical_len);
    uint8_t hdr[0x400];
    uint32_t flash_size, ota, length;
    if (ota_ufw(hdr, &payload, &flash_size, &ota, &length) || payload != 0x400 ||
        flash_size != LDR_APP_HI || ota > logical_len || length > logical_len - ota ||
        length < 512 || length > 0x5000 - 0x200 + 32) return 2;
    /* Valid device head, every old app sector different, all other sectors
     * occupied with deterministic sentinels. Reserve the loader's record. */
    for (unsigned i = 0; i < sizeof nor; i++) before[i] = (uint8_t)(i * 67 + (i >> 12));
    memcpy(before, logical + payload, LDR_APP_HI);
    for (unsigned i = LDR_APP_LO; i < LDR_APP_HI; i++) before[i] ^= 0x5a;
    memset(before + 0xE0000, 0xff, 0x5000);
    uint8_t *stage = before + 0xE0000;
    ota_wr32(stage + 4, 0xE0000);
    ota_wr32(stage + 8, length);
    stage[12] = 0x41;
    memset(stage + 16, 0, 16);
    memcpy(stage + 16, "LOADER.BIN", 10);
    ota_wr16(stage, ota_crc16(stage + 2, 30, 0));
    memcpy(before + 0xE0020, logical + ota + 32, length - 32);
    uint8_t *record = before + 0xE4F00;
    memset(record, 0, 112);
    ota_wr16(record + 2, 0x5A0D);
    ota_wr16(record + 4, 0x5A01);
    ota_wr16(record + 6, 0x5441);
    memcpy(record + 8, "ota-FM-1_015", 12);
    ota_wr32(record + 72, 0xE0000);
    ota_wr16(record, ota_crc16(record + 2, 78, 0));
    memcpy(expected, before, sizeof nor);
    memcpy(expected + LDR_APP_LO, logical + payload + LDR_APP_LO, LDR_APP_HI - LDR_APP_LO);
    memset(expected + 0xE4000, 0xff, 4096);
    unsigned count = 0;
    for (point = 0; point < NPOINTS; point++)
        for (sector = LDR_APP_LO; sector < LDR_APP_HI; sector += 4096) {
            run_cut();
            count++;
        }
    erases = 0;
    assert(ldr_session() == 0 && !erases && !memcmp(nor, expected, sizeof nor));
    printf("%u USB interruptions recovered. All 1 MiB matched on each replay. Duplicate rewrote nothing.\n", count);
    free(logical);
}

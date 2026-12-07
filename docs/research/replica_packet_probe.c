/* SPDX-License-Identifier: GPL-3.0-only */
/* Standalone host research probe. Build and fixtures are documented next to this file.
 * Capture real replica objects and compare the existing data-reply encoder with two
 * hypothetical Wi-Fi encodings. Each proposed chunk is independently decodable. */
#include "tests/wifi/panel.c"
#include <stdio.h>
#include <stdlib.h>

enum { PAGE_BODY = 192, PAGE_INPUT = 1024, RUN_LIMIT = 128, HEADER_BYTES = 9 };

typedef struct {
    unsigned replies;
    unsigned bytes;
} reply_count_t;

static unsigned zero_prefix(const uint8_t *src, unsigned remaining, unsigned limit)
{
    unsigned count = 0;
    while (count < remaining && count < limit && !src[count])
        ++count;
    return count;
}

/* Model the RP_GET branch using its real sparse/literal encoder. */
static void count_current(const uint8_t *src, unsigned size, reply_count_t *count)
{
    for (unsigned at = 0; at < size;) {
        unsigned remaining = size - at;
        unsigned zeros = zero_prefix(src + at, remaining, 255);
        if (zeros >= RP_BYTES) {
            at += zeros;
            count->bytes += 12;
        } else {
            uint8_t out[20] = {0};
            unsigned len = rp_wide_write(out, src + at, remaining);
            at += (out[8] & RP_SPARSE) ? out[9] : len - 9;
            count->bytes += len;
        }
        ++count->replies;
    }
}

static void count_wide(const uint8_t *src, unsigned size, reply_count_t *count)
{
    for (unsigned at = 0; at < size;) {
        unsigned remaining = size - at;
        unsigned zeros = zero_prefix(src + at, remaining, 255);
        if (zeros >= PAGE_BODY) {
            at += zeros;
            count->bytes += 12;
        } else {
            unsigned len = remaining < PAGE_BODY ? remaining : PAGE_BODY;
            at += len;
            count->bytes += HEADER_BYTES + len;
        }
        ++count->replies;
    }
}

/* The control byte's top bit selects zero run or literal. Lower seven bits
 * encode length minus one. Stop at an independent byte and decoded-work budget. */
static unsigned encode_page(const uint8_t *src, unsigned size, uint8_t out[PAGE_BODY], unsigned *take)
{
    unsigned consumed = 0, used = 0;
    if (size > PAGE_INPUT)
        size = PAGE_INPUT;
    while (consumed < size && used < PAGE_BODY) {
        unsigned zeros = zero_prefix(src + consumed, size - consumed, RUN_LIMIT);
        if (zeros >= 3) {
            out[used++] = (uint8_t)(128 + zeros - 1);
            consumed += zeros;
            continue;
        }
        if (used + 1 >= PAGE_BODY)
            break;
        unsigned control = used++;
        unsigned start = consumed;
        while (consumed < size && consumed - start < RUN_LIMIT && used < PAGE_BODY) {
            if (zero_prefix(src + consumed, size - consumed, 3) == 3)
                break;
            out[used++] = src[consumed++];
        }
        out[control] = (uint8_t)(consumed - start - 1);
    }
    *take = consumed;
    return used;
}

static void verify_page(const uint8_t *encoded, unsigned size, const uint8_t *source, unsigned expected)
{
    uint8_t restored[PAGE_INPUT];
    unsigned at = 0, result = 0;
    while (at < size) {
        unsigned control = encoded[at++];
        unsigned len = (control & 127) + 1;
        if (result + len > sizeof restored)
            abort();
        if (control & 128) {
            memset(restored + result, 0, len);
        } else {
            if (at + len > size)
                abort();
            memcpy(restored + result, encoded + at, len);
            at += len;
        }
        result += len;
    }
    if (!result || result != expected || memcmp(restored, source, result))
        abort();
}

static void count_packed(const uint8_t *src, unsigned size, reply_count_t *count)
{
    for (unsigned at = 0; at < size;) {
        uint8_t out[PAGE_BODY];
        unsigned take = 0;
        unsigned len = encode_page(src + at, size - at, out, &take);
        verify_page(out, len, src + at, take);
        at += take;
        ++count->replies;
        count->bytes += HEADER_BYTES + len;
    }
}

static void report(const char *label)
{
    reply_count_t current = {0}, wide = {0}, packed = {0};
    unsigned bytes = 0, objects = 0;
    for (unsigned part = 0; part < RP_PARTS; ++part) {
        rp_prepare(part);
        if (!replica.length)
            continue;
        /* Fixtures have no sample dependencies. */
        if (part >= RP_SAMPLE && part < RP_PROJECT)
            abort();
        const uint8_t *src = (const uint8_t *)&rp_buf;
        ++objects;
        bytes += replica.length;
        count_current(src, replica.length, &current);
        count_wide(src, replica.length, &wide);
        count_packed(src, replica.length, &packed);
    }
    printf("%-10s %2u %5u  %3u %5u  %3u %5u  %3u %5u\n", label, objects, bytes,
           current.replies, current.bytes, wide.replies, wide.bytes, packed.replies, packed.bytes);
}

int main(void)
{
    device_init(0, 0);
    puts("fixture    parts   raw      current       wide     packed  (replies, bytes)");
    report("boot");
    if (!device_shared_save_fixture(1, 11))
        return 1;
    report("fixture");
    chain.cfg.count = 1;
    chain.cfg.row[0].slot = 1;
    chain.cfg.row[0].repeat = 1;
    report("arranged");
    return 0;
}

/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#define FELUCCA_HEADPHONE_AUDIO 1

static unsigned busy, chunks, yielded, pixels;
static const uint8_t *data;
static uint32_t length;

static void fm1_lcd_send_cmd(uint8_t command) { (void)command; assert(!busy); busy = 1; }
static void fm1_lcd_wait(void) { assert(busy); busy = 0; }
static void fm1_lcd_deselect(void) {}
static void fm1_lcd_baud(uint32_t baud) { (void)baud; }
static void fm1_lcd_hw_init(void) {}
static void fm1_delay_ms(uint32_t ms) { (void)ms; }   /* (hal/fm1_time.h: the panel's power-on waits) */
static void fm1_lcd_send_data(const void *src, uint32_t bytes)
{
    assert(!busy);
    data = src;
    length = bytes;
    busy = 1;
}

#include "../firmware/src/lcd.c"

void ble_headphone_render_yield(void)
{
    assert(lcd_busy && busy && data == (const uint8_t *)lcd_fillbuf);
    assert(length && length <= sizeof lcd_fillbuf && !(length & 1u));
    for (unsigned i = 0; i < length; i += 2) {
        assert(data[i] == 0x12 && data[i + 1] == 0x34);
        ++pixels;
    }
    ++chunks;
    /* A radio slice overlaps a pending DMA transfer. A later LCD call
     * still completes that transfer before replacing its source buffer. */
    yielded += busy;
}

int main(void)
{
    lcd_fill(0, 0, 240, 240, 0x1234);
    assert(chunks == 240 && yielded == chunks && pixels == 240 * 240);
    lcd_sync();
    assert(!busy);
    lcd_fill(230, 238, 20, 10, 0x1234);
    assert(chunks == 241 && yielded == chunks && pixels == 240 * 240 + 20);
    lcd_sync();
    assert(!busy);
    lcd_fill(240, 0, 1, 1, 0x1234);
    assert(chunks == 241 && !busy);
    return 0;
}

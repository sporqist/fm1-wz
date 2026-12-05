/* SPDX-License-Identifier: GPL-3.0-only */
/* Collect the ST7789 window's DMA chunks, then pass that single transfer
 * through the same framebuffer and window counters as the RGB565 build. */
#if FELUCCA_HEADPHONE_AUDIO
#include <assert.h>
void ble_headphone_render_yield(void) {}
static uint16_t lcd_fillbuf[240], host_window_pixels[240 * 240];
static unsigned window_x, window_y, window_w, window_h, window_used;
static void lcd_window(unsigned x, unsigned y, unsigned x1, unsigned y1)
{
    assert(!window_used);
    window_x = x; window_y = y; window_w = x1 + 1 - x; window_h = y1 + 1 - y;
}
static void lcd_data(const void *p, unsigned bytes)
{
    assert(!(bytes & 1u) && window_used + bytes / 2 <= window_w * window_h);
    memcpy(host_window_pixels + window_used, p, bytes);
    window_used += bytes / 2;
    if (window_used == window_w * window_h) {
        lcd_blit(window_x, window_y, window_w, window_h, host_window_pixels);
        window_used = 0;
    }
}
#endif

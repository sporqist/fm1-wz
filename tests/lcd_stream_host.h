/* SPDX-License-Identifier: GPL-3.0-only */
/* Collect the ST7789 window's DMA chunks, then pass that single transfer
 * through the same framebuffer and window counters as the RGB565 build. */
#if FELUCCA_HEADPHONE_AUDIO
#include <assert.h>
void ble_headphone_render_yield(void) {}
static uint16_t lcd_fillbuf[240], host_window_pixels[240 * 240];
static unsigned window_x, window_y, window_w, window_h, window_used;
static const void *pending_pixels;
static unsigned pending_bytes;
static void check_pending_dma(void)
{
    /* A submitted source stays owned by DMA through preparation of the
     * next chunk, or until lcd_window drains the final transfer. */
    if (pending_pixels) {
        unsigned end = window_used ? window_used : window_w * window_h;
        assert(!memcmp(pending_pixels, host_window_pixels + end - pending_bytes / 2, pending_bytes));
    }
}
static void lcd_window(unsigned x, unsigned y, unsigned x1, unsigned y1)
{
    assert(!window_used);
    check_pending_dma();
    pending_pixels = NULL;
    window_x = x; window_y = y; window_w = x1 + 1 - x; window_h = y1 + 1 - y;
}
static void lcd_data(const void *p, unsigned bytes)
{
    check_pending_dma();
    assert(p != pending_pixels && bytes && bytes <= sizeof lcd_fillbuf);
    pending_pixels = p;
    pending_bytes = bytes;
    assert(!(bytes & 1u) && window_used + bytes / 2 <= window_w * window_h);
    memcpy(host_window_pixels + window_used, p, bytes);
    window_used += bytes / 2;
    if (window_used == window_w * window_h) {
        lcd_blit(window_x, window_y, window_w, window_h, host_window_pixels);
        window_used = 0;
    }
}
#endif

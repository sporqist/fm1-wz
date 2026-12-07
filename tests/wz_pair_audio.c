/* SPDX-License-Identifier: GPL-3.0-only */
/* One simulated receiver. Keep each DAC half intact for the production tap. */
#include "headphone_endpoint.c"

unsigned pair_dropped(void) { return pcm_dropped; }
unsigned pair_pcm(void) { return pcm_write - pcm_read; }
unsigned pair_stalls(void) { return encoded_stalled; }

static int32_t half[512];
static unsigned pos;
void pair_render(const int32_t *in)
{
    memcpy(half + pos, in, 64 * sizeof *in);
    pos += 64;
    if (pos == 512) {
        headphone_audio_tap(half, 256);
        pos = 0;
    }
}

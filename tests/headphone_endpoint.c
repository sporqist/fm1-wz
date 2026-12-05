/* SPDX-License-Identifier: GPL-3.0-only */
/* One FM-1's local A2DP encoder and a simulated headset decoder. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "../firmware/src/ble/headphone_audio.c"
void stack_run_loop_resume(void) {}
static sbc_t decoder;
void endpoint_headset(unsigned hz)
{
    uint8_t config[] = {0, 0, 0, 0, hz == 48000 ? SBC_FREQ_48K : SBC_FREQ_44K1, 3, 1, SBC_MODE_JOINT_STEREO,
                        0, 38};
    assert(!a2dp_sbc_encoder_init(hz ? config : NULL));
    sbc_reset(&decoder);
}
unsigned endpoint_listen(int16_t *out)
{
    uint8_t packet[700];
    struct sbc_frame f;
    int size;
    int n = a2dp_sbc_encoder_get_data(packet, sizeof packet, &size);
    unsigned frames = 0;
    for (int i = 0; i < n; i += size) {
        assert(!sbc_decode(&decoder, packet + i, size, &f, out + 2 * frames, 2, out + 2 * frames + 1, 2));
        frames += f.nblocks * f.nsubbands;
    }
    return frames;
}

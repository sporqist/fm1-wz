/* SPDX-License-Identifier: GPL-3.0-only */
/* tests/wz_soak.py: a guest's headphone stream as the Wi-Fi edition builds it (headphone_audio.c with WZ_WIFI_SESSION:
 * the 8 KiB SBC queue, the bitpool rate match, the packet shedding), fed 32 frames per audio block like audio_block()
 * does, and pulled by a radio the test schedules, with the controller room the SDK offers. Every packet is checked:
 * within the room offered, whole frames of one size no larger than the negotiated one, the same frame count every
 * time, and decodable. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define WZ_WIFI_SESSION 1
static uint32_t now_ms, test_ticks;
#define HP_TEST_TICKS() (test_ticks += 24u)
#include "../firmware/src/ble/headphone_audio.c"
uint32_t core_ms(void) { return now_ms; }
void stack_run_loop_resume(void) {}

static sbc_t decoder;
static unsigned negotiated, group_seen, packets_seen, frames_heard, bad;
/* over every connection (a reconnect starts the encoder's counters again) */
static unsigned total_shed, total_drops, total_stalls, low_bitpool = ~0u, queue_max;
static void soak_totals(void)
{
    if (!active) return;
    total_shed += ctl.shed_events;
    total_drops += drop_events;
    total_stalls += encoded_stalled;
    if (ctl.min < low_bitpool) low_bitpool = ctl.min;
    if (ctl.queue_max_ms > queue_max) queue_max = ctl.queue_max_ms;
}
static int16_t pcm_out[2 * 16 * 128];
void soak_time(uint32_t ms) { now_ms = ms; }
/* the headset (re)connects: 44.1 kHz joint stereo, bitpool 53 (a high-bitrate sink, 119-byte frames) */
void soak_headset(int on)
{
    static uint8_t cfg[] = {0, 0, 0, 0, SBC_FREQ_44K1, 3, 1, SBC_MODE_JOINT_STEREO, 0, 53};
    soak_totals();
    assert(!a2dp_sbc_encoder_init(on ? cfg : NULL));
    sbc_reset(&decoder);
    negotiated = on ? frame_bytes : 0;
    group_seen = 0;
}
void soak_tap(const int32_t *stereo) { headphone_audio_tap(stereo, HP_TAP); }
void soak_service(void)
{
    headphone_audio_service();
    headphone_audio_retry_wake(now_ms);
}
/* one pull with `room` bytes of controller room: the frames it carried, 0 none */
unsigned soak_pull(unsigned room)
{
    static uint8_t packet[1100];
    int size = 0;
    assert(room <= sizeof packet - 64);
    memset(packet + room, 0xEE, 64);
    int n = a2dp_sbc_encoder_get_data(packet, (uint16_t)room, &size);
    for (unsigned i = 0; i < 64; ++i) assert(packet[room + i] == 0xEE);   /* nothing past the room offered */
    if (n <= 0) return 0;
    assert(size > 0 && (unsigned)size <= negotiated && (unsigned)n <= room && n % size == 0);
    unsigned frames = (unsigned)n / (unsigned)size, heard = 0;
    if (!group_seen) group_seen = frames;
    assert(frames == group_seen);                     /* (the SDK's RTP timestamp counts a fixed frame count) */
    for (unsigned i = 0; i < frames; ++i) {
        struct sbc_frame f;
        if (sbc_decode(&decoder, packet + i * (unsigned)size, (unsigned)size, &f, pcm_out, 2, pcm_out + 1, 2))
            ++bad;
        heard += f.nblocks * f.nsubbands;
    }
    ++packets_seen;
    frames_heard += heard;
    return heard;
}
unsigned soak_packets(void) { return packets_seen; }
unsigned soak_bad(void) { return bad; }
/* the whole soak's: shed packets, rejected taps, queue stalls, the lowest bitpool, the longest queue (ms); once, at
 * the end (the live connection's counters are added) */
void soak_result(unsigned out[5])
{
    soak_totals();
    unsigned v[] = {total_shed, total_drops, total_stalls, low_bitpool, queue_max};
    memcpy(out, v, sizeof v);
}
unsigned soak_stuck(void) { return hp_audio_stuck(); }
unsigned soak_queue_bytes(void) { return encoded_write - encoded_read; }

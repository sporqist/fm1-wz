/* SPDX-License-Identifier: GPL-3.0-only */
#include "headphone_audio.h"
#include <sbc.h>

/* Eight 256-frame DAC halves cover a measured 41 ms foreground gap,
 * including the half that can arrive immediately after the last service. */
enum { PCM_FRAMES = 2048, ENCODED_BYTES = 2048, MAX_FRAME = UINT8_MAX, MIX_RATE = 44100 };
typedef union { int16_t ch[2]; uint32_t word; } pcm_frame_t;
_Static_assert(sizeof(pcm_frame_t) == 4, "one stereo frame");
static struct {
    pcm_frame_t pcm[PCM_FRAMES];
    uint8_t encoded[ENCODED_BYTES];
    sbc_t encoder;
} buffers __attribute__((section(".pool")));
static struct sbc_frame format;
static volatile unsigned active, pcm_write, pcm_read;
static volatile unsigned pcm_dropped __attribute__((section(".pool")));
static volatile unsigned encoded_stalled __attribute__((section(".pool")));
static struct {
    uint32_t at;
    unsigned pulled, written;
} wake __attribute__((section(".pool")));
static unsigned packets;
static unsigned rate, phase, frame_samples, frame_bytes, encoded_read, encoded_write;
extern void stack_run_loop_resume(void);
unsigned headphone_audio_active(void) { return active; }
unsigned headphone_audio_packets(void) { return packets; }

#if WZ_WIFI_SESSION
extern uint32_t core_ms(void);
#ifndef HP_TEST_TICKS
#include "../../hal/fm1_time.h"
#define HP_TEST_TICKS() fm1_ticks()
#endif
/* One producer, one cooperative consumer. Retain only the last failure
 * summary after a restart. Queue timestamps follow accepted mix blocks,
 * so a long stall cannot masquerade as a short queue. */
static struct hp_trace {
    volatile uint32_t tap[PCM_FRAMES / HP_TAP], signal, seen, pcm_max, lost_signal;
    uint32_t stamp[32], produced, consumed, encoded_max, empty;
    uint32_t pulled_signal, service, gap, ticks, pulled, peak_pull;
} trace;
static unsigned prior[3];

static unsigned hp_source(uint32_t now)
{
    return trace.seen && now - trace.signal < 500u;
}

unsigned hp_audio_input(void) { return active ? 1u + hp_source(core_ms()) : 0; }

static uint32_t hp_pull_gap(uint32_t now)
{
    uint32_t gap = now - trace.pulled;
    return gap > trace.peak_pull ? gap : trace.peak_pull;
}

unsigned hp_audio_stuck(void)
{
    uint32_t now = core_ms();
    return active && trace.lost_signal - trace.pulled_signal >= 64 && hp_source(now) &&
           ENCODED_BYTES - (encoded_write - encoded_read) < frame_bytes &&
           now - trace.pulled >= 4000u;
}

void hp_audio_stats(unsigned v[HP_COUNT])
{
    unsigned count = trace.produced - trace.consumed;
    unsigned read = pcm_read, write = pcm_write;
    uint32_t now = core_ms();
    v[HP_HZ] = active ? rate : 0;
    v[HP_BYTES] = active ? frame_bytes : 0;
    v[HP_PCM] = write - read;
    v[HP_SBC] = encoded_write - encoded_read;
    v[HP_PCM_MAX] = trace.pcm_max;
    v[HP_SBC_MAX] = trace.encoded_max;
    v[HP_DROP] = pcm_dropped;
    v[HP_FULL] = encoded_stalled;
    v[HP_EMPTY] = trace.empty;
    v[HP_SOURCE] = hp_audio_input() == 2;
    v[HP_AGE] = count > 32 ? ~0u : count ? now - trace.stamp[trace.consumed % 32] :
                write != read ? now - trace.tap[(read % PCM_FRAMES) / HP_TAP] : 0;
    v[HP_PULL] = active ? now - trace.pulled : 0;
    v[HP_PEAK_PULL] = active ? hp_pull_gap(now) : 0;
    v[HP_GAP] = trace.gap;
    v[HP_ENCODE] = trace.ticks / 24;
    v[HP_LAST_DROP] = prior[0];
    v[HP_LAST_FULL] = prior[1];
    v[HP_LAST_PULL] = prior[2];
}
#endif

int a2dp_sbc_encoder_init(void *setup)
{
    const uint8_t *cfg = setup;
#if WZ_WIFI_SESSION
    unsigned was_active = active;
#endif
    active = 0; /* The audio ISR only writes when active. The radio tasks run cooperatively. */
#if WZ_WIFI_SESSION
    if (was_active && (pcm_dropped || encoded_stalled || hp_pull_gap(core_ms()) >= 3000u)) {
        prior[0] = pcm_dropped;
        prior[1] = encoded_stalled;
        prior[2] = hp_pull_gap(core_ms());
    }
    trace = (struct hp_trace){0};
    trace.pulled = trace.service = core_ms();
#endif
    pcm_read = pcm_write = phase = encoded_read = encoded_write = packets = 0;
    pcm_dropped = encoded_stalled = 0;
    wake.at = wake.pulled = wake.written = 0;
    if (!cfg)
        return 0;
    /* Bytes following the 32-bit flags in the SDK's sbc_param_str. The
     * SDK owns the object; reading its byte representation avoids aliasing. */
    enum { FREQ = 4, BLOCKS, SUBBANDS, MODE, ALLOC, BITPOOL };
    if (cfg[FREQ] >= SBC_NUM_FREQ || cfg[MODE] >= SBC_NUM_MODE || cfg[BLOCKS] > 3 ||
        cfg[SUBBANDS] > 1 || cfg[ALLOC] >= SBC_NUM_BAM || cfg[BITPOOL] < 2 || cfg[BITPOOL] > 250)
        return -1;
    format = (struct sbc_frame){.freq = cfg[FREQ], .mode = cfg[MODE], .bam = cfg[ALLOC],
                                .nblocks = 4 + cfg[BLOCKS] * 4, .nsubbands = cfg[SUBBANDS] ? 8 : 4,
                                .bitpool = cfg[BITPOOL]};
    if (format.bitpool > format.nsubbands * (format.mode <= SBC_MODE_DUAL_CHANNEL ? 16 : 32))
        return -1;
    frame_bytes = sbc_get_frame_size(&format);
    /* The SDK stores the frame length in an 8-bit RTP packetizer field. */
    if (!frame_bytes || frame_bytes > MAX_FRAME)
        return -1;
    frame_samples = format.nblocks * format.nsubbands;
    rate = (unsigned)sbc_get_freq_hz(format.freq);
    sbc_reset(&buffers.encoder);
    active = 1;
    return 0;
}

void headphone_audio_tap(const int32_t *stereo, unsigned frames)
{
    if (!active)
        return;
    unsigned write = pcm_write;
#if WZ_WIFI_SESSION
    /* Probe both channels at two rotating positions, including when the
     * PCM ring is full. Positive evidence only. Never read past short taps. */
    uint32_t now = core_ms();
    unsigned signal = 0;
    if (frames == HP_TAP) {
        unsigned offset = (now % (HP_TAP / 2)) * 2;
        for (unsigned i = offset; i < 2 * HP_TAP; i += HP_TAP)
            signal |= ((unsigned)stereo[i] + 32u) | ((unsigned)stereo[i + 1] + 32u);
        if (signal >= 64) {
            trace.signal = now;
            trace.seen = 1;
        }
    }
#endif
    if (frames > PCM_FRAMES - (write - pcm_read)) {
#if WZ_WIFI_SESSION
        if (signal >= 64) ++trace.lost_signal;
#endif
        pcm_dropped += frames;
        return; /* Never stall the DAC for a slow or suspended receiver. */
    }
#if WZ_WIFI_SESSION
    trace.tap[(write % PCM_FRAMES) / HP_TAP] = now;
    unsigned depth = write + frames - pcm_read;
    if (depth > trace.pcm_max) trace.pcm_max = depth;
#endif
    for (unsigned i = 0; i < frames; i++) {
        int16_t *dst = buffers.pcm[(write + i) % PCM_FRAMES].ch;
        dst[0] = (int16_t)stereo[2 * i];
        dst[1] = (int16_t)stereo[2 * i + 1];
    }
    __asm__ volatile("" ::: "memory");
    pcm_write = write + frames;
}

/* Resample on the main loop, outside the audio IRQ and the SDK task stacks.
 * The stereo samples given to the encoder always use the CPU's byte order. */
static void read_pcm(pcm_frame_t *out)
{
    unsigned read = pcm_read;
    if (rate == MIX_RATE) {
        unsigned offset = read % PCM_FRAMES, first = PCM_FRAMES - offset;
        if (first > frame_samples) first = frame_samples;
        for (unsigned i = 0; i < first; ++i)
            out[i].word = buffers.pcm[offset + i].word;
        for (unsigned i = first; i < frame_samples; ++i)
            out[i].word = buffers.pcm[i - first].word;
        read += frame_samples;
    } else {
        for (unsigned i = 0; i < frame_samples; ++i) {
            const int16_t *a = buffers.pcm[read % PCM_FRAMES].ch;
            const int16_t *b = buffers.pcm[(read + 1) % PCM_FRAMES].ch;
            for (unsigned ch = 0; ch < 2; ch++)
                out[i].ch[ch] = (int16_t)((a[ch] * (int)(rate - phase) + b[ch] * (int)phase) / (int)rate);
            phase += MIX_RATE;
            while (phase >= rate) {
                phase -= rate;
                read++;
            }
        }
    }
    if (format.mode == SBC_MODE_MONO)
        for (unsigned i = 0; i < frame_samples; ++i)
            out[i].ch[0] = (int16_t)(((int)out[i].ch[0] + out[i].ch[1]) / 2);
    __asm__ volatile("" ::: "memory");
    pcm_read = read;
}

static int encode_one(unsigned write)
{
    unsigned need = frame_samples;
    if (rate != MIX_RATE) {
        /* Taking the later phase before division includes both inputs
         * for the last output and every sample the cursor advances past. */
        unsigned end = phase + frame_samples * MIX_RATE;
        int extra = 2 * (int)rate - MIX_RATE;
        need = (end + (extra > 0 ? (unsigned)extra : 0)) / rate;
    }
    if (write - pcm_read < need)
        return 0;
    unsigned encoded_at = encoded_write, bytes = frame_bytes;
    if (ENCODED_BYTES - (encoded_at - encoded_read) < bytes) {
        ++encoded_stalled;
        return 0;
    }
    pcm_frame_t pcm[SBC_MAX_SAMPLES];
    uint8_t frame[MAX_FRAME];
    unsigned offset = encoded_at % ENCODED_BYTES;
    /* A contiguous frame can be encoded in place. The packetizer cannot
     * see it until the write cursor advances. */
    uint8_t *dst = offset + bytes <= ENCODED_BYTES ? buffers.encoded + offset : frame;
#if WZ_WIFI_SESSION
    uint32_t stamp = trace.tap[(pcm_read % PCM_FRAMES) / HP_TAP];
#endif
    read_pcm(pcm);
    if (sbc_encode(&buffers.encoder, &pcm[0].ch[0], 2, &pcm[0].ch[1], 2, &format, dst, bytes))
        return 0;
    if (dst == frame)
        for (unsigned i = 0; i < bytes; i++)
            buffers.encoded[(offset + i) % ENCODED_BYTES] = frame[i];
    encoded_write = encoded_at + bytes;
#if WZ_WIFI_SESSION
    trace.stamp[trace.produced++ % 32] = stamp;
    if (encoded_write - encoded_read > trace.encoded_max)
        trace.encoded_max = encoded_write - encoded_read;
#endif
    return 1;
}

void headphone_audio_service(void)
{
    if (!active)
        return;
    /* Catch up before another long foreground slice. Snapshot the producer
     * once so a busy DAC cannot keep the radio waiting indefinitely. */
    unsigned write = pcm_write;
    unsigned produced = 0;
#if WZ_WIFI_SESSION
    uint32_t now = core_ms(), start = HP_TEST_TICKS();
    if (now - trace.service > trace.gap) trace.gap = now - trace.service;
    trace.service = now;
#endif
    while (encode_one(write))
        produced = 1;
#if WZ_WIFI_SESSION
    uint32_t ticks = HP_TEST_TICKS() - start;
    if (produced && ticks > trace.ticks) trace.ticks = ticks;
#endif
    if (produced)
        stack_run_loop_resume();
}

void headphone_audio_retry_wake(uint32_t now)
{
    if (!active) return;
    if (wake.pulled != packets || wake.written != encoded_write) {
        /* A pull or fresh encoded data already gave the stack work. */
        wake.pulled = packets;
        wake.written = encoded_write;
        wake.at = now;
    } else if (ENCODED_BYTES - (encoded_write - encoded_read) < frame_bytes && now - wake.at >= 25u) {
        /* A full queue prevents ordinary producer wakes. Recheck controller
         * room even if its drain event failed to reach the stack. */
        wake.at = now;
        stack_run_loop_resume();
    }
}

int a2dp_sbc_encoder_get_data(uint8_t *packet, uint16_t capacity, int *frame_size)
{
    if (!frame_size)
        return 0;
    *frame_size = active ? (int)frame_bytes : 0;
    if (!active || !packet)
        return 0;
    /* The AC79 packetizer computes its RTP timestamp as sequence number
     * times this packet's frame count times 128. For a negotiated MTU,
     * wait for a complete packet so an early pull cannot rewind the clock. */
    unsigned bytes = capacity < ENCODED_BYTES ? capacity : ENCODED_BYTES;
    /* High bitrate sinks like the XM5 negotiate 119-byte stereo frames.
     * Four fit in 512 bytes with the 14-byte media header, and correspond
     * to exactly two DAC halves. Preserve the negotiated codec and rate. */
    if (frame_bytes > 100 && bytes > 498)
        bytes = 498;
    if (bytes > 15 * frame_bytes)
        bytes = 15 * frame_bytes; /* Four bits for frame count in an SBC media payload. */
    bytes -= bytes % frame_bytes;
    unsigned need = bytes;
    /* The first pull waits for HP_EXTRA_START more packets, if the ring can
     * still take two more frames then. The queue keeps that depth after. */
    if (!packets && (1u + HP_EXTRA_START) * bytes + 2u * frame_bytes <= ENCODED_BYTES)
        need = (1u + HP_EXTRA_START) * bytes;
    if (encoded_write - encoded_read < need) {
#if WZ_WIFI_SESSION
        ++trace.empty; /* An early poll is not necessarily an underrun. */
#endif
        return 0;
    }
    for (unsigned i = 0; i < bytes; i++)
        packet[i] = buffers.encoded[(encoded_read + i) % ENCODED_BYTES];
    encoded_read += bytes;
#if WZ_WIFI_SESSION
    if (bytes) {
        trace.consumed += bytes / frame_bytes;
        uint32_t now = core_ms();
        trace.peak_pull = hp_pull_gap(now);
        trace.pulled = now;
        trace.pulled_signal = trace.lost_signal;
    }
#endif
    if (bytes)
        packets++;
    return (int)bytes;
}

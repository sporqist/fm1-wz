/* SPDX-License-Identifier: GPL-3.0-only */
#include "headphone_audio.h"
#include <sbc.h>

/* Eight 256-frame DAC halves cover a measured 41 ms foreground gap,
 * including the half that can arrive immediately after the last service.
 * The encoded queue is the radio's slack: 8 KiB holds 68 frames of 119
 * bytes, 197 ms at bitpool 53, and more at a lower bitpool. */
#ifndef HP_SBC_BYTES
#define HP_SBC_BYTES 8192 /* 6 KiB over the old ring, from the pool reserve (2 KiB since 2026-12-08) */
#endif
enum { PCM_FRAMES = 2048, ENCODED_BYTES = HP_SBC_BYTES, MAX_FRAME = UINT8_MAX, MIX_RATE = 44100 };
_Static_assert(ENCODED_BYTES >= 2048 && !(ENCODED_BYTES & (ENCODED_BYTES - 1)), "counters wrap: a power of two");
/* The DAC clocks production and the radio drains as fast as the link
 * delivers. Match the two with the bitrate, never by dropping audio. Every
 * WINDOW_PACKETS packets (93 ms at four frames), while the queue grows past
 * 2 * QUEUE_LOW_MS or stands still over QUEUE_HIGH_MS (a shrinking queue is
 * a radio catching up: the delay is cheaper), pick the bitpool whose packets
 * fit the bytes the radio moved in that window, less a share that drains the
 * backlog over DRAIN_PACKETS packets; at most a quarter lower per window.
 * Only a window in which no poll found the queue short of a packet says the
 * radio is the limit: with such a poll the sink waited for the encoder (a
 * main-loop gap followed by a burst of encoding), and fewer bytes per packet
 * would not move the audio sooner. A radio that moved nothing gives no
 * estimate: past QUEUE_STALL_MS, size the bitpool so the free bytes last
 * until QUEUE_CAP_MS. Under QUEUE_LOW_MS, or after RAISE_WINDOWS calm windows
 * under twice that, raise it by one; under QUEUE_LOW_MS with the sink waiting
 * for us, halfway back to the negotiated value.
 * Half the negotiated bitpool is the floor. Out of bytes the PCM ring holds
 * on first; only beyond QUEUE_CAP_MS, or with the PCM ring nearly full, the
 * oldest whole packet goes: one splice instead of a run of rejected 32-frame
 * taps. One service encodes at most ENCODE_BATCH frames unless the PCM ring
 * is over half full (docs/experiments/headphone-queues.md). */
enum { QUEUE_HIGH_MS = 90, QUEUE_LOW_MS = 30, QUEUE_CAP_MS = 250, WINDOW_PACKETS = 8, RAISE_WINDOWS = 2,
       PACKET_OVERHEAD = 18, DRAIN_PACKETS = 86, QUEUE_STALL_MS = 150,
       DEFAULT_PACKET = 4, ENCODE_BATCH = 8 };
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
static volatile unsigned drop_events __attribute__((section(".pool")));
static volatile unsigned encoded_stalled __attribute__((section(".pool")));
static struct {
    uint32_t at;
    unsigned pulled, written;
} wake __attribute__((section(".pool")));
static unsigned packets;
static unsigned rate, phase, frame_samples, frame_bytes, encoded_read, encoded_write;
/* Queued SBC frames, the packet length in frames (fixed by the first pull,
 * so every RTP timestamp step stays the same) and the frame it counts from. */
static unsigned frames_written, frames_read, group, group_base;
static struct {
    unsigned max, floor, min, calm, window, last_ms, capped, pulled_bytes, pulled_packets, judged;
    unsigned low_frames, shed, shed_events, queue_max_ms;
    unsigned early; /* polls in this window that found less than a packet queued */
} ctl;
/* Three contexts (HP_SWI): the tap in the audio ISR (priority 3) writes the PCM ring; the encoder, the producer, in
 * its software interrupt (priority 1) reads the PCM ring and writes the SBC queue; the SDK's A2DP sender, the
 * consumer, pulls packets on the main loop (a BT task; never from an interrupt) and preempts neither. One core, in
 * order: an interrupt sees the interrupted code's stores in program order, so compiler barriers order each hand-off.
 * Every index has one writer. PCM: pcm_write the tap, pcm_read and phase the encoder. SBC: encoded_write and
 * frames_written the encoder; encoded_read and frames_read the consumer. A whole packet the encoder sheds at the cap
 * moves its own pair, swi.shed_bytes / shed_frames, past it; the consumer jumps there at its next pull, and until
 * then the encoder counts from the later of the two (head()). A pull changes two words and copies from the ring, so
 * the encoder never runs during one: it finds swi.pulling set, returns, and the pull pends it again when done. The
 * rest of what both sides touch (the window counters adapt() reads and clears, capped, trace.consumed) is then
 * never changed by both at once either. No BT-stack call from the interrupt: a run that encoded counts swi.kicks,
 * and the main loop's service resumes the stack's run loop when it sees a new one. */
static volatile struct {
    unsigned shed_bytes, shed_frames, pulling, kicks, kicks_seen;
    uint32_t at;                                  /* core_ms() of the encoder's last run */
    uint32_t runs, ticks, main, deferred;         /* hp_swi_diag */
    uint32_t send_gap;                            /* the longest time between two pulls since the last query */
    uint32_t pc, samples;                         /* where the interrupt came in: the latest, how many */
    uint32_t busy;                                /* its ticks since power-on, the audio ISR's left out */
    unsigned pulled;                              /* a pull pended this run: its PC is the pull's, no sample */
} swi __attribute__((section(".pool")));
extern void stack_run_loop_resume(void);
unsigned headphone_audio_active(void) { return active; }
unsigned headphone_audio_packets(void) { return packets; }

static unsigned sbc_bytes(unsigned bitpool)
{
    struct sbc_frame f = format;
    f.bitpool = (int)bitpool;
    return sbc_get_frame_size(&f);
}

/* The queued frame at this byte offset. Its header's third byte is its bitpool. */
static unsigned size_at(unsigned at) { return sbc_bytes(buffers.encoded[(at + 2u) % ENCODED_BYTES]); }

/* The oldest queued frame (its number; *bytes its offset): where the consumer is, or past it what the encoder shed. */
static unsigned head(unsigned *bytes)
{
    unsigned f = frames_read, b = encoded_read;
    if ((int)(swi.shed_frames - f) > 0) {
        f = swi.shed_frames;
        b = swi.shed_bytes;
    }
    *bytes = b;
    return f;
}

static unsigned queued_ms(void)
{
    unsigned b;
    return rate ? (frames_written - head(&b)) * frame_samples * 1000u / rate : 0;
}

static unsigned room(void)
{
    unsigned b;
    (void)head(&b);
    return ENCODED_BYTES - (encoded_write - b);
}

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
    return active && trace.lost_signal - trace.pulled_signal >= 64 && hp_source(now) && ctl.capped &&
           now - trace.pulled >= 4000u;
}

void hp_audio_stats(unsigned v[HP_COUNT])
{
    unsigned count = trace.produced - trace.consumed;
    unsigned read = pcm_read, write = pcm_write, at;
    uint32_t now = core_ms();
    (void)head(&at);
    v[HP_HZ] = active ? rate : 0;
    v[HP_BYTES] = active ? frame_bytes : 0;
    v[HP_PCM] = write - read;
    v[HP_SBC] = encoded_write - at;
    v[HP_PCM_MAX] = trace.pcm_max;
    v[HP_SBC_MAX] = trace.encoded_max;
    v[HP_DROP] = pcm_dropped;
    v[HP_FULL] = encoded_stalled;
    v[HP_EMPTY] = trace.empty;
    v[HP_SOURCE] = hp_audio_input() == 2;
    /* Past the stamp history, the queued audio's duration plus the PCM in front of it. */
    v[HP_AGE] = count > 32 ? queued_ms() + (rate ? (write - read) * 1000u / MIX_RATE : 0) :
                count ? now - trace.stamp[trace.consumed % 32] :
                write != read ? now - trace.tap[(read % PCM_FRAMES) / HP_TAP] : 0;
    v[HP_PULL] = active ? now - trace.pulled : 0;
    v[HP_PEAK_PULL] = active ? hp_pull_gap(now) : 0;
    v[HP_GAP] = trace.gap;
    v[HP_ENCODE] = trace.ticks / 24;
    v[HP_LAST_DROP] = prior[0];
    v[HP_LAST_FULL] = prior[1];
    v[HP_LAST_PULL] = prior[2];
    v[HP_BITPOOL] = active ? (unsigned)format.bitpool : 0;
    v[HP_BITPOOL_MIN] = active ? ctl.min : 0;
    v[HP_LOW_FRAMES] = ctl.low_frames;
    v[HP_SHED] = ctl.shed;
    v[HP_SHED_EVENTS] = ctl.shed_events;
    v[HP_DROP_EVENTS] = drop_events;
    v[HP_QUEUE_MS] = queued_ms();
    v[HP_QUEUE_MAX_MS] = ctl.queue_max_ms;
}

void hp_swi_diag(uint32_t w[HP_SWI_N])
{
    w[0] = swi.runs;
    w[1] = swi.ticks / 24u;
    w[2] = swi.main;
    w[3] = swi.deferred;
    w[4] = swi.send_gap;
    swi.send_gap = 0;
}

uint32_t headphone_audio_sample(uint32_t *pc)
{
    uint32_t n = swi.samples;
    if (pc) *pc = swi.pc;
    return n;
}

uint32_t headphone_audio_swi_ticks(void) { return swi.busy; }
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
    frames_written = frames_read = group = group_base = 0;
    swi.shed_bytes = swi.shed_frames = swi.pulling = swi.runs = swi.ticks = swi.main = swi.deferred = 0;
    ctl = (__typeof__(ctl)){0};
    pcm_dropped = encoded_stalled = drop_events = 0;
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
    ctl.max = ctl.min = (unsigned)format.bitpool;
    ctl.floor = ctl.max / 2 < 2 ? 2 : ctl.max / 2;
    sbc_reset(&buffers.encoder);
    active = 1;
    return 0;
}

/* A full ring rejects a block, and the stream jumps from the newest queued
 * block A to the block after the rejected one, B. A step that size is a click
 * in the headset. Instead, fade A out and B in over A's frames (raised
 * cosine): the ring then ends exactly where B ends, so the next block joins
 * without a step, and the jump into A's first frame is a fraction of a
 * quantization step. The same frames are lost as before; the encoder reads
 * the oldest end of a full ring, nearly 2,048 frames away from A. A run of
 * rejected blocks blends each one into the same tail. */
enum { SPLICE_FRAMES = 32 };
static const uint16_t splice_fade[SPLICE_FRAMES] = { /* Q14, (1 - cos(pi (i + 1) / 32)) / 2 */
    39, 157, 353, 624, 967, 1381, 1859, 2399, 2995, 3641, 4330, 5057, 5814, 6594, 7389, 8192,
    8995, 9790, 10570, 11327, 12054, 12743, 13389, 13985, 14525, 15003, 15417, 15760, 16031, 16227, 16345, 16384};
static void splice_tail(const int32_t *stereo, unsigned frames, unsigned write)
{
    if (frames != SPLICE_FRAMES || write - pcm_read < 4u * SPLICE_FRAMES)
        return;
    for (unsigned i = 0; i < SPLICE_FRAMES; i++) {
        int16_t *dst = buffers.pcm[(write - SPLICE_FRAMES + i) % PCM_FRAMES].ch;
        int w = splice_fade[i];
        for (unsigned ch = 0; ch < 2; ch++)
            dst[ch] = (int16_t)((dst[ch] * (16384 - w) + (int16_t)stereo[2 * i + ch] * w) >> 14);
    }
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
        ++drop_events;
        splice_tail(stereo, frames, write);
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
#if HP_SWI
    if (write + frames - pcm_read >= frame_samples)
        fm1_swi_pend(); /* an SBC frame's worth: the encoder runs once this ISR returns */
#endif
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

/* The bitpool for the packet that starts now, judged once per WINDOW
 * packets. With a queue that grew past 2 * QUEUE_LOW_MS, or stands over
 * QUEUE_HIGH_MS, and no poll in the window that found it short, the radio is
 * the limit, so what it moved in the window is what it can move. A queue
 * that shrinks is a radio catching up after a gap: delay is cheaper than
 * quality, so it keeps the bitpool. Otherwise choose the largest
 * bitpool whose packets fit that, less a share that drains the backlog in
 * about a second (DRAIN_PACKETS). It rises by one at most per window. A
 * stalled radio (nothing pulled) gives no estimate; only near the cap it
 * steps down to fit more audio into the bytes. Under QUEUE_HIGH_MS, two
 * windows that did not grow raise the bitpool by one, back to the
 * negotiated value; under QUEUE_LOW_MS with a waiting sink, halfway back.
 * A standing queue does not lower the quality. */
static void adapt(void)
{
    if (++ctl.window < WINDOW_PACKETS)
        return;
    unsigned ms = queued_ms(), bitpool = (unsigned)format.bitpool;
    unsigned moved = ctl.pulled_bytes, pulls = ctl.pulled_packets, f = group ? group : DEFAULT_PACKET;
    unsigned prev = ctl.last_ms, waited = ctl.early;
    int growth = (int)ms - (int)prev;
    ctl.window = ctl.pulled_bytes = ctl.pulled_packets = ctl.early = 0;
    ctl.last_ms = ms;
    if (prev > QUEUE_LOW_MS && pulls >= WINDOW_PACKETS / 2 && !waited &&
        ((growth > 0 && ms > 2 * QUEUE_LOW_MS) || (!growth && ms > QUEUE_HIGH_MS))) {
        /* Bytes per packet the link sustains, with the media and L2CAP headers. */
        unsigned per = (moved + PACKET_OVERHEAD * pulls) / WINDOW_PACKETS;
        unsigned backlog = (ms - QUEUE_LOW_MS) * rate / 1000u / (f * frame_samples);
        unsigned target = per * DRAIN_PACKETS / (DRAIN_PACKETS + backlog);
        unsigned next = bitpool < ctl.max ? bitpool + 1 : bitpool;
        unsigned least = bitpool * 3u / 4u; /* at most a quarter per window */
        while (next > ctl.floor && next > least && f * sbc_bytes(next) + PACKET_OVERHEAD > target)
            --next;
        bitpool = next;
        ctl.calm = 0;
    } else if (ms > QUEUE_STALL_MS) {
        /* Stalled this long: make the free bytes last until the time cap. */
        unsigned frames = (QUEUE_CAP_MS - (ms < QUEUE_CAP_MS ? ms : QUEUE_CAP_MS)) * rate / 1000u / frame_samples;
        unsigned free = room();
        while (frames && bitpool > ctl.floor && sbc_bytes(bitpool) * frames > free)
            --bitpool;
        ctl.calm = 0;
    } else if (ms > QUEUE_HIGH_MS) {
        ctl.calm = 0;
    } else if (ms < QUEUE_LOW_MS || (ms < 2 * QUEUE_LOW_MS && growth <= 0)) {
        if (bitpool < ctl.max && (ms < QUEUE_LOW_MS || ++ctl.calm >= RAISE_WINDOWS)) {
            /* A sink that found the queue short had room for more bytes. */
            bitpool += waited && ms < QUEUE_LOW_MS ? (ctl.max - bitpool + 1u) / 2u : 1u;
            ctl.calm = 0;
        }
    } else {
        ctl.calm = 0;
    }
    format.bitpool = (int)bitpool;
    if (bitpool < ctl.min) ctl.min = bitpool;
}

/* Drop the oldest whole packet. Reads stay on packet boundaries, so the
 * next pull still carries one packet of frames that share one size. */
static void shed_packet(void)
{
    unsigned at, n = group ? group : DEFAULT_PACKET, f = head(&at);
    if (frames_written - f < n)
        return;
    for (unsigned i = 0; i < n; ++i)
        at += size_at(at);
    swi.shed_bytes = at; /* (the consumer reads the pair only in a pull, when this cannot run) */
    swi.shed_frames = f + n;
    ctl.shed += n * frame_samples;
    ++ctl.shed_events;
#if WZ_WIFI_SESSION
    trace.consumed += n;
    if (hp_source(core_ms())) trace.lost_signal += n * frame_samples / HP_TAP;
#endif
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
    /* Bitpool changes only where a packet starts, once the first pull has
     * fixed the packet length. Until then every frame has the full size. */
    if (group && (frames_written - group_base) % group == 0 && ctl.judged != frames_written + 1u) {
        ctl.judged = frames_written + 1u; /* once per boundary, also when the queue holds the frame back */
        adapt();
    }
    unsigned bytes = sbc_bytes((unsigned)format.bitpool);
    unsigned no_room = room() < bytes;
    if (no_room || queued_ms() >= QUEUE_CAP_MS) {
        ctl.capped = 1;
        /* Out of bytes, the PCM ring holds the rest of its 46 ms first,
         * keeping two halves of room for the tap. */
        if (no_room && write - pcm_read + 2u * 256u <= PCM_FRAMES)
            return 0;
        ++encoded_stalled; /* At its cap: the receiver or the radio fell this far behind. */
        shed_packet();
        if (room() < bytes)
            return 0;
    }
    unsigned encoded_at = encoded_write;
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
    __asm__ volatile("" ::: "memory"); /* the frame's bytes before the indices that publish it */
    encoded_write = encoded_at + bytes;
    ++frames_written;
    if ((unsigned)format.bitpool < ctl.max) ++ctl.low_frames;
    unsigned ms = queued_ms();
    if (ms > ctl.queue_max_ms) ctl.queue_max_ms = ms;
#if WZ_WIFI_SESSION
    trace.stamp[trace.produced++ % 32] = stamp;
    if (ENCODED_BYTES - room() > trace.encoded_max)
        trace.encoded_max = ENCODED_BYTES - room();
#endif
    return 1;
}

/* One encoder run over what the PCM ring holds now (a snapshot: a busy DAC cannot keep it going), at most limit
 * frames. trace.gap is the longest time between two runs: the encoder service gap. */
static unsigned encode_run(unsigned limit)
{
    unsigned write = pcm_write, produced = 0;
#if WZ_WIFI_SESSION
    uint32_t now = core_ms(), start = HP_TEST_TICKS();
    if (now - trace.service > trace.gap) trace.gap = now - trace.service;
    trace.service = now;
#endif
    while (produced < limit && encode_one(write))
        produced++;
#if WZ_WIFI_SESSION
    uint32_t ticks = HP_TEST_TICKS() - start;
    if (produced && ticks > trace.ticks) trace.ticks = ticks;
#endif
    if (produced) ++swi.kicks;
    return produced;
}

#if HP_SWI
extern volatile uint32_t core_audio_isr_ticks; /* audio.c: the audio ISR's ticks since power-on */
/* The software interrupt: everything the ring holds, in one run. It cannot yield to the main loop, so a limit would
 * only end the run early. The time kept leaves out the audio ISR's renders inside it. */
void headphone_audio_swi(uint32_t pc)
{
    if (swi.pulled) {
        swi.pulled = 0; /* pended by a pull: pc is that pull's return, not a sample of the interrupted run */
    } else {
        swi.pc = pc;
        ++swi.samples;
    }
    if (!active)
        return;
    if (swi.pulling) {
        ++swi.deferred; /* the pull pends this again when done */
        return;
    }
    swi.at = core_ms();
    uint32_t t0 = HP_TEST_TICKS(), isr0 = core_audio_isr_ticks;
    unsigned produced = encode_run(~0u);
    /* The audio ISR adds its ticks when it ends. Read its total before the clock: an ISR that runs between the two
     * reads then stays in the wall time, never in the part taken out (the other order gave a negative run, which
     * the unsigned sum reported as about 179 s). The start reads the clock first for the same reason. */
    uint32_t isr1 = core_audio_isr_ticks, wall = HP_TEST_TICKS() - t0, isr = isr1 - isr0;
    uint32_t t = wall > isr ? wall - isr : 0;
    swi.busy += t;
    if (produced) {
        ++swi.runs;
        if (t > swi.ticks) swi.ticks = t;
    }
}

void headphone_audio_tick(void)
{
    if (active && pcm_write - pcm_read >= frame_samples && core_ms() - swi.at >= 2u)
        fm1_swi_pend();
}
#endif

void headphone_audio_service(void)
{
    if (!active)
        return;
#if HP_SWI
    /* The main loop only pends the interrupt, which runs at once. PCM still waiting with no run for 5 ms: the
     * interrupt was held off (interrupts off, a pull, the renders); counted. */
    if (pcm_write - pcm_read >= frame_samples) {
        if (core_ms() - swi.at >= 5u) ++swi.main;
        fm1_swi_pend();
    }
#else
    /* Catch up before another long foreground slice. */
    encode_run(pcm_write - pcm_read > PCM_FRAMES / 2 ? ~0u : ENCODE_BATCH);
#endif
    if (swi.kicks != swi.kicks_seen) {
        swi.kicks_seen = swi.kicks;
        stack_run_loop_resume();
    }
}

void headphone_audio_retry_wake(uint32_t now)
{
    if (!active) return;
    if (wake.pulled != packets || wake.written != encoded_write) {
        /* A pull or fresh encoded data already gave the stack work. */
        wake.pulled = packets;
        wake.written = encoded_write;
        wake.at = now;
    } else if (ctl.capped && now - wake.at >= 25u) {
        /* A queue at its cap since the last pull: recheck controller room
         * even if its drain event failed to reach the stack. */
        wake.at = now;
        stack_run_loop_resume();
    }
}

static int take_packet(uint8_t *packet, uint16_t capacity, int *frame_size)
{
    /* The AC79 packetizer computes its RTP timestamp as sequence number
     * times this packet's frame count times 128 (a2dp_source.c
     * __source_send_media_packet). Every packet of a session therefore
     * carries the same number of frames, all of one size, and an early
     * pull waits for a complete packet. */
    unsigned bytes = capacity < ENCODED_BYTES ? capacity : ENCODED_BYTES;
    /* High bitrate sinks like the XM5 negotiate 119-byte stereo frames.
     * Four fit in 512 bytes with the 14-byte media header, and correspond
     * to exactly two DAC halves. Preserve the negotiated codec and rate. */
    if (frame_bytes > 100 && bytes > 498)
        bytes = 498;
    if (bytes > 15 * frame_bytes)
        bytes = 15 * frame_bytes; /* Four bits for frame count in an SBC media payload. */
    unsigned frames = bytes / frame_bytes;
    if (!group && frames) {
        group = frames;
        group_base = frames_read;
    }
    if (!frames || frames < group)
        return 0;
    unsigned need = group;
    /* The first pull waits for HP_EXTRA_START more packets, if the ring can
     * still take two more frames then. The queue keeps that depth after. */
    if (!packets && ((1u + HP_EXTRA_START) * group + 2u) * frame_bytes <= ENCODED_BYTES)
        need = (1u + HP_EXTRA_START) * group;
    if (frames_written - frames_read < need) {
        if (packets) ++ctl.early; /* (not the startup threshold's wait) */
#if WZ_WIFI_SESSION
        ++trace.empty; /* An early poll is not necessarily an underrun. */
#endif
        return 0;
    }
    unsigned size = size_at(encoded_read), taken = 0, n = 0;
    while (n < group && size_at(encoded_read + taken) == size) {
        taken += size;
        ++n;
    }
    for (unsigned i = 0; i < taken; i++)
        packet[i] = buffers.encoded[(encoded_read + i) % ENCODED_BYTES];
    encoded_read += taken;
    frames_read += n;
    *frame_size = (int)size;
    ctl.capped = 0;
    ctl.pulled_bytes += taken;
    ++ctl.pulled_packets;
#if WZ_WIFI_SESSION
    trace.consumed += n;
    uint32_t now = core_ms();
    if (packets && now - trace.pulled > swi.send_gap) swi.send_gap = now - trace.pulled;
    trace.peak_pull = hp_pull_gap(now);
    trace.pulled = now;
    trace.pulled_signal = trace.lost_signal;
#endif
    packets++;
    return (int)taken;
}

int a2dp_sbc_encoder_get_data(uint8_t *packet, uint16_t capacity, int *frame_size)
{
    if (!frame_size)
        return 0;
    *frame_size = active ? (int)frame_bytes : 0;
    if (!active || !packet)
        return 0;
    swi.pulling = 1; /* (volatile: no load below moves above it) */
    __asm__ volatile("" ::: "memory");
    if ((int)(swi.shed_frames - frames_read) > 0) { /* past what the encoder shed */
        encoded_read = swi.shed_bytes;
        frames_read = swi.shed_frames;
    }
    int n = take_packet(packet, capacity, frame_size);
    __asm__ volatile("" ::: "memory");
    swi.pulling = 0;
#if HP_SWI
    swi.pulled = 1;
    fm1_swi_pend(); /* room for the encoder, or a run this pull put off */
#endif
    return n;
}

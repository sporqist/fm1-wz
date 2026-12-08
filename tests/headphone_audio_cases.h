/* SPDX-License-Identifier: GPL-3.0-only */
/* Runs inside audio_isr_test, through audio_block and the vendor media callbacks. */
#include <assert.h>
#include <sbc.h>

static unsigned headphone_wakes;
void stack_run_loop_resume(void) { headphone_wakes++; }

static void headphone_lost_drain(void)
{
    uint8_t setup[] = {0, 0, 0, 0, SBC_FREQ_44K1, 3, 1, SBC_MODE_JOINT_STEREO, 0, 37};
    int32_t pcm[2 * SBC_MAX_SAMPLES] = {0};
    uint8_t packet[640];
    int size;
    assert(!a2dp_sbc_encoder_init(setup));
    /* 128 blocks (371 ms) take the encoded queue to its 250 ms cap. */
    for (unsigned i = 0; i < 128; ++i) {
        headphone_audio_tap(pcm, SBC_MAX_SAMPLES);
        headphone_audio_service();
    }
    unsigned wakes = headphone_wakes;
    /* No TX room for the original wakes or the first two retries. The
     * controller becomes ready just after the second retry, without an event. */
    for (uint32_t now = 100; now < 175; ++now) {
        headphone_audio_retry_wake(now);
        assert(headphone_wakes == wakes + (now - 100) / 25);
    }
    assert(!headphone_audio_packets());
    headphone_audio_retry_wake(175);
    assert(headphone_wakes == wakes + 3);
    assert(a2dp_sbc_encoder_get_data(packet, sizeof packet, &size) > 0);
    assert(headphone_audio_packets() == 1);
    headphone_audio_retry_wake(176);
    headphone_audio_retry_wake(201);
    assert(headphone_wakes == wakes + 3); /* The pull left room in the queue. */
    assert(!a2dp_sbc_encoder_init(NULL));
    headphone_audio_retry_wake(250);
    assert(headphone_wakes == wakes + 3);
}

enum headphone_schedule { STEADY, PANEL_JITTER, LONG_GAPS };

static uint32_t headphone_stream(enum headphone_schedule schedule, unsigned *frames)
{
    uint8_t setup[] = {0, 0, 0, 0, SBC_FREQ_44K1, 3, 1, SBC_MODE_JOINT_STEREO, 0, 37};
    static const unsigned slices[] = {225, 575, 400, 955, 675, 384, 720, 192, 912, 550};
    /* Two 42 ms gaps followed by an 18 ms radio slice. Depending on the
     * DAC phase, eight 256-frame halves can arrive during either long gap. */
    static const unsigned long_slices[] = {1856, 1856, 794, 256, 511};
    enum { INPUT = 504 * HALF_FRAMES, STALL = 1800 };
    int32_t pcm[2 * HALF_FRAMES];
    uint8_t packet[640];
    uint32_t hash = 2166136261u;
    unsigned rendered = 0, time = 0, slice = 0;
    int size;
    assert(!a2dp_sbc_encoder_init(setup));
    assert(!a2dp_sbc_encoder_get_data(NULL, 0, &size) && size > 1);
    const unsigned span = sizeof packet / (unsigned)size * 128;
    unsigned next_pull = span;
    *frames = 0;
    /* A 44.1 kHz DAC produces 256-frame bursts. The panel schedule also
     * delays SDK pulls by 40.8 ms. Drain all complete packets afterwards. */
    while (rendered < INPUT || time < INPUT + 8 * HALF_FRAMES) {
        if (schedule == LONG_GAPS)
            time += long_slices[slice++ % (sizeof long_slices / sizeof *long_slices)];
        else if (schedule == PANEL_JITTER)
            time += slices[slice++ % (sizeof slices / sizeof *slices)];
        else
            time += 128;
        while (rendered < INPUT && rendered + HALF_FRAMES <= time) {
            for (unsigned i = 0; i < HALF_FRAMES; ++i) {
                pcm[2 * i] = (int)((rendered + i) * 355u % 12000u) - 6000;
                pcm[2 * i + 1] = (int)((rendered + i) * 167u % 10000u) - 5000;
            }
            headphone_audio_tap(pcm, HALF_FRAMES);
            rendered += HALF_FRAMES;
        }
        headphone_audio_service();
        if (schedule != PANEL_JITTER || time % (6 * STALL) > STALL || rendered == INPUT) {
            while (time >= next_pull) {
                int n = a2dp_sbc_encoder_get_data(packet, sizeof packet, &size);
                if (!n) break;
                assert(n == (int)(span / 128) * size);
                for (int i = 0; i < n; ++i)
                    hash = (hash ^ packet[i]) * 16777619u;
                *frames += span;
                next_pull += span;
            }
        }
        if (schedule != LONG_GAPS)
            headphone_audio_service();
    }
    assert(*frames == INPUT);
    return hash;
}

static void test_high_rate_packets(void)
{
    uint8_t setup[] = {0,0,0,0,SBC_FREQ_44K1,3,1,SBC_MODE_JOINT_STEREO,0,53};
    uint8_t packet[700];
    int32_t pcm[256 * 2];
    int16_t left[128], right[128];
    sbc_t decoder;
    struct sbc_frame parsed;
    int size;
    assert(!a2dp_sbc_encoder_init(setup));
    sbc_reset(&decoder);
    for (unsigned half = 0; half < 512; ++half) {
        for (unsigned i = 0; i < 512; ++i)
            pcm[i] = (int)((i * 331 + half) % 12000) - 6000;
        headphone_audio_tap(pcm, 256);
        headphone_audio_service();
        int n = a2dp_sbc_encoder_get_data(packet, sizeof packet, &size);
        assert(size == 119 && n == ((half & 1) ? 476 : 0));
        for (int i = 0; i < n; i += size) {
            assert(!sbc_decode(&decoder, packet+i, size, &parsed, left, 1, right, 1));
            assert(parsed.freq == SBC_FREQ_44K1 && parsed.bitpool == 53);
        }
    }
    assert(headphone_audio_packets() == 256);
    assert(!a2dp_sbc_encoder_init(NULL));
}

static void test_headphone_audio(void)
{
    test_high_rate_packets();
    uint8_t setup[16] = {0}; /* flags, frequency, blocks, subbands, mode, allocation, bitpool, endian */
    uint8_t packet[700];
    int32_t dac[2 * CTL];
    int16_t l[SBC_MAX_SAMPLES], r[SBC_MAX_SAMPLES];
    struct sbc_frame parsed;
    sbc_t decoder;
    int size;
    const char *path = getenv("HEADPHONE_SBC_CAPTURE");
    FILE *capture = path ? fopen(path, "wb") : NULL;
    assert(!path || capture);
    smp_factory_seek_init();
    assert(!memcmp(factory_seek.p, SMP_SEEK_P, sizeof factory_seek.p));
    assert(!memcmp(factory_seek.ix, SMP_SEEK_I, sizeof factory_seek.ix));
    headset_open = 1;
    update_dac_route();
    for (unsigned freq = 0; freq < 4; freq++) {
        setup[4] = freq;
        setup[5] = 3; /* 16 blocks */
        setup[6] = 1; /* 8 subbands */
        setup[7] = freq == 0 ? SBC_MODE_MONO : SBC_MODE_JOINT_STEREO;
        setup[9] = freq == SBC_FREQ_44K1 ? 37 : 35;
        host_init_live();
        bench.mode = 0;
        sbc_reset(&decoder);
        assert(a2dp_sbc_encoder_init(setup) == 0);
        unsigned frames = 0, loud = 0, stereo = 0, pulls = 0;
        assert(!a2dp_sbc_encoder_get_data(packet, 1, &size) && size > 1);
        unsigned packet_frames = sizeof packet / (unsigned)size;
        if (packet_frames > 15)
            packet_frames = 15;
        assert(!headphone_audio_packets());
        for (unsigned i = 0; i < 2048; i++) {
            if (i % 96 == 0) {
                unsigned t = (i / 96) % 4;
                trk[t].p[P_PAN] = t % 2 ? 48 : -48;
                drum_hit(&trk[t], 114);
            }
            audio_block(dac, CTL);
            if (i * CTL >= (1u << OUT_SHIFT))
                for (unsigned j = 0; j < 2 * CTL; ++j)
                    assert(!dac[j]); /* The decoded Bluetooth channels still carry the kit. */
            if (i % 16 != 3 && i % 16 != 15)
                continue;
            headphone_audio_service();
            assert(a2dp_sbc_encoder_get_data(packet, 1, &size) == 0);
            assert(headphone_audio_packets() == pulls);
            int n;
            while ((n = a2dp_sbc_encoder_get_data(packet, sizeof packet, &size)) > 0) {
                assert(headphone_audio_packets() == ++pulls);
                /* The SDK derives timestamps with this packet's frame count,
                 * so uneven producer batches must not change its RTP span. */
                assert(size > 1 && n == (int)packet_frames * size);
                for (int p = 0; p < n; p += size) {
                    assert(!sbc_decode(&decoder, packet + p, size, &parsed, l, 1, r, 1));
                    assert(parsed.freq == freq && parsed.mode == setup[7] && parsed.bitpool == setup[9]);
                    for (int s = 0; s < parsed.nblocks * parsed.nsubbands; s++) {
                        loud += abs(l[s]) > 50;
                        if (parsed.mode != SBC_MODE_MONO)
                            stereo += abs(l[s] - r[s]) > 50;
                    }
                    frames++;
                }
                if (capture && freq == SBC_FREQ_44K1)
                    assert(fwrite(packet, 1, n, capture) == (size_t)n);
            }
        }
        unsigned expected = (unsigned)(((uint64_t)2048 * CTL * sbc_get_freq_hz(freq)) / (44100 * 128));
        /* The resampler can still owe one frame, and the final RTP packet
         * stays queued until all of its SBC frames are ready. */
        assert(frames <= expected && expected - frames <= packet_frames && loud > 100 && (freq == 0 || stereo > 100));
        assert(a2dp_sbc_encoder_init(NULL) == 0);
        assert(!a2dp_sbc_encoder_get_data(packet, sizeof packet, &size) && !size && !headphone_audio_packets());
        printf("headphone mix: %u Hz, %u SBC frames decoded\n", sbc_get_freq_hz(freq), frames);
    }
    setup[9] = 1;
    assert(a2dp_sbc_encoder_init(setup) < 0 && headphone_wakes);
    setup[9] = 240; /* Exceeds the SDK's one-byte RTP frame length. */
    assert(a2dp_sbc_encoder_init(setup) < 0 && !headphone_audio_active());
    setup[4] = SBC_FREQ_44K1;
    setup[9] = 37;
    assert(!a2dp_sbc_encoder_init(setup));
    assert(!a2dp_sbc_encoder_get_data(NULL, 0, &size) && size > 1);
    unsigned whole_packet = sizeof packet / (unsigned)size;
    memset(dac, 0, sizeof dac);
    for (unsigned left = whole_packet * 128; left;) {
        unsigned n = left < CTL ? left : CTL;
        headphone_audio_tap(dac, n);
        headphone_audio_service();
        left -= n;
    }
    /* A 44.1 kHz packet needs exactly as many source frames as it represents. */
    int bytes = (int)whole_packet * size;
    assert(a2dp_sbc_encoder_get_data(packet, sizeof packet, &size) == bytes);
    unsigned reference_frames, jitter_frames;
    uint32_t reference = headphone_stream(STEADY, &reference_frames);
    assert(headphone_stream(PANEL_JITTER, &jitter_frames) == reference && jitter_frames == reference_frames);
    assert(headphone_stream(LONG_GAPS, &jitter_frames) == reference && jitter_frames == reference_frames);
    printf("headphone jitter: all %u stereo frames matched across panel and back-to-back 42 ms gaps\n", jitter_frames);
    headphone_lost_drain();
    if (capture)
        assert(fclose(capture) == 0);
    headset_open = 0;
    update_dac_route();
}

/* SPDX-License-Identifier: GPL-3.0-only */
#if FELUCCA_AUDIO_PROFILE
enum {
    AP_VOICES = 0, AP_INSERTS = NTRK, AP_TRACK = 2 * NTRK,
    AP_EVENTS = 3 * NTRK, AP_BUSES, AP_MASTER, AP_IO, AP_N
};

static struct {
    uint32_t sum[AP_N], worst[AP_N], half[AP_N], stamp;
    uint32_t count, late, max_us;
    volatile uint8_t on;
} audio_profile __attribute__((section(".pool")));

static void audio_profile_stop(void)
{
    audio_profile.on = 0;
    RING_PUBLISH();
}

static void audio_profile_start(void)
{
    audio_profile_stop();
    memset(&audio_profile, 0, sizeof audio_profile);
    RING_PUBLISH();
    audio_profile.on = 1;
}

static __attribute__((noinline)) void audio_profile_mark(unsigned stage)
{
    uint32_t now = fm1_ticks();
    audio_profile.half[stage] += now - audio_profile.stamp;
    audio_profile.stamp = now;
}

static void audio_profile_begin(void)
{
    memset(audio_profile.half, 0, sizeof audio_profile.half);
    audio_profile.stamp = fm1_ticks();
}

static void audio_profile_finish(uint32_t us, uint32_t late)
{
    for (unsigned i = 0; i < AP_N; i++)
        audio_profile.sum[i] += audio_profile.half[i];
    if (us > audio_profile.max_us) {
        audio_profile.max_us = us;
        memcpy(audio_profile.worst, audio_profile.half, sizeof audio_profile.worst);
    }
    audio_profile.late += late;
    if (++audio_profile.count == 2048u)
        audio_profile_stop();                         /* bound the sample window and keep the tick sums in range */
}
#define AP_MARK(stage) do { if (audio_profile.on) audio_profile_mark(stage); } while (0)
#else
#define AP_MARK(stage) ((void)0)
#endif

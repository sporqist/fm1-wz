/* SPDX-License-Identifier: GPL-3.0-only */
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
#define WZ_WIFI_SESSION 1
#define SESSION_WIRE_CLOCK 1
#include "wifi/panel.c"
#include <assert.h>

static int tap(void)
{
    int32_t source[CTL * 2], original[CTL * 2];
    for (unsigned i = 0; i < CTL * 2; i++) source[i] = (int)i - 29;
    memcpy(original, source, sizeof source);
    const int32_t *headphones = wz_private_mix(source, CTL);
    assert(!memcmp(source, original, sizeof source));
    return !!memcmp(headphones, source, sizeof source);
}

int main(void)
{
    device_init(0, 0);
    assert(device_shared_save_fixture(0, 34));
    assert(device_recovery_checkpoint());
    uint32_t saved = ss_recovery_stamp(), flash = st_crc32(hflash, sizeof hflash);
    song.master_q12 = 2048;
    for (unsigned guest = 0; guest < 2; ++guest) {
        ws.mode = guest ? WS_EDIT : WS_SHARE;
        replica.ready = 1;
        uint32_t before = ss_digest(), tracks[NTRK];
        for (unsigned i = 0; i < NTRK; ++i) tracks[i] = device_track_hash(i);
        device_media(1);
        wz_open(MI_PROJECTS);
        assert(wz_route == WZ_PROJECTS);
        wz_input(1u << panel.btn[B_OCTUP]);
        unsigned pcm = 0;
        for (unsigned i = 0; i < 40 && pj_preview; ++i) {
            for (unsigned j = 0; j < 32; ++j) pcm += tap();
            fm1_ms += 40;
            wz_input(0);
            if (pcm) break;
        }
        assert(pcm && pj_preview && !song.playing);
        wz_close();
        assert(!audition_left && !pj_preview && !tap());
        assert(before == ss_digest());
        for (unsigned i = 0; i < NTRK; ++i) assert(tracks[i] == device_track_hash(i));
        assert(saved == ss_recovery_stamp() && flash == st_crc32(hflash, sizeof hflash));
        printf("PASS %s preview, %u non-silent Bluetooth-only blocks, master and storage unchanged.\n",
               guest ? "guest" : "host", pcm);
    }
}

/* SPDX-License-Identifier: GPL-3.0-only */
/* Exercise the actual song, layout and shared transport receive path. */
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
#define SESSION_WIRE_CLOCK 1
#include "session_device.c"
#include <assert.h>

int main(void)
{
    device_init(1, NULL);
    fml_init(&bt_fml, FML_FOLLOWER);
    ws.mode = WS_EDIT;
    ws_layout = 1;
    uint8_t current[17] = {'S', 0, 8, 140};
    current[16] = 2;
    bt_fml_rx(current, sizeof current, 1);
    assert(song.g[G_BPM] == 140 && ws_offer_layout == 1 && !replica.song_start && bt_offer == BT_OFFER_USED);
    song.g[G_BPM] = 132; /* a local tempo edit awaiting confirmation */
    uint8_t stale[17] = {'S', 255, 7, 120};
    stale[16] = 1;
    bt_fml_rx(stale, sizeof stale, 2);
    assert(song.g[G_BPM] == 132 && ws_offer_layout == 1 && !replica.song_start && bt_fml.l_run == 2);
    bt_fml_rx(stale, 16, 3);
    assert(bt_offer == BT_OFFER_USED);
    stale[1] = 1;
    bt_fml_rx(stale, sizeof stale, 4);
    assert(song.g[G_BPM] == 120 && ws_offer_layout == 0 && replica.song_start && bt_fml.l_run == 1);
    return 0;
}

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
    assert(!peer_turn()); /* STATE never creates a panel gesture */
    ui.menu = 0;
    replica.ready = bt_fml.off_ok = 1;
    uint8_t turn[10] = {'T', 4, 0, 0, 0, 255, 255, 4, 0, 20};
    fm1_ms = UINT32_MAX - 500u;
    bt_fml_rx(turn, sizeof turn, 4);
    assert(peer_turn() == 4);
    draw_head();
    uint32_t badge = ui.head_sig;
    fm1_ms += 1099u;
    turn[1]++;
    bt_fml_rx(turn, sizeof turn, 5);
    assert(peer_turn() == 4);
    ++fm1_ms;
    assert(!peer_turn());
    draw_head();
    assert(badge != ui.head_sig);
    turn[5] = 1; turn[6] = 0;
    turn[7] = 254; turn[8] = 255;
    turn[1]++;
    bt_fml_rx(turn, sizeof turn, 6);
    assert(peer_turn() == -2);
    ui.menu = 1;
    turn[5]++; turn[1]++;
    bt_fml_rx(turn, sizeof turn, 7);
    ui.menu = 0;
    turn[1]++;
    bt_fml_rx(turn, sizeof turn, 8);
    assert(!peer_turn()); /* no replay after returning from a menu */
    link_control_reset();
    assert(!tempo_peer.serial && !tempo_out.serial);
    return 0;
}

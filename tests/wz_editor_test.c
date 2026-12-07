/* SPDX-License-Identifier: GPL-3.0-only */
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
#define FELUCCA_OTA 1
#define WZ_WIFI_SESSION 1
#define SESSION_WIRE_CLOCK 1
#include "wifi/panel.c"
#include <assert.h>
#undef FELUCCA_OTA
#define FELUCCA_OTA 1
static uint32_t ota_now_ms(void) { return fm1_ms; }
static void ota_idle(void) { so_r = so_w; }
#include "../firmware/src/editor_proto.h"
#include "../firmware/src/editor_pattern.c"
#include "../firmware/src/editor.c"

static unsigned serial;
static int send_cmd(unsigned cmd, const uint8_t *args, unsigned n)
{
    uint8_t frame[32] = { ED_H0, ED_H1, ED_H2, cmd, ++serial };
    assert(n <= sizeof frame - ED_MIN_FRAME);
    memcpy(frame + ED_MIN_FRAME, args, n);
    so_r = so_w;
    int duplicate = ed.last && ed.last_cmd == cmd && ed.last_seq == serial && ed.dup_n;
    ed_out[6] = 255;
    ed_handle(frame, ED_MIN_FRAME + n, fm1_ms);
    if (duplicate) {
        assert(so_r != so_w && ed.dup[4] == cmd && ed.dup[5] == serial);
        return ed.dup[6];
    }
    assert(ed_out[4] == cmd && ed_out[5] == serial && ed_out[6] != 255);
    return ed_out[6];
}
static int put(unsigned scope, unsigned track, unsigned id, unsigned value)
{
    uint8_t a[] = { scope, track, id & 127, id >> 7, value & 127, 64 + (value >> 7) };
    return send_cmd(ED_SET, a, sizeof a);
}
int main(void)
{
    device_init(0, 0);
    ws_mode(WS_SHARE);
    ws_layout = 1;
    wh.mask = 15;
    int old = trk[5].p[P_LEVEL];
    assert(put(ED_SC_TRACK, 5, P_LEVEL, 31) == ED_E_REFUSED && trk[5].p[P_LEVEL] == old);
    uint8_t steps[] = {ED_NONE, var_cur, 5, 0, 1, ED_STEP_ON, 60, 0};
    uint8_t lock[] = {ED_LK_SET, 5, 0, P_LEVEL, 42, 64};
    uint8_t preset[] = {5, 0, 0};
    assert(send_cmd(ED_STEPS_SET, steps, sizeof steps) == ED_E_REFUSED);
    assert(send_cmd(ED_LOCK_EDIT, lock, sizeof lock) == ED_E_REFUSED);
    assert(send_cmd(ED_PRESET_LOAD, preset, sizeof preset) == ED_E_REFUSED);
    assert(send_cmd(ED_RESTORE, lock, sizeof lock) == ED_E_BUSY);
    assert(send_cmd(ED_SMP_CLEAR, lock, 1) == ED_E_BUSY);
    steps[2] = lock[1] = preset[0] = 1;
    assert(send_cmd(ED_STEPS_SET, steps, sizeof steps) == ED_OK);
    assert(trk[1].step[0].on);
    assert(send_cmd(ED_LOCK_EDIT, lock, sizeof lock) == ED_OK);
    assert(lock_count(1));
    assert(send_cmd(ED_PRESET_LOAD, preset, sizeof preset) == ED_OK);
    song.playing = 1;
    live.active = 1;
    live.heard = fm1_ms;
    assert(send_cmd(ED_STEPS_SET, steps, sizeof steps) == ED_E_BUSY);
    assert(send_cmd(ED_LOCK_EDIT, lock, sizeof lock) == ED_E_BUSY);
    assert(send_cmd(ED_PRESET_LOAD, preset, sizeof preset) == ED_E_BUSY);
    trk[1].p[P_LSET] = 0;
    assert(put(ED_SC_TRACK, 1, P_LSET, SMP_NSETS) == ED_E_BUSY && !live.count);
    assert(!trk[1].p[P_LSET]);
    old = song.g[G_SWING];
    assert(put(ED_SC_GLOBAL, 0, G_SWING, 33) == ED_OK && song.g[G_SWING] == old);
    assert(ed_get_v14(ed_out + 11) == 33 && live.count == 1);
    --serial;
    assert(put(ED_SC_GLOBAL, 0, G_SWING, 33) == ED_OK && live.count == 1);
    assert(put(ED_SC_TRACK, 1, P_LEVEL, 39) == ED_OK && live.count == 2);
    assert(ed_get_v14(ed_out + 11) == 39 && live.note[1].owner == 39);
    live_block(live.note[1].at, 32);
    assert(song.g[G_SWING] == 33 && trk[1].p[P_LEVEL] == 39);
    live.count = LIVE_COUNT;
    live.pending = LIVE_WAIT;
    memset(live.waiting, 0, sizeof live.waiting);
    assert(put(ED_SC_TRACK, 1, P_LEVEL, 38) == ED_E_BUSY);
    assert(put(ED_SC_GLOBAL, 0, G_SWING, 31) == ED_E_BUSY);
    assert(song.g[G_SWING] == 33 && trk[1].p[P_LEVEL] == 39);
    ws.mode = WS_EDIT;
    assert(put(ED_SC_TRACK, 5, P_LEVEL, 18) == ED_E_BUSY);
    puts("Editor Split ownership, stopped batches, shared scheduling, retries and backpressure passed");
    return 0;
}

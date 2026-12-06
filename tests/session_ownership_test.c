/* SPDX-License-Identifier: GPL-3.0-only */
/* Exercise ownership on the actual session request and audio input paths. */
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
#include <assert.h>
#include "session_device.c"

static void grid_request(uint8_t query[13], int guest, uint8_t reply[16])
{
    int edit = query[0] == WS_EDIT_STEPS;
    if (guest) {
        ws_receive(query, edit ? 13 : 7);
        assert(device_take(reply) == 16);
    } else {
        ws_reply(&ws.peer[1], query, edit, reply);
    }
    assert(reply[0] == WS_STATE);
}

static void grid_grant(unsigned track, int guest, uint8_t query[13])
{
    uint8_t reply[16] = {0};
    query[0] = WS_READ;
    query[1] = (uint8_t)track;
    grid_request(query, guest, reply);
    assert(reply[11]);
    query[0] = WS_EDIT_STEPS;
    fml_wr32(query + 7, fml_rd32(reply + 7));
    query[11] = 1;
}

static void check_grid(unsigned track, int guest, int allowed)
{
    uint8_t query[13] = {0}, reply[16] = {0};
    int before = trk[track].step[0].on;
    grid_grant(track, guest, query);
    grid_request(query, guest, reply);
    assert(trk[track].step[0].on == (before ^ allowed));
    grid_request(query, guest, reply);
    assert(trk[track].step[0].on == (before ^ allowed));
}

static unsigned level_grant(unsigned track, int guest, int allowed)
{
    uint8_t query[16] = {WS_QUERY, track, WS_MIX, 0, 1}, reply[20] = {0};
    query[13] = WS_VALUE;
    assert(ws_serve(&ws.peer[guest ? 0 : 1], query, reply));
    assert(!!(reply[9] & WS_CAN_TURN) == allowed);
    return fml_rd32(reply + 5);
}

static void level_turn(unsigned track, int guest, unsigned grant, unsigned status)
{
    uint8_t query[16] = {WS_QUERY, track, WS_MIX, 0, 1}, reply[20] = {0};
    fml_wr32(query + 5, 1);
    fml_wr32(query + 9, grant);
    query[13] = WS_TURN;
    query[14] = query[15] = 0xff; /* one level step down */
    if (guest) {
        ws_menu_receive(query, sizeof query);
        assert(device_take(reply) == sizeof reply);
        assert(reply[0] == WS_RESULT);
    } else {
        assert(ws_serve(&ws.peer[1], query, reply));
    }
    assert(((reply[9] >> 4) & 7u) == status);
}

static void check_live_controls(void)
{
    unsigned guest_track = NTRK / 2;
    int before = trk[guest_track].p[P_LEVEL];
    song.playing = live.active = 1;
    live.heard = fm1_ms;
    assert(session_control(LIVE_KNOB, guest_track, P_LEVEL, before - 1, 0));
    assert(!live.count);

    level_turn(guest_track, 1, level_grant(guest_track, 1, 1), WS_OK);
    assert(live.count == 1 && live.note[0].track == guest_track && live.note[0].action == LIVE_KNOB);
    assert(trk[guest_track].p[P_LEVEL] == before);
    live_block(live.note[0].at, 0);
    assert(trk[guest_track].p[P_LEVEL] < before);
    live_reset(0);
    song.playing = 0;
}

static void key_state(unsigned key, int held)
{
    fm1_in.notes = held ? 1u << key : 0;
    keyboard_block();
}

static void check_live_keys(void)
{
    const unsigned other = NTRK / 2;
    uint32_t age = dvage;
    song.seq_mode = 0;
    key_state(KEY_TRK_KEY[other], 1);
    key_state(KEY_TRK_KEY[other], 0);
    assert(dvage == age);
    key_state(KEY_TRK_KEY[0], 1);
    key_state(KEY_TRK_KEY[0], 0);
    assert(dvage > age);

    step_t steps[NSTEP];
    memcpy(steps, trk[other].step, sizeof steps);
    age = dvage;
    trk[other].p[P_SRC] = 0;
    song.playing = 1;
    song.rec = 1u << other;
    key_state(KEY_TRK_KEY[other], 1);
    key_state(KEY_TRK_KEY[other], 0);
    song.seq_mode = 3;
    song.sel = other;
    key_state(KEY_TRK_KEY[other], 1);
    key_state(KEY_TRK_KEY[other], 0);
    assert(dvage == age && !kz.key);
    assert(!memcmp(steps, trk[other].step, sizeof steps));
    song.rec = song.playing = 0;
    song.sel = 0;
    key_state(KEY_TRK_KEY[0], 1);
    assert(kz.key);
    ws_layout = 2;
    key_state(KEY_TRK_KEY[0], 0);
    assert(!kz.key);

    perf_mask = PERF_PAGE;
    ws_layout = 1;
    key_state(KEY_TRK_KEY[other], 1);
    assert(!perf_kh);
    key_state(KEY_TRK_KEY[other], 0);
    key_state(KEY_TRK_KEY[0], 1);
    assert(perf_kh & PF_BIT(PF_T1));
    ws_layout = 2;
    key_state(KEY_TRK_KEY[0], 0);
    assert(!perf_kh);
    perf_mask = 0;
}

int main(void)
{
    device_init(0, NULL);
    ws_mode(WS_SHARE);
    const unsigned other = NTRK / 2;
    ws_layout = 0;
    check_grid(other, 0, 1);
    check_grid(0, 1, 1);
    uint8_t query[13] = {0}, reply[16] = {0};

    grid_grant(0, 1, query);
    ws_layout = 1;
    int was_on = trk[0].step[0].on;
    grid_request(query, 1, reply);
    assert(trk[0].step[0].on == was_on);
    ws_layout = 0;
    unsigned stale = level_grant(0, 1, 1);
    ws_layout = 1;
    int before = trk[0].p[P_LEVEL];
    level_turn(0, 1, stale, WS_REFUSED);
    level_turn(0, 1, level_grant(0, 1, 0), WS_REFUSED);
    level_turn(other, 0, level_grant(other, 0, 0), WS_REFUSED);
    assert(trk[0].p[P_LEVEL] == before);
    level_turn(0, 0, level_grant(0, 0, 1), WS_OK);
    assert(trk[0].p[P_LEVEL] < before);
    check_grid(0, 0, 1);
    check_grid(0, 1, 0);
    check_grid(other, 0, 0);
    check_grid(other, 1, 1);
    ws_layout = 2;
    check_grid(0, 0, 0);
    check_grid(0, 1, 1);
    check_grid(other, 0, 1);
    check_grid(other, 1, 0);

    ws_layout = 1;
    check_live_controls();
    check_live_keys();
    puts("Session ownership: both splits, stale grants, scheduled guest edits, keyboard recording and releases passed");
    return 0;
}

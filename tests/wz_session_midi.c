/* SPDX-License-Identifier: GPL-3.0-only */
/* Real MIDI ring, learned mapping, role switches and timed session queue. */
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
#include <assert.h>
#if WZ_WIFI_SESSION
#include "wifi/panel.c"
#else
#include "session_device.c"
#endif

static void receive(unsigned src, unsigned status, unsigned num, unsigned value)
{
    unsigned pkt = status >> 4 | status << 8 | num << 16 | value << 24;
    assert(midi_enqueue(pkt, src));
    midi_block();
}

static void session(unsigned layout)
{
    ws_layout = layout;
#if WZ_HANDOVER
    wh.mask = wh_group();
#endif
    live_reset(1);
    live.active = 1;
    live.heard = fm1_ms;
    midi_refused = 0;
}

static void check_split(unsigned layout)
{
    session(layout);
    unsigned owned = layout == 1 ? 0 : 4, peer = owned ^ 4;
    unsigned age = dvage;
    track_t *t = &trk[peer];
    t->p[P_SRC] = trk[owned].p[P_SRC] = 0;
    memset(t->step, 0, sizeof t->step);
    memset(trk[owned].step, 0, sizeof t->step);
    step_t clean[NSTEP] = {0};
    song.rec = (1u << peer) | (1u << owned);
    song.playing = 1;
    song.g[G_ROUTE] = RT_TRACK;
    receive(1, 0x90 | peer, 61, 100);
    assert(!live.count && midi_refused == MIDI_PEER && dvage == age);
    song.g[G_ROUTE] = RT_SEL;
    song.sel = peer;
    receive(2, 0x90 | drum_ch(), 63, 127);
    assert(!live.count && !memcmp(t->step, clean, sizeof clean));
    song.g[G_ROUTE] = RT_NOTE;
    for (unsigned i = 0; i < NTRK; i++) trk[i].p[P_NOTE] = 45;
    t->p[P_NOTE] = trk[owned].p[P_NOTE] = 55;
    receive(3, 0x90 | drum_ch(), 55, 127);
    assert(live.count == 1 && live.note[0].action == LIVE_HIT && live.note[0].track == owned);
    assert(!memcmp(t->step, clean, sizeof clean) && memcmp(trk[owned].step, clean, sizeof clean));
    receive(3, 0x80 | drum_ch(), 55, 0);
    assert(live.count == 2 && live.note[1].action == LIVE_RELEASE &&
           live.note[1].owner == live.note[0].owner);
    song.g[G_ROUTE] = RT_TRACK;
    receive(1, 0x90 | owned, 65, 120);
    assert(live.count == 3 && live.note[2].action == LIVE_PITCH && live.note[2].nt == 5);
    session(layout);
    ml_map[0] = (ml_ent_t){74, peer, P_LEVEL + 1, ML_CC};
    ml_map[1] = (ml_ent_t){75, owned, P_LEVEL + 1, ML_CC};
    int saved = t->p[P_LEVEL] = 55;
    mo.base_ok = 1u << peer;
    mo.base[peer][P_LEVEL] = 57;
    receive(2, 0xb0, 74, 0);
    assert(!live.count && midi_refused == MIDI_PEER && t->p[P_LEVEL] == saved &&
           mo.base[peer][P_LEVEL] == 57);
    mo.base_ok = 0;
    trk[owned].p[P_LEVEL] = 55;
    receive(1, 0xb0, 75, 0);
    assert(live.count == 1 && live.note[0].action == LIVE_KNOB &&
           live.note[0].track == owned && live.note[0].vel == P_LEVEL);
    assert(trk[owned].p[P_LEVEL] == 55);
    live_block(live.note[0].at, 0);
    assert(!live.count && trk[owned].p[P_LEVEL] == 0);
    receive(3, 0xb0, 75, 127);
    receive(3, 0xb0, 75, 0); /* returning to current value must undo the pending request */
    live_block(live.note[live.count - 1].at, 0);
    assert(!live.count && trk[owned].p[P_LEVEL] == 0);
    song.playing = 0;
    receive(2, 0xb0, 75, 127);
    assert(live.count == 1 && live.note[0].mirror && trk[owned].p[P_LEVEL] > 0);
    session(layout);
    song.playing = 1;
    live.count = LIVE_COUNT;
    live.pending = LIVE_WAIT;
    memcpy(trk[owned].step, clean, sizeof clean);
    int level = trk[owned].p[P_LEVEL];
    receive(1, 0x90 | owned, 66, 127);
    assert(midi_refused == MIDI_FULL && !memcmp(trk[owned].step, clean, sizeof clean));
    receive(1, 0xb0, 75, 0);
    assert(midi_refused == MIDI_FULL && trk[owned].p[P_LEVEL] == level);
    live_reset(0);
    song.playing = song.rec = 0;
}

static void check_assets(void)
{
    session(0);
    song.playing = 1;
    trk[0].p[P_MODEL] = DM_SMPL;
    trk[0].p[P_E4] = trk[0].p[P_LSET] = SMP_NSETS;
    trk[0].p[P_LLEVEL] = 0;
    assert(session_asset_ok(0, P_E4, 0) && session_asset_ok(0, P_LSET, 0));
    assert(session_asset_ok(0, P_E4, SMP_NSETS) && !session_asset_ok(0, P_E4, SMP_NSETS+1));
    assert(!session_asset_ok(0, P_LSET, SMP_NSETS+1) && !session_asset_ok(0, P_LLEVEL, 1));
    ml_map[6] = (ml_ent_t){79, 0, P_LLEVEL + 1, ML_CC};
    ml_map[7] = (ml_ent_t){80, 0, P_LSET + 1, ML_CC};
    ml_map[8] = (ml_ent_t){81, 0, P_E4 + 1, ML_CC};
    for (unsigned cc = 79; cc <= 81; ++cc) {
        midi_refused = 0;
        receive(1, 0xb0, cc, 127);
        assert(midi_refused == MIDI_ASSET && !live.count);
    }
    trk[0].p[P_LLEVEL] = 1;
    assert(session_asset_ok(0, P_LLEVEL, 80));
    receive(2, 0xb0, 81, 0);
    assert(live.count == 1 && live.note[0].owner == 0 && live.note[0].vel == P_E4);
    trk[0].p[P_MODEL] = DM_ACID;
    assert(session_asset_ok(0, P_E4, 50));
    assert(session_enqueue(LIVE_KNOB, 0, P_MODEL, 0, DM_SMPL) > 0);
    assert(!session_asset_ok(0, P_E4, 2) && session_asset_ok(0, P_E4, 0));
    song.playing = 0;
    assert(session_asset_ok(0, P_LSET, 2));
    transport_req = 1;
    assert(!session_asset_ok(0, P_LSET, 2));
    transport_req = 0;
}

int main(void)
{
    device_init(0, NULL);
    ws_mode(WS_SHARE);
    check_split(1);
    check_split(2);
    check_assets();
    session(0);
    song.playing = 1;
    receive(1, 0x97, 60, 99);
    assert(live.count == 1 && live.note[0].track == 7);
    ml_map[2] = (ml_ent_t){77, 0, ML_A_MAC, ML_CC};
    ml_map[3] = (ml_ent_t){33, 0, ML_A_FX + PF_T1, ML_NOTE};
    ml_map[4] = (ml_ent_t){34, 0, ML_A_PLAY, ML_NOTE};
    ml_map[5] = (ml_ent_t){78, 0, ML_A_REC, ML_CC};
    receive(1, 0xb0, 77, 127);
    assert(!perf_k[0] && midi_refused == MIDI_FX);
    receive(2, 0x90, 33, 96);
    assert(!perf_mh && midi_refused == MIDI_FX);
    receive(1, 0x90, 34, 100);
    assert(ml_qw != ml_qr);
    song.playing = 0;
    ws_mode(WS_EDIT);
    assert(ml_qw == ml_qr && !ml_down);
    int level = trk[0].p[P_LEVEL];
    step_t before[NSTEP];
    memcpy(before, trk[0].step, sizeof before);
    song.g[G_ROUTE] = RT_TRACK;
    song.rec = song.playing = 1;
    receive(1, 0x90, 72, 125);
    receive(2, 0xb0, 74, 0);
    receive(3, 0x90, 34, 110);
    receive(2, 0xb0, 78, 127);
    assert(midi_refused == MIDI_GUEST && ml_qw == ml_qr && !live.count);
    assert(trk[0].p[P_LEVEL] == level && !memcmp(before, trk[0].step, sizeof before));
    ui.msg_t = 0;
    ui_input();
    assert(!strcmp(ui.msg, "MIDI USE HOST"));
    assert(midi_enqueue(9u | 0x90u << 8 | 34u << 16 | 100u << 24, 1));
    ws_mode(WS_OFF);
    midi_block();
    assert(ml_qr == ml_qw && !midi_refused);
    /* Solo and Time Sync use the same local editing route. */
    for (unsigned i = 0; i < 2; i++) {
        song.g[G_CLOCK] = i ? CLK_LINK : 0;
        perf_k[0] = 0;
        receive(2, 0xb0, 77, 127);
        assert(perf_k[0] == 100);
        receive(1, 0x90, 34, 100);
        int32_t dt;
        assert(ml_drain(&dt) == 1);
        receive(1, 0x80, 34, 0);
        trk[0].p[P_LEVEL] = 63;
        receive(1, 0xb0, 74, 0);
        assert(!trk[0].p[P_LEVEL] && !midi_refused);
    }
    puts("Session MIDI ownership, armed notes, timed learned controls, guest and local routes passed.");
}

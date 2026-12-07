/* SPDX-License-Identifier: GPL-3.0-only */
#include "wz_live_device.c"
int state_set(unsigned t, unsigned value) { return session_enqueue(LIVE_KNOB, t, P_LEVEL, 0, value); }
int state_queued(void) { return live.count + live.pending; }
int state_ready(void) { return ws_handover_ready(); }
void state_disconnect(void) { device_link(0); ws_frame(); }
void state_join(void) { if (!ws.mode) bt_session_open(0); }

void state_banks(void)
{
    replica_test_sample_install(0, 92);
    track_t *t = &trk[4];
    drum_set_model(t, DM_SMPL);
    t->p[P_E4] = SMP_NSETS;
    assert(!preset_user_save(0, t));
    t->p[P_E4] = 0;
    t->p[P_LSET] = t->p[P_LLEVEL] = 0;
    trk[5].p[P_LSET] = SMP_NSETS;
    trk[5].p[P_LLEVEL] = 0;
}

unsigned state_mapped(void)
{
    return sample_map[0] < SMP_USER_SLOTS ? rp_sample_hash(sample_map[0]) : 0;
}

unsigned state_set_id(void) { return P_E4; }
unsigned state_user(void) { return PRE_NFACT; }
unsigned state_bank(void) { return motion_rest(4, P_E4); }
unsigned state_locks(void) { return mo.b.count; }
int state_local_bank(void)
{
    drum_set_model(&trk[0], DM_SMPL);
    motion_rebase(0);
    return session_control(LIVE_KNOB, 0, P_E4, SMP_NSETS, 0);
}
unsigned state_scope(void) { return live.scope; }
unsigned state_seq(void) { return bt_fml.l_seq; }
unsigned state_tempo(void) { return session_value(LIVE_GLOBAL, 0, G_BPM, song.g[G_BPM]); }
int state_turn(int delta) { return link_control(delta); }
int state_hit(void) { return session_enqueue(LIVE_HIT, 0, 64, 0, 0); }
int state_due(void) { return transport_req; }
int state_accepts_time(uint32_t at)
{
    int32_t ahead = (int32_t)(at - (bt_fml_heard + (uint32_t)bt_fml.off));
    return ahead >= -(int32_t)(FML_MS * 10) && ahead <= (int32_t)(FML_START_DELAY * 2);
}
int state_offer(void) { return ws_handover_start(4); }
int state_answer(void) { return ws_handover_answer(1); }
unsigned state_phase(void) { return wh.phase; }
unsigned state_mask(void) { return wh.mask; }
unsigned state_rev(void) { return wh.rev; }
int state_wait(void) { return (int32_t)(wh.at - fm1_ticks()) / (int32_t)FML_MS; }
int state_set_local(unsigned track, unsigned value)
{
    return !remote_track_set(track, P_LEVEL, value);
}
int state_queue_variation(void) { return cue_var(3); }
unsigned state_variation(void) { return var_cur; }
unsigned state_cue_ready(void) { return !!replica.cue_armed; }

unsigned state_age(void) { return dvage; }
int state_capture(void) { return session_enqueue(LIVE_KNOB, 2, P_PAN, 1, 41); }
int state_pan(void) { return trk[2].p[P_PAN]; }

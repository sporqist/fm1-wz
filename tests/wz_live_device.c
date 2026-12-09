/* SPDX-License-Identifier: GPL-3.0-only */
#include "wz_bulk_device.c"

int live_level(unsigned track)
{
    return session_pending(LIVE_KNOB, track, P_LEVEL, trk[track].p[P_LEVEL]);
}

#if WZ_WIFI_SESSION
int live_turns(void)                          /* the guest's edits not yet settled (bt_edit.c) */
{
    unsigned n = 0;
    for (unsigned i = 0; i < WE_N; ++i) n += we.g.e[i].state != WE_FREE;
    return (int)n;
}
#else
int live_turns(void) { return 0; }
#endif
int live_gate(unsigned track, unsigned step)
{
    return session_steps_on ? session_steps[track][step].on : seq_played(&trk[track], &trk[track].step[step])->on;   /* (what plays) */
}
int live_rejected(void) { return ws.rejected; }
#if WZ_WIFI_SESSION
void live_desk(int guest)
{
    wz_open(MI_MIXER);
    wz_name_save(guest ? "LUNA" : "ORBIT");
    wz_personal_frame();
}
int live_named(int guest)
{
    wz_personal_frame();
    return str_eq(wz_player_name(1), guest ? "ORBIT" : "LUNA");
}
#endif

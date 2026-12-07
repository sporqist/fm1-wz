/* SPDX-License-Identifier: GPL-3.0-only */
#include "wz_bulk_device.c"

int live_level(unsigned track)
{
    return session_pending(LIVE_KNOB, track, P_LEVEL, trk[track].p[P_LEVEL]);
}

int live_turns(void) { return ws_knobs.count; }
int live_fresh_grid(void) { return ws.valid && fm1_ms - ws.heard < 4u; }
int live_gate(unsigned track, unsigned step)
{
    return session_steps_on ? session_steps[track][step].on : trk[track].step[step].on;
}
int live_rejected(void) { return ws.rejected; }

void live_revoke(void)
{
    ++ws.peer[0].grant;
}

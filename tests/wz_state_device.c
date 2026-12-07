/* SPDX-License-Identifier: GPL-3.0-only */
#include "wz_live_device.c"
int state_set(unsigned t, unsigned value) { return session_enqueue(LIVE_KNOB, t, P_LEVEL, 0, value); }
int state_queued(void) { return live.count + live.pending; }
int state_ready(void) { return ws_handover_ready(); }
void state_disconnect(void) { device_link(0); ws_frame(); }
void state_join(void) { if (!ws.mode) bt_session_open(0); }

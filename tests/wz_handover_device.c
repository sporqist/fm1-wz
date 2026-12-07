/* SPDX-License-Identifier: GPL-3.0-only */
#if WZ_WIFI_SESSION
#include "wifi/panel.c"
#else
#include "session_device.c"
#endif

int wh_start(unsigned track) { return ws_handover_start(track); }
int wh_answer(int accept) { return ws_handover_answer(accept); }
int wh_ready(void) { return ws_handover_ready(); }
int wh_state(void) { return wh.phase; }
int wh_track(void) { return wh.track; }
int wh_revision(void) { return wh.rev; }
int wh_mask(void) { return wh.mask; }
int wh_owner(unsigned t) { return ws_owned(t, 0); }
int wh_other(void) { return ws_partner_track(); }
int wh_param(void) { return ws_partner_param(); }
int wh_knobs(void) { return ws_knobs.count; }
int wh_first(void) { return ws_first_track(); }
int wh_turn(int start, int by) { return ws_track_turn(start, by); }
void wh_note(int track, int param) { ws_presence_note(track, param); }
void wh_local(int track) { track_select(track); }
void wh_leave(void) { ws_mode(WS_OFF); }
void wh_open(void) { bt_session_open(0); }
void wh_peer(unsigned n) { bs_fml_peer[0]=(uint8_t)n; }

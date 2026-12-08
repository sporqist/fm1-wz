/* SPDX-License-Identifier: GPL-3.0-only */
/* tests/wz_session_modes.py: a Wi-Fi edition core (tests/wz_bulk_device.c) with the hooks a restart and the session
 * modes need: the radio's partner address, the hardware boot (AUTOSTART), the saved session, the rejoin wait and the
 * follower's own transport in SOLO. */
#include "wz_bulk_device.c"
#if WZ_WIFI_SESSION

void modes_peer(const uint8_t id[7]) { memcpy(bs_fml_peer, id, 7); }
/* power-on as on the target: Bluetooth off until AUTOSTART (bt_autostart, 5 s on), the panel on its main screen */
void modes_cold_boot(void)
{
    btp.on = 0;
    bt_boot_clean = 1;
    bt_auto_done = 0;
    ui.menu = 0;
    wz_route = 0;
}
void modes_autostart(void)
{
    if (fm1_ms < 5000u) fm1_ms = 5000u;   /* (AUTOSTART: 5 s after power-on) */
    bt_autostart();
}
unsigned modes_saved(void) { return bt_st.r.rsv[0] | bt_st.r.rsv[1] << 8; }
void modes_commit(void) { bt_st_poll(); }
void modes_radio_on(void) { bt_page_on(); }   /* BLUETOOTH ON by hand */
int modes_resume_pending(void) { return ss_resume_pending(); }
int modes_resume_keep(void) { return ss_resume_choice(0); }
int modes_radio(void) { return btp.on; }
int modes_rejoin(void) { return bt_rejoin; }
int modes_solo(void) { return bt_fml.solo; }
int modes_lead(void) { return bt_fml.l_playing; }
/* the transport as heard: the sequencer running and the output not held quiet (remote_panel.c play=) */
int modes_heard(void) { return song.playing && !session_quiet; }
unsigned modes_beats(void) { return bt_fml.beats; }
int modes_clock(void) { return song.g[G_CLOCK]; }
void modes_time_sync(int on)
{
    bt_st.r.set = (uint8_t)((bt_st.r.set & ~BT_TIME_ONLY) | (on ? BT_TIME_ONLY : 0));
    bt_st_save();
}
int modes_time_only(void) { return bt_time_only(); }
#endif
#if WZ_WIFI_SESSION
void modes_debug(char *o)
{
    sprintf(o, "on=%d clock=%d role_now=%d live=%d safe=%d restoring=%d confirm=%d resume=%d rsv=%d/%d pref.left=%d manual=%d pair=%d offer=%d busy0=%d auto=%d menu=%d",
            btp.on, song.g[G_CLOCK], ble_ui_role_now(), ws_live(), safe_start, UI_RESTORING(), ui.confirm, ss_resume_pending(),
            bt_st.r.rsv[0], bt_st.r.rsv[1], wz_pref.left, wz_pref.manual, pair_active, bt_offer, bt_session_busy(0), bt_auto_done, ui.menu);
}
#endif

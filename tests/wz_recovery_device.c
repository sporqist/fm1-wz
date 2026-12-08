/* SPDX-License-Identifier: GPL-3.0-only */
#include "wz_handover_device.c"

int resume_pending(void) { return ss_resume_pending(); }
unsigned resume_track(void) { return ss_resume_track(); }
unsigned resume_slot(void) { return ss_resume_slot(); }
unsigned resume_var(void) { return ss_resume_variation(); }
int resume_choice(int recover) { return ss_resume_choice(recover); }
int resume_panel_choice(int recover)
{
    ui.menu = 0;
    ui_input();
    ui_draw();
    if (ui.menu != 3 || wz_route != WZ_RESUME || !ss_resume_pending()) return 0;
    device_button(B_PLAY);
    if (song.playing || !ss_resume_pending()) return 0;
    if (!recover) device_turn(EN_SELECT, 1);
    device_button(B_OCTUP);
    return !ss_resume_pending() && !ui.menu && !song.playing;
}
int resume_unsafe(void) { return ui.unsafe; }
int resume_glow(void) { return ui.glow_ms != 0; }
void resume_glow_clear(void) { ui.glow_ms = 0; }
void resume_tick(unsigned ms) { fm1_ms += ms; ss_recovery_tick(); }
void resume_select(unsigned t) { song.sel = (uint8_t)t; }
int resume_current(void) { return var_cur; }
int resume_dirty(void) { return proj_dirty | var_dirty; }
void resume_play(int on) { song.playing = on; }
void resume_solo_boot(void) { wz_pref.manual = 1; bt_st_save(); bt_st_poll(); }
void resume_guest(int on) { bt_st.r.rsv[0] = on ? 2 : 1; bt_st.r.rsv[1] = BT_SESSION_REMEMBERED; }
int resume_sector(unsigned i)
{
    sr_head_t h;
    return sr_current(&h) ? h.sector[i] : -1;
}
void resume_corrupt(unsigned i)
{
    sr_head_t h;
    if (sr_current(&h)) hflash[sr_base(i, h.sector[i]) + (i == SR_PROJECT ? 0u : ST_PAYLOAD_OFF)] ^= 1;
}
void resume_remember(void) { bt_st_poll(); }
int resume_erase_count(void)
{
    int count = 0;
    if (host_nflog > HOST_NFLOG) return -1;
    for (unsigned i = 0; i < host_nflog; ++i) count += host_flog[i].erase;
    return count;
}

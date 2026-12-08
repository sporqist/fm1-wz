/* SPDX-License-Identifier: GPL-3.0-only */
static unsigned random_sample;
#define WZ_PAIR_RANDOM() (++random_sample * 37u)
#include "../session_device.c"

void panel_restore(void) { btp.on = 0; bt_page_on(); }
void panel_commit(void) { core_wifi_paired(); bt_st_poll(); }

/* Guided pairing probes (tests/wifi/guided.py). Choices go through wz_input (device_session_choose, session_device.c). */
int device_route(void) { return ui.menu == 3 ? wz_route : -1; }
int device_guided(void) { return pair_guided; }
int device_guide_fail(void) { return guide.fail; }
int device_radio_want(void) { return btp.on && bs.want; }
void device_service(void) { bt_service(); }
void device_draw(void) { ui_draw(); }
void device_nickname(unsigned n) { wz_pref.name = (uint8_t)n; }
int device_speaker(void) { return speaker_mode(); }
void device_set_speaker(int mode) { speaker_set_mode(mode); }
int device_menu(void) { return ui.menu; }
/* Both players approved: the radio handed over the bond (pair.py). */
void device_session_approved(const uint8_t code[8])
{
    guide_stop();
    memcpy(pair_code, code, 8);
    pair_guided = 2;
    guide.at = fm1_ms;
}
int device_session_bond(uint8_t out[8])
{
    memcpy(out, wifi_bond.code, 8);
    return !!memcmp(wifi_bond.code, (uint8_t[8]){0}, 8);
}
/* 0 title, 1 status, 2 and 3 the first rows, 4 the footer, 5 the highlighted row. */
const char *device_guide_text(unsigned which)
{
    const char *title = "", *status = "", *hint = "", *rows[14] = {0}, *values[14] = {0};
    unsigned sel;
    if (!pair_guided) return "";
    guide_draw(&title, &status, rows, values, &hint, &sel);
    const char *out[] = {title, status, rows[0], rows[1], hint, sel < 14 ? rows[sel] : ""};
    return which < 6 && out[which] ? out[which] : "";
}

#ifdef WZ_LAYER_BENCH
#include <time.h>
/* Reset outside the timed interval. -1 = idle, 0 = K808, 1..3 = new patches. */
void layer_bench_hit(int patch)
{
    host_init_live();
    if (patch < 0) return;
    unsigned first = preset_first_of(patch ? DM_LAYER : DM_K808);
    if (preset_load(&trk[0], first + (patch ? patch - 1 : 0)) < 0) abort();
    drum_hit(&trk[0], 110);
}

double layer_bench_render(int32_t *pcm)
{
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (unsigned i = 0; i < 256; i += CTL) mix_block(pcm + 2*i, CTL);
    clock_gettime(CLOCK_MONOTONIC, &end);
    return (end.tv_sec-start.tv_sec)*1e6 + (end.tv_nsec-start.tv_nsec)/1e3;
}
#endif

/* Page shots (tools/wz_lists_shots.py): put the panel on a page without driving the radio. */
static wz_sas_view_t shot_view;
static void shot_sas_view(wz_sas_view_t *v) { *v = shot_view; }
static unsigned shot_sas_hosts(unsigned i, uint8_t id[6], char name[17])
{
    static const char *const names[] = {"LUNA", "ORBIT", "NOVA"};
    if (i < 3) { memset(id, 0x10 + i, 6); strcpy(name, names[i]); }
    return 3;
}
void device_shot_open(unsigned item) { wz_open(item); }
void device_shot_route(unsigned route, unsigned sel) { ui.menu = 3; calibration.active = route == WZ_ALIGN; wz_go(route, sel); }
void device_shot_guide(unsigned state, unsigned code, unsigned fail, unsigned guest)
{
    memset(&shot_view, 0, sizeof shot_view);
    shot_view.state = (uint8_t)state;
    shot_view.code = code;
    sas_radio.view = shot_sas_view;
    sas_radio.hosts = shot_sas_hosts;
    song.g[G_CLOCK] = guest ? CLK_LINK : 0;
    device_link(0);
    pair_guided = 1;
    memset(&guide, 0, sizeof guide);
    guide.fail = (uint8_t)fail;
    guide.v = shot_view;
    ui.menu = 3;
    wz_go(WZ_CODE, 0);
}
void device_shot_phones(unsigned page) { wz_open(MI_BT); ph.error = "HEADSET NOT FOUND"; ph_page(page); }
void device_shot_menu(unsigned sel) { ui.menu = 1; ui.menu_sel = sel; ui.force = 1; }
void device_shot_btpage(void) { wz_close(); ui.menu = 3; btp.sel = 0; ui.force = 1; }
/* Relink probes (tests/wifi/relink.py): the saved session role and request (bt_st rsv[0], rsv[1]), the clock role,
 * JOIN AT BOOT and LEAVE, whether a session is active, and the hardware boot (bt_autostart at 5 s after power-on). */
unsigned device_saved_role(void) { return bt_st.r.rsv[0] | bt_st.r.rsv[1] << 8; }
int device_clock(void) { return song.g[G_CLOCK]; }
void device_join_at_boot(int on) { wz_pref.manual = !on; bt_st_save(); bt_st_poll(); }
int device_left(void) { return wz_pref.left; }
int device_pair_active(void) { return pair_active; }
int device_ws_mode(void) { return ws.mode; }
int device_replica_ready(void) { return replica.ready; }
void device_cold_boot(void) { btp.on = 0; bt_boot_clean = 1; bt_auto_done = 0; ui.menu = 0; wz_route = 0; }
void device_autostart(void) { bt_autostart(); }
int device_radio_claim(void) { return (bs_role == 1) | bs_link_firm << 1; }
void device_link_role(int role) { bs_link_role = role; }
void device_set_saved_role(unsigned role) { bt_st.r.rsv[0] = (uint8_t)role; bt_st_save(); bt_st_poll(); }
void device_fml_peer(const uint8_t id[7]) { memcpy(bs_fml_peer, id, 7); }
void device_leave(void) { wz_quit(0); }
unsigned device_session_debug(void)
{
    return (unsigned)ws_live() | (unsigned)ss_resume_pending() << 1 | (unsigned)bt_offer << 2 | (unsigned)bt_join_wait << 5 |
           (unsigned)UI_RESTORING() << 8 | (unsigned)ui.confirm << 9 | (unsigned)fml_linked(&bt_fml, fm1_ticks()) << 10 |
           (unsigned)bt_fml.role << 11 | (unsigned)ble_ui_role_now() << 14 | (unsigned)ble_fml_ready() << 15 | (unsigned)ui.menu << 16;
}

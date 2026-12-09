/* SPDX-License-Identifier: GPL-3.0-only */
/* One complete panel, project, RAM and flash image. The test loads a separate
 * copy for each player, and connects them only at the FM-Link packet boundary. */
#define FELUCCA_FLASH 1
#define ARP_TRACE 1                    /* (seq.c: the arps' steps logged) */
#include <stdint.h>
static uint8_t hflash[0x100000];
#define SMP_USER_XIP(k) ((const uint8_t *)hflash + 0xA0000u + (k) * 0x14000u)
#define VAR_XIP(off) ((const void *)(hflash + (off)))
#include "ui_host.h"
#define BLE_FML_SEND_OWN 1
#include "ble_ui_stub.h"
int ble_midi_send(const uint8_t *m, uint32_t n)
{
    (void)m;
    (void)n;
    return 0;
}
uint32_t ble_midi_room(void) { return 0; }
/* The radio's transmit queue: one frame by default (the test takes it each pass). device_txq(n) gives it n frames,
 * as the Wi-Fi edition's ring (wz_wifi.c TXQ - 1 = 3); a test that stops taking frames then models an air that
 * stays busy, and every send beyond the queue is refused, as on hardware. */
enum { OUT_MAX = 4 };
static unsigned out_head, out_count, out_cap = 1;
#if WZ_WIFI_SESSION
static uint8_t outgoing[OUT_MAX][200];
#else
static uint8_t outgoing[OUT_MAX][20];
#endif
static uint8_t out_len[OUT_MAX];
void device_txq(unsigned n) { out_cap = n < 1 ? 1 : n > OUT_MAX ? OUT_MAX : n; }
/* A radio whose transmit queue is full refuses the send (wz_wifi.c tx_full; hardware: tens of thousands of
 * refusals during a project transfer). device_refuse(n): refuse about n sends in 100 more, by a fixed sequence. */
static unsigned refuse_pct, refuse_seed = 1, refused;
void device_refuse(unsigned pct) { refuse_pct = pct; }
unsigned device_refused(void) { return refused; }
static int out_put(const uint8_t *a, unsigned an, const uint8_t *b, unsigned bn)
{
    if (an + bn > sizeof outgoing[0]) return 0;
    if (out_count >= out_cap) {
        ++refused;
        return 0;
    }
    if (refuse_pct) {
        refuse_seed = refuse_seed * 1103515245u + 12345u;
        if ((refuse_seed >> 16) % 100u < refuse_pct) {
            ++refused;
            return 0;
        }
    }
    unsigned at = (out_head + out_count++) % OUT_MAX;
    memcpy(outgoing[at], a, an);
    if (bn) memcpy(outgoing[at] + an, b, bn);
    out_len[at] = (uint8_t)(an + bn);
    return 1;
}
#if WZ_WIFI_SESSION
int wz_wifi_file_send(const uint8_t header[8], const uint8_t *data, unsigned size)
{
    return size && size <= 192 && out_put(header, 8, data, size);
}
#endif
int ble_fml_send(const uint8_t *p, uint32_t n)
{
    return out_put(p, n, 0, 0);
}
#include "../firmware/src/bt_set.c"
#include "../firmware/src/smc.c"
#include "../firmware/src/bt_midi.c"
#include "../firmware/src/bt_fml.c"
#include "../firmware/src/bt_devs.c"
#include "../firmware/src/bt_page.c"
#if WZ_WIFI_SESSION
/* Guided pairing calls the radio. tests/wifi/guided.py points these at a
 * simulated radio endpoint. Otherwise the radio finds nobody. */
static struct {
    void (*open)(const char *); void (*close)(void); unsigned (*hosts)(unsigned, uint8_t *, char *);
    int (*pick)(const uint8_t *); void (*decide)(int); void (*view)(wz_sas_view_t *); int (*bond)(uint8_t *);
} sas_radio;
void device_sas_radio(void *const *ops) { memcpy(&sas_radio, ops, sizeof sas_radio); }
void wz_sas_open(const char *name) { if (sas_radio.open) sas_radio.open(name); }
void wz_sas_close(void) { if (sas_radio.close) sas_radio.close(); }
unsigned wz_sas_hosts(unsigned i, uint8_t id[6], char name[17])
{
    return sas_radio.hosts ? sas_radio.hosts(i, id, name) : 0;
}
int wz_sas_pick(const uint8_t id[6]) { return sas_radio.pick && sas_radio.pick(id); }
void wz_sas_decide(int approve) { if (sas_radio.decide) sas_radio.decide(approve); }
void wz_sas_view(wz_sas_view_t *v)
{
    memset(v, 0, sizeof *v);
    if (sas_radio.view) sas_radio.view(v);
}
int wz_sas_bond(uint8_t code[8]) { return sas_radio.bond && sas_radio.bond(code); }
#endif
#if FELUCCA_HEADPHONE_AUDIO
/* The radio commands themselves run in headphone_radio_test. These panel
 * instances substitute only the air links. Persist keys via real NOR code. */
static unsigned test_media;
unsigned headphone_radio_has_media(void) { return test_media; }
void headphone_radio_stop(void) {}
void headphone_radio_enable(void) {}
void headphone_radio_select(int dir, int press) { (void)dir; (void)press; }
const char *headphone_radio_label(void) { return "SCAN"; }
static int volume_turns;
int device_volume_turns(void) { return volume_turns; }
int headphone_radio_volume(int direction) { volume_turns += direction; return 32; }
#if WZ_WIFI_SESSION && !defined(WZ_PHONES_TEST)
hp_status_t hp_status(void) { return (hp_status_t){HP_OFFLINE}; }
unsigned hp_hint(void) { return HP_HINT_NONE; }
const hp_device_t *hp_device(unsigned i) { (void)i; return 0; }
int hp_request(unsigned op, unsigned i) { (void)op; (void)i; return 0; }
int hp_forget(const uint8_t addr[6]) { (void)addr; return 0; }
int headphone_radio_reconnect(void) { return 0; }
#endif
int device_bond(unsigned slot, uint8_t bytes[32], int write)
{
    int n = bt_headphone_db(slot, bytes, 32, write);
    bt_st_poll();
    return n;
}
#endif

int device_radio_role(void) { return bs_role; }
void ble_service(void) {}  /* Test air events are injected before each service pass. */

void device_link(int up)
{
    conn_up = up;
    bt_fml.seen = up;
    bt_fml.seen_at = fm1_ticks();
    if (!up)
        out_count = 0;
}
void device_init(int follower, const uint8_t *saved)
{
    if (saved)
        memcpy(hflash, saved, sizeof hflash);
    else
        memset(hflash, 0xff, sizeof hflash);
    ui_host_init();
    persist_boot();
#if FELUCCA_HEADPHONE_AUDIO
    bt_st_load(); /* audio_init loads the unit's local route before DMA. */
#endif
    project_boot();
#if FELUCCA_HEADPHONE_AUDIO
    ss_recovery_boot();
#endif
    fm1_ms = 1000;
    song.g[G_CLOCK] = follower ? CLK_LINK : 0;
    device_link(1);
    ui.menu = 3;
    btp.sel = BTR_HOME;
    btp.on = 1;
}
void device_tick(unsigned ms)
{
    fm1_ms += ms;
    render_mix(0, 0, FS * ms / 1000u);
    cue_poll();
    if (conn_up)
        bt_fml.seen_at = fm1_ticks();
    ws_frame();
}
#if WZ_WIFI_SESSION
/* The Wi-Fi edition's session rows are SESSION's (wz_panel.c). The row the radio page's SESSION row was is SHARING;
 * HOST, JOIN and the others are chosen by action through wz_input. */
void device_button(unsigned b);
void device_open_session(void) { wz_open(MI_SESSION); }
int device_session_choose(unsigned action)
{
    uint8_t rows[14];
    unsigned n = wz_actions_for(rows);
    for (unsigned i = 0; i < n; ++i)
        if (rows[i] == action) {
            wz_sel = (uint8_t)i;
            device_button(B_OCTUP);
            return 1;
        }
    return 0;
}
void device_open_session_row(void)
{
    uint8_t rows[14];
    unsigned n = wz_actions_for(rows);
    wz_open(MI_SESSION);
    wz_sel = 0;
    for (unsigned i = 0; i < n; ++i)
        if (rows[i] == WA_SHARE) wz_sel = (uint8_t)i;
}
#else
void device_open_session_row(void)
{
    bt_page_open();
    btp.sel = BTR_SESSION;
}
#endif
int device_take(uint8_t *out)
{
    if (!out_count) return 0;
    unsigned n = out_len[out_head];
    memcpy(out, outgoing[out_head], n);
    out_head = (out_head + 1u) % OUT_MAX;
    --out_count;
    return n;
}
void device_rx(const uint8_t *p, unsigned n) { bt_fml_rx(p, n, fm1_ticks()); }
void device_button_state(unsigned b, int down)
{
    if (down)
        press(b);
    else
        release_all();
    ui_input();
}
void device_button(unsigned b)
{
    device_button_state(b, 1);
    device_button_state(b, 0);
}
void device_panel(void) { ui_input(); }
void device_turn(unsigned role, int steps)
{
    turn(role, steps);
    ui_input();
}
void device_step(unsigned i)
{
    keys(1u << STEP_KEY[i]);
    ui_input();
    keys(0);
    ui_input();
}
void device_flash(uint8_t *out) { memcpy(out, hflash, sizeof hflash); }
void device_colour(void)
{
    settings.palette = THEME_TAG | THEME_NEON;
    theme_set(settings.palette);
    ui.force = 1;
}
void device_screen(const char *path)
{
    ui_draw();
    shot(path);
}
void device_framebuffer(uint16_t *out)
{
    ui_draw();
    memcpy(out, fb, sizeof fb);
}
int pixel(int x, int y) { return fb[y * 240 + x]; }
int session_draw_pixels(void)
{
    static uint16_t incremental[240 * 240];
    host_blit_px = 0;
    ui_draw();
    unsigned pixels = host_blit_px;
    memcpy(incremental, fb, sizeof fb);
    ui.force = 1;
    ui_draw();
    return memcmp(incremental, fb, sizeof fb) ? -1 : (int)pixels;
}
int device_tracks_gate_pixel(unsigned track, unsigned step)
{
    ui_draw();
    return pixel(MX_CELL_X(step) + 2, MX_ROW_Y(track) + 5) == track_ink(track);
}
/* The leader's local player and state probes. */
void local_modal(int on) { ui.confirm = on; }
void local_knob(unsigned track, int value) { remote_track_set(track, P_E1, value); }
int knob(unsigned track) { return trk[track].p[P_E1]; }
int gate(unsigned track, unsigned step) { return trk[track].step[step].on; }
int accent(unsigned track, unsigned step) { return trk[track].step[step].acc; }
int distortion(unsigned track) { return trk[track].p[P_DIST]; }
int lock_value(unsigned track, unsigned step)
{
    int16_t v = 0;
    return lock_get(track, step, P_E1, &v) ? v : -999;
}
int section(void) { return ws.menu.cursor.section; }
int field(void) { return ws.menu.cursor.field; }
int guest_track(void) { return ws.menu.cursor.track; }
unsigned device_ink(void) { return C_INK; }
int ready(void) { return ws.menu.labelled && ws.menu.valued; }
int status(void) { return ws.menu.status; }
int permissions(void) { return ws.menu.flags; }
int armed(void) { return ws.menu.confirmed != 0; }
int device_save_done(void) { return ws.menu.done; }
int device_save_slot(void) { return ws.menu.cursor.target; }
int mode(void) { return ws.mode; }
int panel_menu(void) { return ui.menu; }
#if WZ_WIFI_SESSION
unsigned device_menu_rows(void)
{
    uint8_t rows[14];
    return ui.menu == 3u && wz_route == WZ_SESSION ? wz_actions_for(rows) : bt_page_rows();
}
#else
unsigned device_menu_rows(void) { return bt_page_rows(); }
#endif
const char *device_menu_row(void)
{
    if (ui.menu == 1u && ui.menu_sel < MI_COUNT)
        return MI_NAME[ui.menu_sel];
#if WZ_WIFI_SESSION
    if (ui.menu == 3u && wz_route == WZ_SESSION) {
        uint8_t rows[14];
        unsigned n = wz_actions_for(rows);
        return wz_sel < n ? wz_actions[rows[wz_sel]] : "";
    }
    if (ui.menu == 3u && !wz_route && btp.sel < BT_SET_ROWS)
        return BT_NAME[btp.sel];
#else
    if (ui.menu == 3u && btp.sel < BT_SET_ROWS)
        return BT_NAME[btp.sel];
#endif
    return "";
}
const char *device_native_page(void) { return ui.home ? "HOME" : cur_page()->title; }
int page(void) { return ui.page; }
int track(void) { return song.sel; }
int slot(void) { return proj_loaded(); }
int variation(void) { return var_cur; }
int rows(void) { return chain.cfg.count; }
int repeats(unsigned row) { return chain.cfg.row[row].repeat; }
int preset(unsigned track) { return trk[track].pre; }
int first_user(void) { return PRE_NFACT; }
int lock_field(void) { return P_E1; }
int flash_ops(void) { return host_nflog; }
void fail_flash(void) { host_fail_at = 0; }
void cut_flash_after(unsigned calls) { host_fail_at = (int)calls; }
void allow_flash(void) { host_fail_at = -1; }
int tempo(void) { return song.g[G_BPM]; }
#if FELUCCA_HEADPHONE_AUDIO
int peer_turn(void) { return tempo_delta(&tempo_peer); }
#endif
int grids_x(void) { return song.g[G_GX]; }
int lfo_depth(unsigned k) { return trk[k].p[P_LFO1 + LF_DEPTH]; }
int pattern_length(unsigned k) { return trk[k].p[P_SLEN]; }
int mixer_level(unsigned k) { return trk[k].p[P_LEVEL]; }
int mixer_pan(unsigned k) { return trk[k].p[P_PAN]; }
void audio_block(void) { render_mix(0, 0, CTL); }
int playing(void) { return song.playing; }
const char *detail(void) { return ui.msg; }
const char *guest_label(void) { return ws.menu.label; }
const char *guest_value(void) { return ws.menu.value; }

#if FELUCCA_HEADPHONE_AUDIO
void device_enable_radio(void) { btp.on = 0; bt_page_on(); }
int device_time_only(void) { return bt_time_only(); }
void device_set_tempo(int bpm) { song.g[G_BPM] = bpm; }
int device_split_base(void) { return ws_split_base(); }
int device_link_icon(void) { return bt_head_icon(); }
int device_layout(void) { return ws_host_layout(); }
/* the host's LAYOUT choice as the BLUETOOTH page stores it (bits 4..5: layout + 1) */
void device_set_layout(unsigned n)
{
    bt_st.r.set = (uint8_t)((bt_st.r.set & ~48u) | ((n + 1u) << 4));
    bt_st_save();
    if (ws.mode == WS_SHARE) {
        ws_split_reset();
        bt_fml.announce = 1;
    }
}
unsigned device_delay(void) { return output_delay(); }
unsigned device_click(void) { return !!CAL_CLICK; }
void device_media(unsigned active) { test_media = active; }
void device_hello(void)
{
    bt_fml.next_hello = fm1_ticks();
    bt_fml_frame();
    bt_st_poll();
}
int device_speaker_mode(void) { return speaker_mode(); }
int device_radio_on(void) { return btp.on; }
int device_save_digital_only(void) { return speaker_save_digital_only(); }
int device_joins(void) { return song.g[G_CLOCK] == CLK_LINK; }
int device_model(unsigned k) { return trk[k].p[P_MODEL]; }

unsigned device_track_hash(unsigned k)
{
    rp_track_t track = {0};
    rp_read_track(k, &track);
    return proj_hash(&track, sizeof track);
}

int device_load_slot_a(const uint8_t *record, unsigned n, const uint8_t *locks, unsigned m)
{
    if (n != sizeof(project_t) || m != sizeof(lk_bank_t) ||
        st_save(OBJ_PROJECT0, record, n) || st_save(OBJ_LOCKS0, locks, m))
        return 0;
    proj_fetch(0);
    return proj_load(0, 1);
}
void replica_test_service(unsigned elapsed)
{
    fm1_ms += elapsed;
    bt_fml.seen_at = fm1_ticks();
    ws_frame();
}
unsigned replica_test_ready(void) { return replica.ready; }
unsigned replica_test_blocked(void) { return replica.blocked; }
void replica_test_patch(int seed)
{
    for (unsigned k = 0; k < NTRK; ++k) {
        drum_set_model(&trk[k], k ? DM_TOM : DM_K909);
        trk[k].p[P_PAN] = (int16_t)(k % 2 ? 40 : -40);
        trk[k].p[P_LEVEL] = 62;
        trk[k].p[P_E1] = (int16_t)(seed + (int)k);
        for (unsigned i = 0; i < 16; ++i) {
            trk[k].step[i].on = (i % 7) == (k % 7);
            trk[k].step[i].nt = k - 4;
            trk[k].step[i].cond = k ? 11 : 0;
        }
    }
}

/* A persisted project with an unmistakable base pattern, a lock, and a
 * different pattern in the fourth variation. Set up through normal stores. */
int device_shared_save_fixture(unsigned slot, int seed)
{
    replica_test_patch(seed);
    trk[0].step[2] = (step_t){.on = 1, .acc = 1, .nt = 3, .micro = -2};
    lock_set(0, 2, P_E1, seed + 9);
    project_save_go(slot);
    if (strcmp(ui.msg, "SAVED"))
        return 0;

    step_t variation_steps[NSTEP];
    memcpy(variation_steps, trk[0].step, sizeof variation_steps);
    variation_steps[2].on = 0;
    variation_steps[5] = (step_t){.on = 1, .acc = 1, .nt = -5, .micro = 3};
    const step_t *steps[NTRK];
    int16_t timing[NTRK][4];
    for (unsigned k = 0; k < NTRK; k++) {
        steps[k] = k ? trk[k].step : variation_steps;
        for (unsigned j = 0; j < 4u; j++)
            timing[k][j] = trk[k].p[CHAIN_TIMING[j]];
    }
    if (var_put(&var_buf[var_play], 3, steps, timing) < 0)
        return 0;
    project_save_go(slot);
    return !strcmp(ui.msg, "SAVED");
}

unsigned device_saved_object_crc(unsigned slot, unsigned kind)
{
    static const unsigned objects[] = {OBJ_PROJECT0, OBJ_LOCKS0, OBJ_VAR0};
    uint8_t bytes[4096];
    if (slot >= 4u || kind >= sizeof objects / sizeof objects[0])
        return 0;
    int n = st_load(objects[kind] + slot, bytes, sizeof bytes);
    return n > 0 ? st_crc32(bytes, (unsigned)n) : 0;
}

int device_load_saved_slot(unsigned slot)
{
    return slot < 4u && proj_fetch(slot) >= 0 && proj_load(slot, 1) && !strcmp(ui.msg, "LOADED");
}

int device_cue_saved_variation(unsigned index)
{
    return !cue_var(index) && var_cur == index;
}

int device_step_note(unsigned k, unsigned i) { return trk[k].step[i].nt; }
int device_step_micro(unsigned k, unsigned i) { return trk[k].step[i].micro; }
void device_local_lock(unsigned value) { lock_set(0, 2, P_E1, (int16_t)value); }
void device_clear_pattern(void)
{
    for (unsigned k = 0; k < NTRK; k++)
        memset(trk[k].step, 0, sizeof trk[k].step);
    memset(&mo.b, 0, sizeof mo.b);
}
int device_save_dependency(void) { return ws.menu.status == WS_DEPENDENCY; }
unsigned device_recovery_stamp(void) { return ss_recovery_stamp(); }
int device_recovery_host_remembered(void) { return bt_st.r.rsv[0] == 1u && bt_st.r.rsv[1] == BT_SESSION_REMEMBERED; }
int device_recovery_checkpoint(void) { return ss_recovery_save(); }
int device_recovery_materialize(unsigned slot) { return ss_recovery_load(slot); }
int device_recovery_position(void)
{
    sr_head_t head;
    return sr_current(&head) ? head.sector[SR_LOCKS] : -1;
}

#ifdef SESSION_WIRE_CLOCK
/* Collect the same session command replies the CDC writer sends to USB. */
static char session_reply[384];
static void con_puts(const char *s)
{
    unsigned n = strlen(session_reply);
    snprintf(session_reply + n, sizeof session_reply - n, "%s", s);
}
static void con_kv(const char *key, int32_t value)
{
    char field[64];
    snprintf(field, sizeof field, "%s %d\r\n", key, (int)value);
    con_puts(field);
}
static int con_word(const char **p, const char *word)
{
    const char *s = *p;
    while (*s == ' ') ++s;
    size_t n = strlen(word);
    if (strncmp(s, word, n) || (s[n] && s[n] != ' ')) return 0;
    *p = s + n;
    return 1;
}
#include "../firmware/src/console_session.c"
const char *device_session(const char *command)
{
    session_reply[0] = 0;
    con_session(command);
    return session_reply;
}
void device_radio_boot(int clean, int safe, int update_keys)
{
    btp.on = 0;
    bt_boot_clean = (uint8_t)clean;
    safe_start = (uint8_t)safe;
    fm1_in.buttons = update_keys ? (1u << panel.btn[B_OCTDN]) | (1u << panel.btn[B_OCTUP]) : 0;
}
unsigned device_radio_poll(unsigned ms)
{
    fm1_ms = ms;
    bt_autostart();
    return bs.starts;
}

void device_restore_identity(const uint8_t *addr)
{
    bt_st_load();
    memcpy(bt_st.r.mac, addr, 6);
    bt_st.r.mac[6] = 0xa5;
    bt_st_save();
    bt_st_poll();
}

void device_restore_remember(const uint8_t *id)
{
    bt_dev_t peer = {.type = id[6], .kind = BT_KIND_FM1, .name = "Felucca FM-1"};
    memcpy(peer.addr, id, 6);
    bt_devs_add(&peer);
    bt_st_poll();
}

int device_restore_save(unsigned slot)
{
    project_save_go(slot);
    return !strcmp(ui.msg, "SAVED");
}

void device_restore_link(const uint8_t *addr, unsigned type)
{
    ble_ui_slot_t *slot = &bh.slot[BT_KIND_FM1];
    memset(slot, 0, sizeof *slot);
    memset(bs_fml_peer, 0, sizeof bs_fml_peer);
    if (addr) {
        memcpy(bs_fml_peer, addr, 6);
        bs_fml_peer[6] = (uint8_t)type;
        if (!ble_ui_role_now()) {
            memcpy(slot->addr, addr, 6);
            slot->type = (uint8_t)type;
            slot->st = BLE_LS_UP;
        }
    }
    if (!!addr != conn_up)
        device_link(addr != NULL);
}

void device_restore_advertisements(const uint8_t *identities, unsigned n)
{
    bs.ndev = n;
    for (unsigned i = 0; i < n; ++i) {
        ble_ui_dev_t *ad = &bs.dev[i];
        memcpy(ad->addr, identities + 7 * i, 6);
        ad->type = identities[7 * i + 6];
        ad->seen_ms = fm1_ms;
        str_cpy(ad->name, "Felucca FM-1", sizeof ad->name);
    }
}

int device_restore_target(const uint8_t *id)
{
    return bh.tgt_type[BT_KIND_FM1] == id[6] && !memcmp(bh.tgt[BT_KIND_FM1], id, 6);
}

unsigned device_restore_starts(void) { return bs.starts; }
void device_restore_boot(void)
{
    device_restore_link(NULL, 0);
    device_radio_boot(1, 0, 0);
    ui.menu = 0;
}

void device_restore_service(void)
{
    bt_autostart();
    bt_service();
    if (bs.state == BLE_ST_STARTING)
        bs.state = BLE_ST_IDLE;
}

void device_known_peer(void)
{
    bt_dev_t peer = {{1,2,3,4,5,6}, 1, BT_KIND_FM1, "Felucca FM-1"};
    bt_devs_add(&peer);
    ble_ui_slot_t *slot = &bh.slot[BT_KIND_FM1];
    memcpy(slot->addr, peer.addr, 6);
    slot->st = BLE_LS_UP;
    slot->type = peer.type;
    memcpy(bs_fml_peer, peer.addr, 6);
    bs_fml_peer[6] = peer.type;
}
void replica_test_time(unsigned stamp, unsigned local_offset)
{
    /* The tick counter wraps every 178.9 s as TIMER4 does; fm1_ms, the core's millisecond count, keeps counting
     * (main.c). Before the first wrap, or for a step back in time, fm1_ms is the stamp in ms as it always was. */
    static uint64_t ms_ticks;
    static unsigned last;
    if (stamp >= last || last - stamp >= 0x80000000u)
        ms_ticks += (unsigned)(stamp - last);
    else
        ms_ticks = stamp;
    last = stamp;
    host_ticks = stamp + local_offset;
    fm1_ms = (uint32_t)(ms_ticks / 24000u);
    bt_fml_heard = host_ticks;
}
void replica_test_wire(void) { bt_fml_frame(); ws_frame(); bt_session_pending(); }
void replica_test_kit_sample(void)
{
    drum_set_model(&trk[7], DM_SMPL);
    trk[7].p[P_E4] = SMP_NSETS;
    trk[7].p[P_E5] = 60;
    trk[7].step[0].on = 1;
    trk[7].step[0].cond = 0;
}
void device_sample_set_lfo(void)
{
    trk[7].p[P_LFO1 + LF_DEST] = 5; /* SAMPLE's SET */
    trk[7].p[P_LFO1 + LF_DEPTH] = 64;
}
int device_sample_pcm(unsigned k, int16_t *out)
{
    uint32_t zone = smp_find((uint32_t)trk[k].p[P_E4], 60);
    if (zone < 0x8000u || zone == 0xffffu || smp_zone(zone)->n < 128u)
        return -1;
    const smp_zone_t *z = smp_zone(zone);
    SMP_READER(reader, (const uint8_t *)((uintptr_t)SMP_DATA + z->off));
    voice_t decoder = {0};
    for (unsigned i = 0; i < 128u; i++)
        out[i] = (int16_t)sample_next_read(z, &decoder, 0, reader);
    return (int)((zone >> 5) & 3u);
}
void replica_test_free_pan(void)
{
    remote_track_set(0, P_LFO1 + LF_TRIG, LT_FREE);
    remote_track_set(0, P_LFO1 + LF_WAVE, LW_SINE);
    remote_track_set(0, P_LFO1 + LF_RATE, 100);
    remote_track_set(0, P_LFO1 + LF_DEST, 10); /* pan */
    remote_track_set(0, P_LFO1 + LF_DEPTH, 62);
}
unsigned replica_test_phase(void) { return trk[0].lfo[0].ph; }
void replica_test_no_sample_tracks(void)
{
    for (unsigned k = 0; k < NTRK; ++k) {
        drum_set_model(&trk[k], DM_TOM);
        trk[k].p[P_LLEVEL] = 0;
        trk[k].p[P_LSET] = SMP_NSETS; /* assigned to a silent layer */
    }
}
void replica_test_song(void);
/* Incrementally add banks reachable only through motion, a song row or a cue. */
unsigned replica_test_set_sources(unsigned stage)
{
    track_t *t = &trk[0];
    if (stage == 0) {
        replica_test_no_sample_tracks();
        t->p[P_LLEVEL] = 100;
    } else if (stage == 1) {
        t->p[P_LLEVEL] = 0;
        drum_set_model(t, DM_SMPL);
        t->p[P_E4] = 0;
        t->step[0].on = 1;
        lk_put(&mo.b, lk_key(0, 0, P_E4), SMP_NSETS+1, 1);
    } else if (stage == 2) {
        replica_test_song();
        lk_put(&lk_slot[1], lk_key(0, 1, P_E4), SMP_NSETS+2, 1);
        lk_seal(&lk_slot[1], 1);
    } else if (stage == 3) {
        lk_clear_track(&mo.b, 0, LK_BOTH);
        chain.cfg.count = 0;
        cue.q_slot = 1;
        cue.stg = STG_SLOT;
        cue.stg_slot = 0;
        cue_stg()->st[0][0].on = 1; /* slot 0 also kept the SET lock from stage 1 */
        cue_stage_knobs(&proj_slot[0], cue_stg()->p, cue.stg_pre, cue.stg_pre_ed);
        cue_stg()->p[4][P_LLEVEL] = 127;
        cue_stg()->p[4][P_LSET] = SMP_NSETS+2;
    } else if (stage == 4) {
        cue.q_slot = cue.stg = 0;
        t->p[P_E4] = SMP_NSETS;
        t->p[P_LFO1+LF_DEST] = 5;
        t->p[P_LFO1+LF_DEPTH] = 64;
    }
    unsigned mask = 0;
    for (unsigned k = 0; k < SMP_USER_SLOTS; ++k)
        if (rp_uses_sample(k)) mask |= 1u << k;
    return mask;
}
void replica_test_song(void)
{
    chain.cfg.count = 2; chain.cfg.loop = 1;
    chain.cfg.row[0] = (chain_row_t){0,1};
    chain.cfg.row[1] = (chain_row_t){1,2};
    for (unsigned slot = 0; slot < 2; ++slot) {
        proj_image(&proj_slot[slot], slot, 1);
        for (unsigned k = 0; k < NTRK; ++k) {
            proj_slot[slot].t[k].p[P_SLEN] = 3 + slot;
            for (unsigned j = 0; j < 4; ++j) {
                proj_slot[slot].t[k].step[j].on = j == slot;
                proj_slot[slot].t[k].step[j].nt = slot * 12;
            }
        }
        proj_seal(slot);
    }
    var_who[var_play] = 1;
    var_empty(&var_buf[var_play], 0);
}
int replica_test_cue(unsigned slot) { return cue_slot(slot); }
int replica_test_play_song(void) { return chain_prepare(); }
int replica_test_row(void) { return chain.running ? chain.row : -1; }
void replica_test_stop(void) { transport_req = 2; }
void replica_test_toggle(unsigned k, unsigned i) { toggle_track_step(&trk[k], i); }
void replica_test_pad(int down) { fm1_in.notes = down ? 1u << KEY_TRK_KEY[1] : 0; }
int replica_test_live(void) { return live.active; }
int replica_test_voices(void) { return (int)dvage; }
unsigned replica_test_step(void) { return trk[0].seq_cnt; }
int rejoin_warming(void) { return replica.warming; }
unsigned rejoin_end(void) { return bt_fml.beats; }
unsigned rejoin_pos(void) { return trk[0].seq_pos; }
unsigned rejoin_repeat(void) { return chain.left; }
unsigned rejoin_rng(unsigned k) { return trk[k].rng; }
unsigned rejoin_step(unsigned k) { return trk[k].seq_cnt; }
unsigned rejoin_part(void) { return RP_PARTS; }
unsigned replica_test_beats(void) { return bt_fml.last_beats; }
unsigned replica_test_rng(void) { return trk[5].rng; }
unsigned replica_test_offset(void) { return (unsigned)bt_fml.off; }
unsigned replica_test_clock(void) { return bt_fml.off_ok; }
unsigned replica_test_timeline(void) { return bt_fml.l_playing | bt_fml.l_fresh << 1 | bt_fml.l_valid << 2; }
unsigned replica_test_quiet(void) {
    return session_quiet;
}
#endif
void replica_test_start(void) { transport_req = 1; }
void replica_test_render(int32_t *out, unsigned frames)
{
    for (unsigned off = 0; off < frames; off += CTL) mix_block(out + 2 * off, CTL);
}
unsigned replica_test_sample(unsigned k) { return rp_sample_hash(k); }
void replica_test_sample_install(unsigned k, unsigned seed)
{
    smp_user_hdr_t *h = (smp_user_hdr_t *)(void *)(hflash + SMP_USER_BASE + k*SMP_USER_SIZE);
    memset(h, 0, sizeof *h);
    uint8_t *data = (uint8_t *)h + SMP_USER_DATA;
    h->magic = SMP_USER_MAGIC; h->version = h->nz = 1;
    h->data_len = 5555;
    for (unsigned i = 0; i < h->data_len; ++i) data[i] = (uint8_t)((i*17 + seed) % 193);
    h->crc = st_crc32(data, h->data_len);
    h->zone[0].n = h->data_len*2; h->zone[0].le = h->zone[0].n - 1;
    h->zone[0].rate = 65536; h->zone[0].hi = 127;
    smp_user_scan(k);
}
#endif
#if WZ_WIFI_SESSION
/* The arpeggiators (seq.c, bt_arp.c): a setting as the ARP page writes it, the keys held into the selected track's arp,
 * and what each player's arp played (its step N & 255: 0x8000 | track << 9 | accent << 8 | note). */
void device_arp_edit(unsigned k, unsigned id, int v)
{
    song.sel = (uint8_t)k;
    if (!session_control(LIVE_KNOB, k, P_AMODE + id, v, 0)) arp_set(&trk[k], P_AMODE + id, v);
}
int device_arp_get(unsigned k, unsigned id) { return arp_get(&trk[k], P_AMODE + id); }
void device_arp_keys(unsigned k, unsigned mask)
{
    static unsigned held;
    song.sel = (uint8_t)k;
    if (held & ~mask) arp_keys_off(held & ~mask);
    for (unsigned key = 0; key < 27u; ++key)
        if ((mask & ~held) >> key & 1u) arp_key_on(key);
    held = mask;
}
unsigned device_arp_log(unsigned o, unsigned n) { return arp_log[o][n & 255u]; }
unsigned device_arp_next(unsigned o) { return arp[o].beat * arp[o].den + arp[o].sub; }
unsigned device_arp_notes(unsigned o) { return arp[o].n; }
unsigned device_arp_track(unsigned o) { return arp[o].trk; }
unsigned device_arp_steps(void) { return arp_steps; }

/* Full control on the guest (bt_edit.c): what each unit holds and shows. */
int device_full_control(void) { return ws_full_control(); }
int device_param(unsigned k, unsigned id) { return trk[k].p[id]; }
int device_shown(unsigned k, unsigned id) { return ws_shown(&trk[k].p[id]); }
int device_global(unsigned id) { return song.g[id]; }
unsigned device_solo(void) { return song.solo; }
unsigned device_solo_shown(void) { return ws_solo_shown(); }
unsigned device_mute_q(void) { return song.mute_q; }
unsigned device_fill(void) { return fill_on; }
unsigned device_song_count(void) { return chain.cfg.count; }
unsigned device_song_row(unsigned r) { return chain.cfg.row[r].slot | chain.cfg.row[r].repeat << 8; }
unsigned device_step_word(unsigned k, unsigned s)
{
    uint32_t w;
    memcpy(&w, &trk[k].step[s], sizeof w);
    return w;
}
int device_lock_shown(unsigned k, unsigned s, unsigned id)
{
    int16_t v;
    return lock_get(k, s, id, &v) ? v : -1000;
}
int device_lock_held(unsigned k, unsigned s, unsigned id)
{
    int i = lk_find(&mo.b, lk_key(k, s, id), 1);
    return i < 0 ? -1000 : mo.b.val[i];
}
unsigned device_lock_count(unsigned k) { return lock_count(k); }
unsigned device_pending(void)
{
    unsigned n = 0;
    if (ws.mode == WS_EDIT)
        for (unsigned i = 0; i < WE_N; ++i) n += we.g.e[i].state != WE_FREE;
    return n;
}
unsigned device_part_hash(unsigned part)
{
    static rp_track_t t;
    static rp_global_t g;
    if (part < NTRK) {
        rp_read_track(part, &t);
        return proj_hash(&t, sizeof t);
    }
    if (part == NTRK) {
        rp_read_global(&g);
        return proj_hash(&g, sizeof g);
    }
    static lk_bank_t b;                           /* (as the replica reads it: sealed for slot 0) */
    b = mo.b;
    lk_seal(&b, 0);
    return proj_hash(&b, sizeof b);
}
/* Every replicated part as the replica reads it: each track's resting knobs and steps, the musical globals, solo,
 * fill and the song, the lock and motion bank. */
unsigned device_digest(void)
{
    static rp_track_t t;
    static rp_global_t g;
    uint32_t h = 0;
    for (unsigned k = 0; k < NTRK; ++k) {
        rp_read_track(k, &t);
        h = h * 31u + proj_hash(&t, sizeof t);
    }
    rp_read_global(&g);
    h = h * 31u + proj_hash(&g, sizeof g);
    return h * 31u + device_part_hash(NTRK + 1u);
}
unsigned device_handover_rev(void) { return wh.rev; }
void device_full_page(unsigned family) { open_family(family); }
int device_page_slot(unsigned slot) { return (int)page_id(cur_page(), slot) | (int)cur_page()->scope << 12; }
void device_track_select(unsigned k) { track_select(k); }
int device_p_fcut(void) { return P_FCUT; }
int device_p_mute(void) { return P_MUTE; }
void device_mute(unsigned k) { track_mute_toggle(k); }
void device_solo_set(unsigned k, unsigned on) { track_solo_set(k, on); }
void device_lock_set(unsigned k, unsigned s, unsigned id, int v) { lock_set(k, s, id, v); }
void device_lock_clear(unsigned k, unsigned s) { (void)lock_clear_step(k, s, 0); }
/* a step key held down (1) or let go (0) on the panel, as a hand holds it: with ENV (STEPS) on a track page, a knob
 * turned meanwhile locks it there; OCT- tapped meanwhile clears that page's locks of the step (ui_input.c) */
void device_step_hold(unsigned i, int down)
{
    keys(down ? 1u << STEP_KEY[i] : 0u);
    ui_input();
}
int device_p_ftype(void) { return P_FTYPE; }
unsigned device_live_key(void) { return live_key(); }
void device_song_page(void)
{
    open_family(FAM_SEQ);
    for (unsigned i = 0; i < 16u && cur_page()->graph != GR_SONG; ++i) page_turn(1);
}
/* Serials for injected EDITs: the guest's next n, which its own edits then skip (bt_edit.c's dedup ring). */
int device_edit_serials(unsigned n)
{
    unsigned first = (unsigned)we.g.serial + 1u;
    we.g.serial = (uint8_t)(we.g.serial + n);
    return (int)(first & 255u);
}
int device_wh_start(unsigned track) { return ws_handover_start(track); }
int device_wh_answer(int accept) { return ws_handover_answer(accept); }
int device_wh_phase(void) { return wh.phase; }
int device_wh_mask(void) { return wh.mask; }
#endif

/* SPDX-License-Identifier: GPL-3.0-only */
/* Verify control flow independently of a physical Bluetooth receiver. */
static unsigned pj_hits_sent, stopped;
static int available = 1;
#define WZ_PROJECT_HIT(p) (available && (++pj_hits_sent != 0))
#define WZ_PROJECT_STOP() (++stopped)
#include "wifi/panel.c"
#ifndef WZ_PROJECTS_INCLUDED
#include "../firmware/src/wz_projects.c"
#endif
int pj_hits(void) { return pj_hits_sent; }
int pj_stops(void) { return stopped; }
void pj_available(int on) { available = on; }
void pj_open(void) { projects_open(); }
void pj_input(int sel, int act, int key, int delta)
{
    fm1_ms += delta;
    turn(EN_SELECT, sel);
    turn(EN_K1, act);
    projects_input(key ? 1u << panel.btn[key > 0 ? B_OCTUP : B_OCTDN] : 0);
}
int pj_playing(void) { return pj_preview; }
int pj_used(unsigned s) { return pj.used[s]; }
int pj_mute(unsigned s) { return pj.muted[s]; }
int pj_bad(void) { return pj.bad; }
int pj_confirm(void) { return pj.confirm; }
void pj_screen(const char *name) { projects_draw(); shot(name); }
const char *pj_message(void) { return pj.message; }
void pj_play(int play) { song.playing = play; }
int pj_slot(void) { return proj_loaded(); }
void pj_fixture(void)
{
    device_clear_pattern();
    for (unsigned t = 0; t < NTRK; ++t) {
        trk[t].p[P_MUTE] = 0;
        trk[t].p[P_SRC] = 0;
    }
    trk[0].step[0].on = 1;
    trk[0].step[2].on = 1;
    trk[2].step[0].on = 1;
    trk[2].p[P_MUTE] = 1;
    trk[6].p[P_SRC] = 1;
    song.g[G_GMODE] = 1;
    song.g[G_GLEN1] = 16;
    song.g[G_GFILL1] = 127;
    song.g[G_BPM] = 122;
    name_set(chain.name, "LUNA");
    project_save_go(0);
    const step_t *steps[NTRK];
    int16_t tm[NTRK][4] = {{0}};
    step_t gate[NSTEP] = {{0}}, accent[NSTEP] = {{0}};
    gate[1].on = 1;
    gate[1].micro = 3;
    accent[2].acc = 1;
    for (unsigned i = 0; i < NTRK; i++) {
        steps[i] = i == 7 ? gate : accent;
        tm[i][0] = 16;
    }
    if (var_put(&var_buf[var_play], 3, steps, tm) < 0) abort();
    project_save_go(0);
}
void pj_missing(void)
{
    trk[0].p[P_MODEL] = DM_SMPL;
    trk[0].p[P_E4] = SMP_NSETS;
    project_save_go(2);
}
void pj_guest(void) { ws.mode = WS_EDIT; replica.ready = 1; }
int pj_hash(void) { return ss_digest(); }
void pj_cue(void) { memset(st_buf, 0x5a, sizeof st_buf); }
int pj_cue_ok(void)
{
    for (unsigned i = 0; i < sizeof st_buf; ++i)
        if (st_buf[i] != 0x5a) return 0;
    return 1;
}
void pj_tick(void) { ss_recovery_tick(); }
void pj_unslot(void) { var_who[var_play] = 0; }

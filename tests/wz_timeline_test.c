/* SPDX-License-Identifier: GPL-3.0-only */
#define FELUCCA_BLE 1
#define FELUCCA_HEADPHONE_AUDIO 1
#define WZ_WIFI_SESSION 1
#define SESSION_WIRE_CLOCK 1
#include "wifi/panel.c"
#include <assert.h>

static unsigned columns(void)
{
    static uint16_t screen[240 * 240];
    host_blit_px = 0;
    draw_columns();
    unsigned sent = host_blit_px;
    memcpy(screen, fb, sizeof screen);
    ui.force = 1;
    draw_columns();
    ui.force = 0;
    assert(!memcmp(screen, fb, sizeof screen));
    return sent;
}

static void capture(const char *path)
{
    ui.msg_t = ui.bpm_t = 0;
    ui.force = 1;
    ui_draw();
    shot(path);
}

int main(void)
{
    device_init(0, 0);
    device_colour(1);
    ui.menu = ui.home = ui.hot_t = 0;
    ui.page = (uint8_t)page_first(FAM_SEQ);
    assert(grid_mode());
    song.playing = 1;
    TSEL->p[P_SLEN] = 3;
    TSEL->p[P_SDIV] = 5;  /* six steps per quarter */
    TSEL->p[P_SSWING] = 42;
    TSEL->seq_idx = 2;
    bt_fml.beats = 46u << 16;
    capture("build/timeline.ppm");
    assert(!strncmp(ui.col[1], "BAR|12", 6));
    assert(!strncmp(ui.col[2], "BEAT|3/4", 8));
    assert(!strncmp(ui.col[3], "DIV|16T", 7));
    assert(columns() == 0);
    chain.running = 1;
    chain.row = 2;
    chain.left = 3;
    TSEL->seq_idx = 0;
    bt_fml.beats += 0xffff;
    assert(columns() == 0);
    ++bt_fml.beats;
    unsigned beat = columns();
    assert(beat == 59 * 43);
    chain.left = 2;
    bt_fml.beats += 65536;
    unsigned bar = columns();
    assert(bar == 2 * beat && !strncmp(ui.col[1], "BAR|13", 6));
    chain.running = 0;
    /* Follower's next-bar resume installs the host position directly. */
    bt_fml.beats = 40004u << 16;
    assert(columns() == beat && !strncmp(ui.col[1], "BAR|10002", 9));
    for (unsigned i = 0; i < 10; i++) {
        TSEL->p[P_SDIV] = (int16_t)i;
        columns();
        assert(!strncmp(ui.col[3]+4, N_DIV[i], str_len(N_DIV[i])));
    }
    TSEL->p[P_SRC] = 1;
    song.g[G_GMODE] = 0;
    assert(wz_division(TSEL) == 3);
    song.g[G_GMODE] = 1;
    assert(wz_division(TSEL) == 2);
    TSEL->p[P_SRC] = 0;
    TSEL->p[P_SLEN] = 16;
    TSEL->p[P_SDIV] = 4;
    bt_fml.beats = 9u << 16;
    capture("build/triplet.ppm");
    assert(pixel(6, Y_TRIG + 19) == panel_pink());
    assert(pixel(6 + 3 * 14 + 3, Y_TRIG + 19) == C_INK);
    assert(pixel(6 + 4 * 14 + 2 + 3, Y_TRIG + 19) == C_BG);
    ui.srec = 1;
    columns();
    assert(!strncmp(ui.col[1], "NOTE|", 5));
    ui.srec = 0;
    ui.page = (uint8_t)page_first(FAM_FX);
    unsigned id = page_id(cur_page(), 0);
    assert(id < P_COUNT);
    ws.mode = WS_SHARE;
    wh.other_track = song.sel;
    wh.other_param = (uint8_t)id;
    wh.heard = fm1_ms;
    ui.hot_col = 0;
    ui.hot_t = 20;
    motion_mark(song.sel, id);
    mo.lact[song.sel][id >> 5] |= 1u << (id & 31);
    assert((wz_marks(id, 0, 0, -1) & 15) == 15);
    capture("build/tags.ppm");
    assert(columns() == 0);
    fm1_ms += WH_FRESH;
    assert((wz_marks(id, 0, 0, -1) & 15) == 11);
    unsigned expiry = columns();
    assert(expiry == beat);
    assert(columns() == 0);
    wh.heard = fm1_ms;
    device_link(1);
    wh.other_param = P_E0;
    motion_mark(song.sel, P_E0);
    mo.lact[song.sel][0] |= 1u << P_E0;
    ui.home = 1;
    capture("build/home-tags.ppm");
    device_link(0);
    assert((wz_marks(P_E0, 0, 0, -1) & 15) == 11);
    assert(columns() > 0);
    printf("PASS transport and marks. Idle 0, beat %u, bar %u, peer expiry %u LCD pixels.\n", beat, bar, expiry);
}

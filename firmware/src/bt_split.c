/* SPDX-License-Identifier: GPL-3.0-only */
/* STATE byte 16 retains SONG in bit 0. Bits 1 and 2 advertise the
 * host's choice on every beacon, including after loss and reconnect.
 * Zero is the original shared session. The store reserves zero
 * for new installs and pre-WZ19 settings, which default to a 4+4 split. */
static uint8_t ws_layout; /* 0 shared, 1 host low, 2 host high */

static unsigned ws_host_layout(void)
{
    unsigned n = (bt_st.r.set >> 4) & 3u;
    return n ? n - 1u : 1u;
}

static int ws_owned(unsigned track, int guest)
{
    return !ws_layout || (track >> 2) == ((ws_layout - 1u) ^ (unsigned)guest);
}

static int ws_split_base(void)
{
    if (!ws_layout) return -1;
    return (ws_local_track(0) ^ ws_peek) ? 0 : 4;
}

/* The music, transport and replication epoch stay intact. Retire outstanding
 * edit addresses so a queued turn cannot land on a newly assigned track. */
static void ws_split_reset(void)
{
    ws_layout = ws.mode == WS_SHARE ? ws_host_layout() : ws.mode == WS_EDIT ? ws_offer_layout : 0;
    ws_peek = 0;
    for (unsigned i = 0; i < 2; i++) {
        ws.peer[i].valid = 0;
        ++ws.peer[i].grant;
    }
    ws_knobs.active = ws_knobs.count = ws.moving = 0;
    ++ws_knobs.request;
    if (!ws_local_track(song.sel)) track_select(song.sel ^ 4u);
    if (!ws_local_track(ws.menu.cursor.track)) ws.menu.cursor.track ^= 4u;
    ws.track = ui.menu == 4u ? ws.menu.cursor.track : song.sel;
    ws_menu_reset();
    ui.force = 1;
}

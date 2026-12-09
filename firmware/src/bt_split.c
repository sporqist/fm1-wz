/* SPDX-License-Identifier: GPL-3.0-only */
/* STATE byte 16 retains SONG in bit 0. Bits 1 and 2 advertise the
 * host's choice on every beacon, including after loss and reconnect.
 * Zero is the original shared session. The store reserves zero
 * for pre-WZ19 settings, which keep the 4+4 split; new settings start
 * SHARED (bt_set.c, the Wi-Fi edition). */
static uint8_t ws_layout; /* 0 shared, 1 host low, 2 host high */

static unsigned ws_host_layout(void)
{
    unsigned n = (bt_st.r.set >> 4) & 3u;
    return n ? n - 1u : 1u;
}

#if WZ_HANDOVER
static void ws_split_invalidate(unsigned affected);
#include "bt_handover.c"

static int wh_waiting(void) { return ws.mode == WS_EDIT && ws_layout && !wh.ready; }
#endif

static int ws_owned(unsigned track, int guest)
{
#if WZ_HANDOVER
    return track < NTRK && (!ws_layout || (((wh.mask >> track) & 1u) != (unsigned)guest));
#else
    return !ws_layout || (track >> 2) == ((ws_layout - 1u) ^ (unsigned)guest);
#endif
}

static int ws_split_base(void)
{
#if WZ_HANDOVER
    if (wh.mask != wh_group()) return -1; /* a custom group needs all eight numbered rows */
#endif
    if (!ws_layout) return -1;
    return (ws_local_track(0) ^ ws_peek) ? 0 : 4;
}

#if WZ_HANDOVER
static unsigned ws_first_track(void)
{
    for (unsigned i = 0; i < NTRK; ++i)
        if (ws_local_track(i)) return i;
    return 0;
}

static unsigned ws_track_turn(unsigned from, int delta)
{
    if (!ws_local_track(from)) from = ws_first_track();
    int dir = delta < 0 ? -1 : 1;
    for (int i = (int)from + dir; delta && (unsigned)i < NTRK; i += dir)
        if (ws_local_track((unsigned)i)) {
            from = (unsigned)i;
            delta -= dir;
        }
    return from;
}
#endif

/* The music, transport and replication epoch stay intact. Retire outstanding
 * edit addresses so a queued turn cannot land on a newly assigned track. */
static void ws_split_invalidate(unsigned affected)
{
#if WZ_WIFI_SESSION
    wz_sound_invalidate(affected);
    ws_edit_drop(affected);                             /* (bt_edit.c: the guest's unanswered edits there) */
#endif
    ws_peek = 0;
    for (unsigned i = 0; i < 2; i++) {
#if WZ_HANDOVER
        if (affected < NTRK) {
            if (ws.peer[i].view.track == affected) ws.peer[i].valid = 0;
            if (ws.peer[i].grant_cursor.track == affected) ++ws.peer[i].grant;
            continue;
        }
#endif
        ws.peer[i].valid = 0;
        ++ws.peer[i].grant;
    }
#if WZ_HANDOVER
    if (affected < NTRK) {
        /* Retire only this track's transactions. Keep another track's
         * outstanding grant and queued deltas in their original order. */
        if (ws_knobs.active && ws_knobs.queue[0].track == affected) {
            ws_knobs.active = 0;
            ++ws_knobs.request;
        }
        unsigned keep = 0;
        for (unsigned i = 0; i < ws_knobs.count; ++i)
            if (ws_knobs.queue[i].track != affected) ws_knobs.queue[keep++] = ws_knobs.queue[i];
        ws_knobs.count = (uint8_t)keep;
        if (ws.moving && ws.next_cursor.track == affected) ws.moving = 0;
        if (!ws_local_track(song.sel)) track_select(ws_first_track());
        if (ws.track != affected && ws.menu.cursor.track != affected) {
            ui.force = 1;
            return;
        }
    } else
#else
    (void)affected;
#endif
    {
        ws_knobs.active = ws_knobs.count = ws.moving = 0;
        ++ws_knobs.request;
    }
#if WZ_HANDOVER
    if (!ws_local_track(song.sel)) track_select(ws_first_track());
    if (!ws_local_track(ws.menu.cursor.track)) ws.menu.cursor.track = (uint8_t)ws_first_track();
#else
    if (!ws_local_track(song.sel)) track_select(song.sel ^ 4u);
    if (!ws_local_track(ws.menu.cursor.track)) ws.menu.cursor.track ^= 4u;
#endif
    ws.track = ui.menu == 4u ? ws.menu.cursor.track : song.sel;
    ws_menu_reset();
    ui.force = 1;
}

static void ws_split_reset(void)
{
#if WZ_HANDOVER
    unsigned previous = ws_layout;
#endif
    ws_layout = ws.mode == WS_SHARE ? ws_host_layout() : ws.mode == WS_EDIT ? ws_offer_layout : 0;
#if WZ_HANDOVER
    wh_reset(previous);
#endif
    ws_split_invalidate(NTRK);
}

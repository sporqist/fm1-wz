/* SPDX-License-Identifier: GPL-3.0-only */
/* Relative TRACKS turns retain the track picked at input. A native query uses
 * the ordinary field's address with target 1 and its own correlated reply.
 * The panel's grid token and retained editor cursor remain independent. */
static void ws_native_knob(unsigned knob, int delta)
{
    unsigned n = ws_knobs.count;
    ws_knob_t *last = n ? &ws_knobs.queue[n - 1] : 0;
    if (n > ws_knobs.active && last->track == song.sel && last->knob == knob &&
        (last->delta > 0) == (delta > 0)) {
        last->delta = (int16_t)clamp(last->delta + delta, -255, 255);
    } else if (n < sizeof ws_knobs.queue / sizeof ws_knobs.queue[0]) {
        ws_knobs.queue[n] = (ws_knob_t){song.sel, (uint8_t)knob, (int16_t)clamp(delta, -255, 255)};
        ++ws_knobs.count;
    } else ui_message("KNOB QUEUE FULL");
}

static void ws_knob_finish(void)
{
    --ws_knobs.count;
    for (unsigned i = 0; i < ws_knobs.count; ++i) ws_knobs.queue[i] = ws_knobs.queue[i + 1];
    ws_knobs.active = 0;
}

static void ws_knob_result(const uint8_t *p)
{
    if (!ws_knobs.active || fml_rd32(p + 1) != ws_knobs.request) return;
    if (!ws_knobs.grant && (p[9] & WS_CAN_TURN)) {
#if WZ_WIFI_SESSION
        if (!wz_sound_grant(p)) { ws_knob_finish(); return; }
#endif
        ws_knobs.grant = fml_rd32(p + 5);
        ++ws_knobs.request;
        ws_knobs.sent = fm1_ms - 150u;
    } else {
#if WZ_WIFI_SESSION
        if (ws_knobs.queue[0].delta >= WZ_SOUND_ID) {
            wz_sound_result(p);
            ws_knob_finish();
            return;
        }
#endif
        if (!ws_knobs.grant || (p[9] & 0x70)) ui_message("CHECK TRACKS VALUE");
        else if (!ws_knobs.queue[0].knob && song.sel == ws_knobs.queue[0].track) {
            char name[11] = {0};
            memcpy(name, p + 10, 10);
            ui_message(name);
        }
#if WZ_WIFI_SESSION
        /* A successful native TURN returns a fresh grant for the new
         * value. The host still rechecks address, identity and ownership
         * under its usual guard. A conflict is never replayed. */
        if (replica.valid == RP_BULK_FORMAT && ws_knobs.grant &&
            (p[9] & (0x70 | WS_CAN_TURN)) == WS_CAN_TURN) {
            ws_knob_t k = ws_knobs.queue[0];
            ws_knobs.repeat = (uint8_t)(1u + k.track * 4u + k.knob);
            ws_knobs.grant = fml_rd32(p + 5);
        }
#endif
        ws_knob_finish();
    }
}

static int ws_knob_frame(void)
{
    if (!ws_knobs.count) return 0;
    if (!ws_knobs.active) {
        if (ws.pending || ws.menu.op >= WS_TURN || ws.menu.queued) return 0;
        ++ws_knobs.request;
        ws_knobs.active = 1;
#if WZ_WIFI_SESSION
        ws_knob_t k = ws_knobs.queue[0];
        if (replica.valid != RP_BULK_FORMAT || fm1_ms - ws_knobs.started >= 150u ||
            ws_knobs.repeat != 1u + k.track * 4u + k.knob)
            ws_knobs.grant = 0;
        ws_knobs.repeat = 0;
#else
        ws_knobs.grant = 0;
#endif
        ws_knobs.started = fm1_ms;
        ws_knobs.sent = fm1_ms - 150u;
    }
    if (fm1_ms - ws_knobs.started >= 1800u) {
        /* The host may have applied the turn. Never replay it with a new
         * grant. Leave other tracks' queued turns available for service. */
        ui_message("CHECK TRACKS VALUE");
        ws_knob_finish();
        return 0;
    }
    unsigned retry = 45u;
#if WZ_WIFI_SESSION
    if (replica.valid == RP_BULK_FORMAT) retry = 24u;
#endif
    if (fm1_ms - ws_knobs.sent >= retry) {
        ws_knob_t k = ws_knobs.queue[0];
        uint8_t p[16] = {WS_QUERY, k.track, k.knob == 2 ? WS_PATTERN : WS_MIX, k.knob == 3, 1};
        if (!k.knob) {
            p[2] = WS_PRESET;
            p[3] = 2; /* Relative PRESETS turn, resolved against the host bank. */
        }
        fml_wr32(p + 5, ws_knobs.request);
        fml_wr32(p + 9, ws_knobs.grant);
        p[13] = ws_knobs.grant ? WS_TURN : WS_VALUE;
        p[14] = (uint8_t)k.delta;
        p[15] = (uint8_t)((uint16_t)k.delta >> 8);
        if (ble_fml_send(p, sizeof p)) ws_knobs.sent = fm1_ms;
    }
    return 1;
}


/* Normal pages use their own cursor and share the session editor's guarded writes. */
static int ws_native_address(unsigned track, unsigned bank)
{
    if (ws.menu.op >= WS_TURN || ws.menu.queued)
        return 0;
    if (ws.track == track && ws.bank == bank)
        return 1;
    if (ws.pending)
        return 0;
    ws.track = (uint8_t)track;
    ws.bank = (uint8_t)bank;
    ws_refresh();
    return 1;
}

static int ws_native_grid(unsigned track, unsigned bank, unsigned *count, unsigned *mask)
{
    if (!ws_guest_active() || (!ws.valid && !ws.pending) || ws.view.track != track || ws.view.bank != bank ||
        fm1_ms - ws.heard >= 1000u)
        return 0;
    *count = ws.view.count;
    *mask = ws.view.mask ^ ws.pending ^ ws.queued_steps;
    return 1;
}

static unsigned ws_native_slot(void)
{
    unsigned count, mask;
    return ws_native_grid(song.sel, ui.bank, &count, &mask) ? ws.view.slot : 0u;
}

static void ws_native_keys(uint32_t notes)
{
    uint32_t white = 0;
    for (unsigned i = 0; i < 16; ++i)
        white |= notes & (1u << STEP_KEY[i]);
    if (!white)
        return;
    unsigned count, mask;
    if (!ws_native_grid(song.sel, ui.bank, &count, &mask))
        ui_message("WAIT FOR GRID");
    else if (!count)
        ui_message("READ ONLY");
    else
        bt_session_keys(white);
}

static int ws_native_open(unsigned button)
{
    unsigned section;
    switch (button) {
    case B_EDIT: section = WS_SOUND; break;
    case B_FX: section = WS_EFFECT; break;
    case B_LFO: section = WS_LFO; break;
    case B_SEQ: section = WS_GRID; break;
    case B_SAVE: section = WS_PROJECT; break;
    case B_GLO: section = WS_MASTER; break;
    case B_PLAY: play_press(); return 1;
    case B_ARP: section = WS_GRIDS; break;
    default: return 0;
    }
    if (ws_panel_open()) {
        ws.track = song.sel;
        ws.bank = ui.bank;
        ws_page_select(section);
    }
    return 1;
}
#if WZ_WIFI_SESSION
#include "wz_sounds.c"
#endif

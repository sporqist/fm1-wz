/* SPDX-License-Identifier: GPL-3.0-only */
/* The session host owns project storage. The headphone builds also replicate
 * musical state for local rendering. The guest editor reads one
 * bank at a time. A write names the exact view it was based on and spends its
 * token once, so a delayed packet or a retry cannot toggle a step twice.
 * All packet I/O runs on the main loop, outside the audio critical section. */
enum { WS_OFF, WS_SHARE, WS_EDIT };
enum { WS_READ = 'g', WS_STATE = 'v', WS_EDIT_STEPS = 'e' };
enum { WS_QUERY = 'j', WS_RESULT = 'k' };
enum {
    WS_GRID,
    WS_SOUND,
    WS_MIX,
    WS_EFFECT,
    WS_LFO,
    WS_PATTERN,
    WS_STEP,
    WS_LOCK,
    WS_PRESET,
    WS_VARIATION,
    WS_PROJECT,
    WS_MASTER,
    WS_SONG,
    WS_MOTION,
    WS_GRIDS,
    WS_TRANSPORT,
    WS_SECTIONS
};
enum { WS_LABEL, WS_VALUE, WS_TURN, WS_APPLY, WS_CLEAR };
enum { WS_OK, WS_CHANGED, WS_BUSY, WS_REFUSED, WS_FULL, WS_TIMEOUT };
#if FELUCCA_HEADPHONE_AUDIO
#ifndef WZ_HANDOVER
#define WZ_HANDOVER WZ_WIFI_SESSION
#endif
#if WZ_HANDOVER
static void wh_receive(const uint8_t *p);
static void wh_frame(void);
static int wh_waiting(void);
#endif
enum { WS_SAVING = WS_TIMEOUT + 1, WS_DEPENDENCY };
enum { WS_SAVE_HOST, WS_LOAD_SLOT, WS_CUE_SLOT, WS_SAVE_GUEST, WS_RECOVER_HOST };
enum { WS_FILE_GET = 0xb5, WS_FILE_DATA };
#endif
#if WZ_WIFI_SESSION
/* bt_edit.c: full control on the guest */
static int we_control(unsigned action, unsigned track, unsigned id, int value, unsigned record);
static int32_t we_value(unsigned action, unsigned track, unsigned id, unsigned x, int32_t current);
static int we_heard(unsigned action, unsigned track, unsigned id, uint32_t value);
static int we_holds_part(unsigned part);
static int we_enqueue(unsigned action, unsigned vel, uint32_t owner);
static void ws_edit_drop(unsigned affected);
static void we_reset(void);
static void we_guest_frame(void);
static void we_rx(const uint8_t *p, unsigned n);
static void arp_host_frame(void);                     /* (bt_arp.c) */
#endif
typedef struct {
    uint8_t track, section, field, target;
} ws_cursor_t;
typedef struct {
    ws_cursor_t cursor;
    uint32_t confirmed;
    uint8_t status, op, labelled, valued, flags, done, turning;
    int16_t delta, queued;
    char label[11], value[11];
} ws_menu_t;
typedef struct {
    uint8_t track, bank, slot, variation, count;
    uint16_t mask;
} ws_view_t;
/* The host validates each player's writes against that player's own last view. */
typedef struct {
    ws_view_t view;
    ws_cursor_t grant_cursor;
    uint32_t token, grant, context, last_write, last_token, heard;
    uint8_t valid, last_status;
} ws_peer_t;
#if FELUCCA_HEADPHONE_AUDIO
typedef struct {
    uint8_t track, knob;
    int16_t delta;
} ws_knob_t;
static struct {
    ws_knob_t queue[8];
    uint32_t request, grant, started, sent;
    uint8_t count, active;
#if WZ_WIFI_SESSION
    uint8_t repeat; /* 1 + track * 4 + knob while the next grant is usable */
#endif
} ws_knobs;
static int ws_knob_frame(void);
static void ws_knob_result(const uint8_t *p);
#endif
typedef struct {
    ws_cursor_t next_cursor;
    uint8_t next_bank, moving;
#if FELUCCA_HEADPHONE_AUDIO
    ws_peer_t peer[2]; /* FM-Link guest and host panel */
#else
    ws_peer_t peer[1];
#endif
    ws_view_t view;
    uint32_t token, request, heard, sent;
    uint16_t pending, queued_steps;
    uint8_t mode, valid, track, bank, panel_bank;
#if FELUCCA_HEADPHONE_AUDIO
    uint8_t recovery_local;
#endif
    uint8_t rejected, guarded; /* remote edit refusal count and its audio IRQ guard */
    ws_menu_t menu;
} ws_session_t;
static ws_session_t ws;
#if FELUCCA_HEADPHONE_AUDIO
static volatile uint8_t midi_changing;
static int midi_session_role(void)
{
    return midi_changing || ws.mode == WS_EDIT ? -1 : ws.mode == WS_SHARE;
}
#endif
#if WZ_WIFI_SESSION
enum { WZ_SOUND_REQ = 0xbc, WZ_SOUND_LIST = 0xbd, WZ_SOUND_ID = 0x4000 };
static void wz_sound_rx(const uint8_t *p, unsigned n);
static void wz_sound_frame(void);
static void wz_sound_invalidate(unsigned k);
static int wz_sound_grant(const uint8_t *p);
static void wz_sound_result(const uint8_t *p);
static int wz_sound_load(unsigned track, unsigned id, int remote);
static uint32_t wz_sound_stamp(unsigned track, unsigned id);
static void wz_sound_play(unsigned track, uint32_t key);
#endif
#if FELUCCA_HEADPHONE_AUDIO
static void replica_mode(unsigned mode);
static int ss_local_save(unsigned slot);
static uint32_t ss_slot_stamp(unsigned slot);
static uint32_t ss_recovery_stamp(void);
static int ss_recovery_load(unsigned slot);
static int ws_file_active(void);
static int ws_file_start(ws_peer_t *peer, unsigned slot, uint32_t stamp);
static void ws_file_end(unsigned status);
static int ws_file_frame(void);
#endif

static void ws_refresh(void)
{
#if FELUCCA_HEADPHONE_AUDIO && WZ_WIFI_SESSION
    ws_knobs.repeat = 0;
#endif
    ++ws.request;
    ws.queued_steps = ws.pending = ws.valid = 0;
    ws.sent = fm1_ms - 150u;
}

static void ws_mode(uint8_t mode)
{
#if FELUCCA_HEADPHONE_AUDIO
    ws_file_end(WS_TIMEOUT);
    ws.recovery_local = 0;
#endif
    /* A grant cannot survive a change of peer or role. Keep its serial across
     * sessions, including two sessions opened during the same clock tick. */
    for (unsigned i = 0; i < sizeof ws.peer / sizeof ws.peer[0]; i++) {
        ws_peer_t *peer = &ws.peer[i];
        uint32_t grant = peer->grant + 1, token = peer->token + 1;
        memset(peer, 0, sizeof *peer);
        peer->grant = grant;
        peer->token = token;
    }
    /* An offline editor retains its address for an explicit rejoin. Pending
     * writes and confirmations belong to the old connection. */
    ws_cursor_t cursor = ws.moving ? ws.next_cursor : ws.menu.cursor;
    uint8_t bank = ws.moving ? ws.next_bank : ws.bank;
    ws.moving = 0;
    memset(&ws.menu, 0, sizeof ws.menu);
    if (ui.menu == 4u) {
        ws.menu.cursor = cursor;
        ws.track = cursor.track;
        ws.bank = ws.panel_bank = bank;
    } else {
        ws.track = ws.bank = ws.panel_bank = 0;
    }
#if FELUCCA_HEADPHONE_AUDIO
    ws_knobs.active = ws_knobs.count = 0;
    ++ws_knobs.request;
    int guest_boundary = mode == WS_EDIT || ws.mode == WS_EDIT;
    midi_changing = mode != ws.mode || guest_boundary;
    replica_mode(mode);
#endif
#if WZ_WIFI_SESSION
    we_reset();                                         /* (bt_edit.c: unanswered edits belong to the old role) */
#endif
    ws.mode = mode;
#if FELUCCA_HEADPHONE_AUDIO
    ws_split_reset();
    /* Do not let a learned press, held MIDI effect or a guest's raw
     * channel queue leak across projects. Keep the host's external clock. */
    if (midi_changing) {
        fm1_irq_off();
        if (guest_boundary) midi_drop();
        ml_qr = ml_qw;
        ml_down = perf_mh = 0;
        perf_held = perf_kh;
        midi_refused = midi_changing = 0;
        fm1_irq_on();
    }
#endif
    ws_refresh();
}

static int ws_live(void) { return ble_fml_ready() && fml_linked(&bt_fml, fm1_ticks()); }

/* Called with audio interrupts off so a queued variation switch cannot split
 * the slot/variation read from the step data. A count of zero is read-only. */
static ws_view_t ws_read(uint8_t track, uint8_t bank)
{
    track_t *t = &trk[track];
    ws_view_t v = {track, bank, (uint8_t)(proj_loaded() + 1), var_cur, 0, 0};
    if (UI_RESTORING() || ui.confirm || chain_busy() || view_src(t))
        return v;
    v.count = (uint8_t)clamp(t->p[P_SLEN] - 16 * bank, 0, 16);
    for (unsigned i = 0; i < v.count; i++)
        v.mask |= (uint16_t)(t->step[bank * 16 + i].on << i);
    return v;
}

static int ws_same_bank(ws_view_t a, ws_view_t b)
{
    return a.track == b.track && a.bank == b.bank && a.slot == b.slot && a.variation == b.variation &&
           a.count == b.count;
}

static void ws_reply(ws_peer_t *peer, const uint8_t *p, int edit, uint8_t reply[16])
{
    peer->grant_cursor.section = WS_GRID;
    if (fm1_ms - peer->heard >= 1000u)
        peer->valid = 0;
    reply[0] = WS_STATE;
    reply[1] = p[1];
    reply[2] = p[2];
    uint32_t bits = edit ? p[11] | (uint32_t)p[12] << 8 : 0;
    fm1_irq_off();
    ws_view_t v = ws_read(p[1], p[2]);
#if FELUCCA_HEADPHONE_AUDIO
    if (edit && !ws_owned(v.track, peer == &ws.peer[0]))
        edit = 0;
#endif
    if (edit && peer->valid && fml_rd32(p + 7) == peer->token && ws_same_bank(v, peer->view) &&
        !((v.mask ^ peer->view.mask) & bits) && fm1_ms - peer->heard < 1000u && bits && !(bits >> v.count)) {
        ws.guarded = 1;
        for (unsigned i = 0; i < v.count; i++)
            if (bits & (1u << i))
                toggle_track_step(&trk[v.track], v.bank * 16u + i);
        ws.guarded = 0;
        v.mask ^= bits;
        peer->valid = 0;
        if (!mix_mode()) /* TRACKS already invalidates the edited row by step hash. */
            ui.force = 1;
    }
    fm1_irq_on();
    if (!peer->valid || !ws_same_bank(v, peer->view) || v.mask != peer->view.mask) {
        ++peer->token;
        peer->view = v;
    }
    peer->valid = 1;
    peer->heard = fm1_ms;
    memcpy(reply + 3, p + 3, 4);
    fml_wr32(reply + 7, peer->token);
    reply[11] = v.count;
    reply[12] = (uint8_t)v.mask;
    reply[13] = (uint8_t)(v.mask >> 8);
    reply[14] = v.slot;
    reply[15] = v.variation;
}

static void ws_grid_result(const uint8_t *p)
{
    if (p[1] != ws.track || p[2] != ws.bank || p[11] > 16 || fml_rd32(p + 3) != ws.request ||
        (ws.valid && (int32_t)(fml_rd32(p + 7) - ws.token) < 0))
        return;
    ws_view_t received = {p[1], p[2], p[14], p[15], p[11], (uint16_t)(p[12] | p[13] << 8)};
    uint16_t next = 0;
    if (ws.pending) {
        int changed = received.slot != ws.view.slot || received.variation != ws.view.variation ||
                      received.count != ws.view.count ||
                      ((received.mask ^ ws.view.mask ^ ws.pending) & (ws.pending | ws.queued_steps));
        ws.menu.status = changed ? WS_CHANGED : WS_OK;
        if (!changed)
            next = ws.queued_steps;
    }
    ws.view = received;
    ws.token = fml_rd32(p + 7);
    ws.heard = fm1_ms;
    ws.pending = ws.queued_steps = 0;
    ws.valid = 1;
    if (next) {
        ws_refresh();
        ws.pending = next;
    }
}

static void ws_receive(const uint8_t *p, uint32_t n)
{
#if FELUCCA_HEADPHONE_AUDIO && WZ_HANDOVER
    if (n == 20 && p[0] == WS_READ && p[1] == 255) {
        wh_receive(p);
        return;
    }
#endif
    if (!ws.mode || n < 3 || p[1] >= NTRK || p[2] >= NSTEP / 16 || !ws_live())
        return;
    if (ws.mode == WS_SHARE && song.g[G_CLOCK] != CLK_LINK) {
        if ((p[0] == WS_READ && n == 7) || (p[0] == WS_EDIT_STEPS && n == 13)) {
            uint8_t reply[16];
            ws_reply(&ws.peer[0], p, p[0] == WS_EDIT_STEPS, reply);
            ble_fml_send(reply, sizeof reply);
        }
    } else if (ws.mode == WS_EDIT && song.g[G_CLOCK] == CLK_LINK && p[0] == WS_STATE && n == 16)
        ws_grid_result(p);
}

#include "bt_session_menu.c"
#if FELUCCA_HEADPHONE_AUDIO
#include "bt_replica.c"
#include "bt_session_store.c"
#include "bt_session_file.c"
#endif

static void ws_finish_move(void)
{
    if (!ws.moving || ws.pending || ws.menu.op >= WS_TURN || ws.menu.queued) return;
    ws.menu.cursor = ws.next_cursor;
    ws.panel_bank = ws.next_bank;
    if (ui.menu == 4u) {
        ws.track = ws.next_cursor.track;
        ws.bank = ws.next_bank;
    }
    ws.moving = 0;
    ws_menu_reset();
    ui.force = 1;
}

static void ws_editor_frame(void)
{
#if FELUCCA_HEADPHONE_AUDIO
    if (ws.recovery_local && ui.menu == 4u) {
        ws_finish_move();
        ws_menu_frame();
        return;
    }
#endif
    if (!ws.mode)
        return;
    ws_finish_move();
    if (!ws_live() || ((ws.mode == WS_EDIT) != (song.g[G_CLOCK] == CLK_LINK))) {
        ws_mode(WS_OFF);
        return;
    }
#if FELUCCA_HEADPHONE_AUDIO
#if WZ_HANDOVER
    if (wh_waiting()) {
        /* A gesture made before the host snapshot is not a queued edit. */
        ws_knobs.active = ws_knobs.count = 0;
        if (ws.pending || ws.menu.op >= WS_TURN || ws.menu.queued) ws_menu_reset();
        return;
    }
#endif
    if (ws.mode == WS_EDIT && ws_knob_frame()) return;
    int menu_work = ws.menu.op >= WS_TURN || ws.menu.queued;
    if (ws.mode == WS_SHARE && ui.menu != 4u && !ws.pending && !menu_work) return;
    if (ws.menu.cursor.section && (ui.menu == 4u || menu_work)) {
#else
    if (ws.mode == WS_SHARE) return;
    if (ws.menu.cursor.section) {
#endif
        ws_menu_frame();
        return;
    }
    if ((ws.valid || ws.pending) && fm1_ms - ws.heard >= 1000u)
        ws_refresh();
    unsigned retry = 45u;
#if FELUCCA_HEADPHONE_AUDIO && WZ_WIFI_SESSION
    if (replica.valid == RP_BULK_FORMAT) retry = 24u;
#endif
    if (fm1_ms - ws.sent < (ws.pending || !ws.valid ? retry : 150u))
        return;
#if FELUCCA_HEADPHONE_AUDIO && WZ_WIFI_SESSION
    ws_knobs.repeat = 0; /* WS_READ and WS_EDIT_STEPS retire the native grant. */
#endif
    uint8_t msg[13] = {ws.pending ? WS_EDIT_STEPS : WS_READ, ws.track, ws.bank};
    fml_wr32(msg + 3, ws.request);
    fml_wr32(msg + 7, ws.token);
    msg[11] = (uint8_t)ws.pending;
    msg[12] = (uint8_t)(ws.pending >> 8);
#if FELUCCA_HEADPHONE_AUDIO
    if (ws.mode == WS_SHARE) {
        uint8_t reply[16];
        ws_reply(&ws.peer[1], msg, ws.pending != 0, reply);
        ws.sent = fm1_ms;
        ws_grid_result(reply);
        return;
    }
#endif
    if (ble_fml_send(msg, ws.pending ? 13 : 7)) ws.sent = fm1_ms;
}


static void ws_frame(void)
{
#if FELUCCA_HEADPHONE_AUDIO
    if (ws.mode == WS_SHARE) {
        /* Publish the new steps in this service pass, before background traffic. */
        if (!ws_file_active()) rp_host_frame();
#if WZ_WIFI_SESSION
        arp_host_frame();                               /* (bt_arp.c: the arps' chords again) */
#endif
        live_transmit();
    }
#endif
    ws_editor_frame();
#if WZ_WIFI_SESSION
    wz_sound_frame();
    if (ws.mode == WS_EDIT) we_guest_frame();          /* (bt_edit.c: the panel's edits, before the survey) */
#endif
#if FELUCCA_HEADPHONE_AUDIO
    if (ws.mode && ws_live() && !ws_file_frame() && ws.mode == WS_EDIT) rp_join_frame();
#if WZ_HANDOVER
    wh_frame();
#endif
    ss_recovery_tick();
#endif
}

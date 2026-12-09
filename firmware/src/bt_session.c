/* SPDX-License-Identifier: GPL-3.0-only */
/* The session host owns project storage. The headphone builds also replicate
 * musical state for local rendering; a guest edits through bt_edit.c's full
 * control on the normal pages. What remains of the shared editor here is the
 * guarded project page (SAVE, LOAD, CUE, SAVE GUEST, RECOVER, and the variation
 * cue) and the guest's sound load. A write spends its grant once, so a
 * delayed packet or a retry cannot apply twice.
 * All packet I/O runs on the main loop, outside the audio critical section. */
enum { WS_OFF, WS_SHARE, WS_EDIT };
enum { WS_READ = 'g' }; /* only the handover (bt_handover.c) still uses this tag */
enum { WS_QUERY = 'j', WS_RESULT = 'k' };
/* The query's section byte. The other sections of the old editor (0..7, 11..15) are gone. */
enum { WS_PRESET = 8, WS_VARIATION = 9, WS_PROJECT = 10 };
enum { WS_LABEL, WS_VALUE, WS_TURN, WS_APPLY };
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
    uint8_t status, op, labelled, valued, flags, done;
    char label[11], value[11];
} ws_menu_t;
/* The host validates each player's writes against that player's own last grant. */
typedef struct {
    ws_cursor_t grant_cursor;
    uint32_t grant, context, last_write, last_token, heard;
    uint8_t last_status;
} ws_peer_t;
#if WZ_WIFI_SESSION
/* A guest's sound load (wz_sounds.c): at most one granted request at a time, sent as a native query. */
static struct {
    uint32_t request, grant, started, sent;
    int16_t delta;
    uint8_t track, count, active;
} ws_load;
static int ws_load_frame(void);
static void ws_load_result(const uint8_t *p);
#endif
typedef struct {
    ws_cursor_t next_cursor;
    uint8_t moving;
#if FELUCCA_HEADPHONE_AUDIO
    ws_peer_t peer[2]; /* FM-Link guest and host panel */
#else
    ws_peer_t peer[1];
#endif
    uint32_t token, request, heard, sent;
    uint16_t pending;     /* (always 0: bt_replica.c's session_event still tests it, with track and bank) */
    uint8_t mode, track, bank;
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

/* A new request number retires every reply to the old one; the next frame sends at once. */
static void ws_refresh(void)
{
    ++ws.request;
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
        uint32_t grant = peer->grant + 1;
        memset(peer, 0, sizeof *peer);
        peer->grant = grant;
    }
    /* An offline editor retains its address for an explicit rejoin. Pending
     * writes and confirmations belong to the old connection. */
    ws_cursor_t cursor = ws.moving ? ws.next_cursor : ws.menu.cursor;
    ws.moving = 0;
    memset(&ws.menu, 0, sizeof ws.menu);
    if (ui.menu == 4u) ws.menu.cursor = cursor;
#if WZ_WIFI_SESSION
    ws_load.active = ws_load.count = 0;
    ++ws_load.request;
#endif
#if FELUCCA_HEADPHONE_AUDIO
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

/* 'g' with a track of 255 is the handover's (bt_handover.c). The old grid read, its reply and the step write that
 * shared the tag family ('g', 'v', 'e') are no longer sent or served. */
static void ws_receive(const uint8_t *p, uint32_t n)
{
#if FELUCCA_HEADPHONE_AUDIO && WZ_HANDOVER
    if (n == 20 && p[0] == WS_READ && p[1] == 255) wh_receive(p);
#else
    (void)p;
    (void)n;
#endif
}

#include "bt_session_menu.c"
#if FELUCCA_HEADPHONE_AUDIO
#include "bt_replica.c"
#include "bt_session_store.c"
#include "bt_session_file.c"
#endif

static void ws_finish_move(void)
{
    if (!ws.moving || ws.menu.op >= WS_TURN) return;
    ws.menu.cursor = ws.next_cursor;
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
        /* A gesture made before the host snapshot is not a queued request. */
#if WZ_WIFI_SESSION
        ws_load.active = ws_load.count = 0;
#endif
        if (ws.menu.op >= WS_TURN) ws_menu_reset();
        return;
    }
#endif
#if WZ_WIFI_SESSION
    if (ws.mode == WS_EDIT && ws_load_frame()) return;
#endif
    int menu_work = ws.menu.op >= WS_TURN;
    if (ws.menu.cursor.section && (ui.menu == 4u || menu_work))
        ws_menu_frame();
#else
    if (ws.mode == WS_EDIT && ws.menu.cursor.section)
        ws_menu_frame();
#endif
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

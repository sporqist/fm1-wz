/* SPDX-License-Identifier: GPL-3.0-only
 * FM-Link: 2026 DEADACTIVE
 * Drum machine fork: 2026 DEADACTIVE */
/* FELUCCA_BLE (felucca.c includes it after bt_midi.c): FM-Link's glue (felucca-ble's bt_fml.c; its
 * docs/superpowers/specs/2026-10-21-fm-link-design.md),
 * the engine (fmlink.c) with this FM-1's clock, sequencer and Bluetooth link. CLK INT leads, CLK LINK (G_CLOCK 4)
 * follows; CLK USB / TRS / BLE lead too, the external clock's Start / Stop and tempo passed on (bt_fml_adv: the
 * sequencer's advance by the clock).
 *   The audio ISR: bt_fml_block (seq.c events_block, before the transport's requests) with the tick its block is heard
 *   at (audio.c bt_fml_heard): the UI's PLAY / STOP in, what to act on out (a leader's PLAY with a follower linked: both
 *   start 80 ms later), the sequencer's advance (a follower: a sample more or less a block, held on the leader).
 *   The main loop: bt_fml_frame (core_ble_api.c bt_service): the role from CLK, the messages out; core_fml_rx: in (the
 *   follower's BPM set from the leader's at once, so the next block runs at it).
 * The engine's words are shared with the audio ISR: the main loop's calls run with interrupts off. */
#define BT_FML_C 1
#include "fmlink.c"
static fml_t bt_fml;
#if WZ_WIFI_SESSION
/* The global Q16 transport survives a rejoin and individual track wraps. */
static uint32_t wz_whole_beats(void) { return song.playing ? bt_fml.beats >> 16 : 0; }
#endif
#if FELUCCA_HEADPHONE_AUDIO
/* Light the first half of each quarter note, independent of track divisions. */
static int bt_play_pulse(void)
{
    return bt_fml.playing ? !(bt_fml.beats & 0x8000u) : !(trk[0].seq_cnt & 2u);
}
#endif
#if FELUCCA_HEADPHONE_AUDIO
/* A shared host appends its song flag to STATE. Consume an offer once so
 * leaving the guest panel keeps the clock-only link until the next offer. */
enum { BT_NO_OFFER, BT_OFFER, BT_OFFER_USED };
static uint8_t bt_offer, ws_offer_layout, bt_time_peer;
#if WZ_WIFI_SESSION
static uint8_t wz_peer_name;
static char wz_peer_label[NAME_LEN + 1u];
static uint32_t wz_label_at;
static uint8_t wz_announce_label;
#endif
enum { BT_TIME_ONLY = 64 };
/* A remembered guest relinked and waits for its host to share again (bt_page.c bt_session_rejoin): held quiet and
 * stopped, for at most BT_REJOIN_MS, then SOLO (its own transport on the host's clock). bt_rejoin_said: its PLAY
 * came while it waited. */
static volatile uint8_t bt_rejoin, bt_rejoin_said;
/* A local preference is sticky. The peer's request expires with its link.
 * Both sides keep their session identity for a later return to sharing. */
static int bt_time_only(void) { return (bt_st.r.set & BT_TIME_ONLY) || bt_time_peer; }
static void ws_split_reset(void);
#endif
#ifndef BT_FML_HEARD_AUDIO
static uint32_t bt_fml_heard;                        /* (the host tests: set by the test; the firmware: audio.c's, the
                                                      * tick the block being rendered is heard at) */
#endif
#define BT_FML_HEARD bt_fml_heard
#include "bt_session.c"
#if FELUCCA_HEADPHONE_AUDIO
#include "bt_split.c"
#if WZ_WIFI_SESSION
#include "bt_edit.c"                                 /* full control on the guest: EDIT / ACK */
#endif
#if WZ_HANDOVER
/* HELLO bits 2..3 carry observed sequencer state in Time Sync. Legacy
 * peers leave them zero. Never treat a transport hint as a command. */
static uint8_t ov_transport; /* 0 unknown, 1 stopped, 2 playing */
static uint32_t ov_transport_at;
#endif
#endif
static struct {
    uint8_t b[20], len;                              /* a message ble_fml_send had no room for: first, next pass */
    uint32_t ms;                                     /* when it was made: dropped 50 ms on (a stale time or state) */
    uint8_t said;                                    /* the peer announced (ui_message) while linked */
} bt_fo;

static uint32_t bt_fml_role(uint32_t clock)
{
    return clock == CLK_LINK ? FML_FOLLOWER : FML_LEADER;
}

/* the audio ISR, every block: the transport's request as FM-Link wants it, the sequencer's advance in *seq_n */
static void bt_fml_block(uint32_t n, uint32_t *seq_n)
{
    uint32_t bpm = (uint32_t)song.g[G_BPM], clock = (uint32_t)song.g[G_CLOCK];
#if FELUCCA_HEADPHONE_AUDIO
    bt_fml.shared = ws.mode != WS_OFF;
    live_block(BT_FML_HEARD, n);
    session_quiet = ws.mode == WS_EDIT;
#if WZ_WIFI_SESSION
    /* SOLO: a linked guest outside a session plays its own project on the host's clock (fmlink.c fml_t.solo). */
    bt_fml.solo = (uint8_t)(ws.mode == WS_OFF && !bt_time_only());
    unsigned waiting = bt_rejoin && !bt_time_only() && fml_linked(&bt_fml, BT_FML_HEARD);
#else
    unsigned waiting = !bt_time_only() && bt_st.r.rsv[1] == BT_SESSION_REMEMBERED && fml_linked(&bt_fml, BT_FML_HEARD);
#endif
    /* Do not let an early STATE play the guest's personal kit while the
     * remembered host is still reopening its shared project. */
    if (ws.mode == WS_OFF && clock == CLK_LINK && (ui.menu == 4u || waiting)) {
        session_quiet = 1;
        if (transport_req == 1 && waiting) bt_rejoin_said = 1;
        transport_req = song.playing ? 2 : 0;
        return;
    }
    if (ws.mode == WS_EDIT && (!replica.ready || !bt_fml.off_ok || !bt_fml.l_valid ||
        !fml_linked(&bt_fml, BT_FML_HEARD))) {
        transport_req = song.playing ? 2 : 0;
        bt_fml.playing = bt_fml.pending = replica.warming = replica.resume = 0;
        return;
    }
    if (ws.mode == WS_EDIT && replica.resume) {
        rp_resume_position();
        replica.resume = 0;
    }
    if (ws.mode == WS_EDIT && bt_fml.l_playing && !song.playing && !bt_fml.l_fresh) {
        transport_req = 0;
        bt_fml.pending = 0;
        return; /* Wait for a verified position, never restart the host. */
    }
    if (ws.mode == WS_EDIT) session_quiet = 0;
    if (ws.mode == WS_SHARE && bt_fml.role == FML_LEADER && live.epoch && fm1_ms - live.heard < 1500u) {
        if (transport_req == 2) replica.want_start = replica.release_start = 0;
        if (transport_req == 1 || transport_req == 3) {
            replica.want_start = transport_req;
            replica.release_start = 0;
            transport_req = 0;
        }
        if (replica.want_start && replica.release_start) {
            transport_req = replica.want_start;
            replica.want_start = replica.release_start = 0;
        }
    }
#endif
    if (bt_fml.role == FML_NONE || bt_fml.role != bt_fml_role(clock) || bt_fml.ext != (clock && clock != CLK_LINK))
        return;                                      /* (CLK changed: the main loop sets the engine up first) */
#if WZ_WIFI_SESSION
    unsigned old_run = bt_fml.run, old_playing = bt_fml.playing || bt_fml.pending;
#endif
    transport_req = (uint8_t)fml_block(&bt_fml, BT_FML_HEARD, n, bpm, bt_fml.ext ? beat_samples() : (uint32_t)FS * 60u / bpm,
                                       song.playing, transport_req, seq_n);
#if FELUCCA_HEADPHONE_AUDIO
#if WZ_WIFI_SESSION
    /* A stopped panel commits immediately. Retire the playing queue
     * in foreground first so an older turn cannot overwrite it. */
    if (ws.mode == WS_SHARE && transport_req == 2 && (live.count || live.pending))
        live.stopping = 1;
    if (ws.mode == WS_SHARE && live.scope &&
        (old_run != bt_fml.run || old_playing != (unsigned)(bt_fml.playing || bt_fml.pending)))
        live_boundary((live.scope + 1u) & 0xffffffu);
#endif
    if (ws.mode == WS_EDIT && replica.warming) {
        if (transport_req || !bt_fml.playing ||
            (!bt_fml.catchup && ((bt_fml.beats ^ bt_fml.last_beats) & FML_BAR)))
            replica.warming = 0;
        session_quiet = replica.warming || transport_req == 2;
    }
    if (ws.mode == WS_EDIT && transport_req == 1 && bt_fml.joined_beats) {
        bt_fml.playing = bt_fml.pending = 0;
        session_quiet = 1;
        transport_req = 0;
    }
    if (ws.mode == WS_EDIT && transport_req == 1 && replica.song_start && !rp_song_arm()) {
        transport_req = 0;
        bt_fml.playing = 0;
        session_quiet = 1;
    }
    if (transport_req == 1 && (ws.mode == WS_EDIT || (ws.mode == WS_SHARE && live.active))) {
        for (unsigned k = 0; k < NTRK; ++k) {
            track_t *t = &trk[k];
            drum_cut(t);
            t->dtail = 0;
            /* seq_start restarts HIT/PLAY LFOs and seeds their RNG. Give FREE
             * oscillators the same origin once per shared start, then let run. */
            for (unsigned l = 0; l < 2; ++l)
                if (t->p[(l ? P_LFO2 : P_LFO1) + LF_TRIG] == LT_FREE) {
                    memset(&t->lfo[l], 0, sizeof t->lfo[l]);
                    t->lfo[l].fresh = 1;
                    t->lon |= (uint8_t)(1u << l);
                }
        }
        dvage = 0;
    }
#endif
}

static uint32_t bt_fml_pulses;                       /* midi_clock.pulses at the last block */
/* the audio ISR, following an external clock (seq.c events_block, after the block's MIDI): its pulses this block */
static void bt_fml_adv(void)
{
    uint32_t k = midi_clock.pulses - bt_fml_pulses;
    bt_fml_pulses = midi_clock.pulses;
    if (bt_fml.ext && bt_fml.role == FML_LEADER && (uint32_t)song.g[G_CLOCK] && song.g[G_CLOCK] != (int16_t)CLK_LINK)
        fml_adv(&bt_fml, k, song.playing && !midi_clock.have_pulse);
}

static void bt_fml_frame(void);
#if FELUCCA_HEADPHONE_AUDIO
#include "bt_transport.c"
#endif

/* core_fml_rx (the BLE unit's ble_service): a message from the other FM-1 and the tick it came at */
static void bt_fml_rx(const uint8_t *p, uint32_t len, uint32_t t)
{
#if FELUCCA_HEADPHONE_AUDIO
#if WZ_WIFI_SESSION
    /* Every frame here came sealed from the bonded partner, so any of them
     * shows it is there. A host whose transmit queue is full of replica and
     * file replies (they go out from its receive handler, first) can starve
     * its PONG, TIME and STATE for more than FML_PEER_TICKS while it answers
     * every query. Counting only those, the guest called the link lost,
     * left the session (ws_editor_frame), put its own kit back and went on
     * following the clock with it, its PLAY and STOP no longer requests. */
    if (len && bt_fml.seen && (int32_t)(t - bt_fml.seen_at) > 0) bt_fml.seen_at = t;
    if (len && (p[0] == WZ_SOUND_REQ || p[0] == WZ_SOUND_LIST)) {
        wz_sound_rx(p, len);
        return;
    }
    if (len == NAME_LEN + 2 && p[0] == 0xe7 && p[1] == 1 && ws_live()) {
        for (unsigned i = 2; i < len; ++i)
            if (p[i] && (p[i] < 32 || p[i] > 126)) return;
        memcpy(wz_peer_label, p + 2, NAME_LEN);
        return;
    }
#endif
#if WZ_WIFI_SESSION
    live_settle();
    if (ws.mode == WS_SHARE && live.scope && live.project != ws_project_generation) {
        fm1_irq_off();
        live_project_sync();
        fm1_irq_on();
    }
    if (live.scope && len && ((p[0] == 'P' && len >= 10) || (p[0] == 'Q' && len >= 11))) {
        unsigned base = p[0] == 'P' ? 10 : 11;
        /* Keep the underlying clock probe even if its operation expired. */
        len = len == base + 4 && fml_rd32(p+base) == live_key() ? base : base - 1;
    }
#endif
    if (len == 10 && p[0] == 'P' && bt_fml.role == FML_LEADER)
        link_receive(p);
    if (len == 11 && p[0] == 'Q' && ctl.sent && p[10] == ctl.serial) {
        ctl.sent = 0;
        if (ctl.target && !ctl.play) ui_message(ctl.target == 1 ? "PLAY: HOST STARTS" : "STOP: HOST STOPS");
        if (ctl.turn || ctl.play) bt_fml.next_ping = fm1_ticks();
    }
    if (len && (p[0] == WS_FILE_GET || p[0] == WS_FILE_DATA)) {
        ws_file_rx(p, len);
        return;
    }
#if WZ_WIFI_SESSION
    if (len && (p[0] == WE_EDIT || p[0] == WE_ACK)) {
        /* The answer can fill the only slot: a due clock or shared start first, as for the replica below. */
        if (p[0] == WE_EDIT && ws.mode == WS_SHARE && bt_fml.role == FML_LEADER &&
            (bt_fml.announce || bt_fo.len || bt_fml.pong_due || fml_due(fm1_ticks(), bt_fml.next_state)))
            bt_fml_frame();
        we_rx(p, len);
        return;
    }
#endif
    if (len && p[0] >= RP_QUERY && p[0] <= RP_LAST) {
        /* A reply can fill the only available ATT slot. Send any due clock
         * or shared start first, even when the guest polls before our frame. */
        if (ws.mode == WS_SHARE && bt_fml.role == FML_LEADER &&
            (bt_fml.announce || bt_fo.len || bt_fml.pong_due || fml_due(fm1_ticks(), bt_fml.next_state)) &&
            (p[0] == RP_QUERY || p[0] == RP_GET))
            bt_fml_frame();
        if (!ws_file_active() || p[0] == RP_NOTE) replica_rx(p, len);
        return;
    }
#endif
    if (len && (p[0] == WS_QUERY || p[0] == WS_RESULT)) {
        ws_menu_receive(p, len);
        return;
    }
    if (len && (p[0] == WS_READ || p[0] == WS_STATE || p[0] == WS_EDIT_STEPS)) {
        ws_receive(p, len);
        return;
    }
    fm1_irq_off();
#if FELUCCA_HEADPHONE_AUDIO
    if (len == 10 && p[0] == 'T' && bt_fml.role == FML_FOLLOWER) tempo_receive(p, t);
#endif
#if WZ_WIFI_SESSION
    uint32_t scope = 0;
    if (ws.mode == WS_EDIT && live.scope && len && p[0] == 'S') {
        if (len != 20 || (p[16] & 7u) > 5) { fm1_irq_on(); return; }
        scope = ((fml_rd32(p+16) >> 3) - live.epoch) & 0x1fffffffu;
        if (!scope || scope > 0xffffffu || ((scope - live.scope) & 0xffffffu) >= 0x800000u) {
            fm1_irq_on();
            return;
        }
    }
#endif
    int accepted_state = fml_rx(&bt_fml, p, len, t);
#if FELUCCA_HEADPHONE_AUDIO
    if (len >= 3 && p[0] == 'H' && p[1] == 1) {
        unsigned flags = len == 4 ? p[3] : 0;
        bt_time_peer = !!(flags & BT_TIME_ONLY);
        align_peer = flags & 3u;
#if WZ_WIFI_SESSION
        wz_peer_name = ((flags >> 4) & 3u) | ((flags >> 5) & 4u);
#endif
#if WZ_HANDOVER
        ov_transport = (flags >> 2) & 3u;
        if (ov_transport == 3) ov_transport = 0;
        ov_transport_at = t;
#endif
    }
    if (accepted_state && len >= 16) {
        unsigned offer = len == 17 ? p[16] : 255u;
#if WZ_WIFI_SESSION
        /* An unjoined guest may have rebooted while its host stayed
         * linked. The layout is an offer, never permission to edit. */
        if (len == 20) offer = p[16] & 7u;
        if (scope) live_boundary(scope);
#endif
        if (offer > 5) bt_offer = BT_NO_OFFER;
        else {
            ws_offer_layout = offer >> 1;
            if (!bt_offer) bt_offer = BT_OFFER;
            if (ws.mode == WS_EDIT) {
                bt_offer = BT_OFFER_USED;
                replica.song_start = offer & 1u;
            }
        }
    }
#endif
    if (accepted_state && bt_fml.l_bpm >= GP[G_BPM].min && bt_fml.l_bpm <= GP[G_BPM].max)
        song.g[G_BPM] = bt_fml.l_bpm;               /* (CLK LINK: the leader's tempo) */
    fm1_irq_on();
#if FELUCCA_HEADPHONE_AUDIO
    if (ws.mode == WS_EDIT && ws_layout != ws_offer_layout)
        ws_split_reset();
#endif
}

/* the main loop (core_ble_api.c bt_service): the role from CLK, the messages out while linked */
static void bt_fml_frame(void)
{
    uint32_t clock = (uint32_t)song.g[G_CLOCK], role = bt_fml_role(clock), ext = clock && clock != CLK_LINK, len;
    int linked;
    if (role != bt_fml.role || ext != bt_fml.ext) {
#if FELUCCA_HEADPHONE_AUDIO
        bt_offer = BT_NO_OFFER;
        link_control_reset();
#endif
        fm1_irq_off();
        fml_init(&bt_fml, role);
        bt_fml.ext = (uint8_t)ext;
        fm1_irq_on();
        bt_fo.len = 0;
        bt_fo.said = 0;
    }
    if (bt_fml.msg_follow) {
        bt_fml.msg_follow = 0;
        ui_message("FOLLOWING LINK");                /* (a linked follower's own PLAY / STOP: the leader's count) */
    }
#if FELUCCA_HEADPHONE_AUDIO
    if (bt_rejoin_said) {
        bt_rejoin_said = 0;
        ui_message("REJOINING HOST");                /* (a remembered guest's PLAY while it waits for its host) */
    }
#endif
#if FELUCCA_HEADPHONE_AUDIO
    if (!ble_fml_ready() || !fml_linked(&bt_fml, fm1_ticks())) {
        /* Never mix the previous peer's clock samples or unacknowledged
         * transport with a new link, even if its address is unchanged. */
        align_peer = 0;
#if WZ_HANDOVER
        ov_transport = 0;
#endif
        if (bt_fo.said || bt_fml.seen) {
            fm1_irq_off();
            if (role == FML_FOLLOWER) {
                fml_init(&bt_fml, role);
            } else {
                bt_fml.seen = bt_fml.pong_due = 0;
                bt_fml.announce = 1;
            }
            fm1_irq_on();
            link_control_reset();
            bt_offer = bt_fo.len = bt_fo.said = 0;
            if (ws.mode) ui_message("RELINKING");
        }
    }
#endif
    if (!ble_fml_ready()) {                          /* (FM-Link's own link, or the device's) */
#if FELUCCA_HEADPHONE_AUDIO
        align_peer = bt_time_peer = bt_offer = BT_NO_OFFER;
        link_control_reset();
#endif
        bt_fo.len = 0;
        return;
    }
    if (bt_fo.len && fm1_ms - bt_fo.ms > 50u) {
#if FELUCCA_HEADPHONE_AUDIO
        /* A request's ping refused all along: the next one at once, not in 100..150 ms. */
        if (bt_fo.b[0] == 'P' && bt_fo.len >= 10 && ctl.sent) bt_fml.next_ping = fm1_ticks();
#endif
        bt_fo.len = 0;
    }
#if FELUCCA_HEADPHONE_AUDIO
    if (ctl.lost) {
        ctl.lost = 0;
        ui_message("HOST DID NOT ANSWER");
    }
#endif
    for (;;) {
        if (!bt_fo.len) {
            fm1_irq_off();
            len = fml_poll(&bt_fml, fm1_ticks(), bt_fo.b);
#if FELUCCA_HEADPHONE_AUDIO
            if (len == 6 && bt_fo.b[0] == 'P') len = link_ping(bt_fo.b);
            if (len == 5 && bt_fo.b[0] == 'T') len = tempo_beacon(bt_fo.b);
            if (len == 10 && bt_fo.b[0] == 'Q' && ctl.ack) bt_fo.b[len++] = ctl.ack;
#if WZ_WIFI_SESSION
            if (live.scope && ((len == 10 && bt_fo.b[0] == 'P') || (len == 11 && bt_fo.b[0] == 'Q'))) {
                fml_wr32(bt_fo.b + len, live_key());
                len += 4;
            }
#endif
            if (len == 3 && bt_fo.b[0] == 'H') {
                unsigned flags = (bt_st.r.set & BT_TIME_ONLY) | headphone_radio_has_media() | ((align_click & 1u) << 1);
#if WZ_HANDOVER
                if (bt_time_only()) flags |= (1u + !!song.playing) << 2;
#endif
#if WZ_WIFI_SESSION
                flags |= ((wz_pref.name & 3u) << 4) | ((wz_pref.name & 4u) << 5);
#endif
                if (flags) bt_fo.b[len++] = (uint8_t)flags;
            }
            if (len == 16 && bt_fo.b[0] == 'S') {
                /* Repeat the same start tick while it is still ahead. A lost
                 * notification must not defer it to the one-second beacon. */
                if (bt_fml.pending)
                    bt_fml.next_state -= FML_STATE_TICKS - 20u * FML_MS;
                if (ws.mode == WS_SHARE) {
                    bt_fo.b[2] |= (uint8_t)(bt_fml.run << 2);
                    bt_fo.b[len++] = (chain.armed || chain.running) | (ws_layout << 1);
#if WZ_WIFI_SESSION
                    if (live.scope) {
                        fml_wr32(bt_fo.b+16, bt_fo.b[16] | ((live.epoch + live.scope) << 3));
                        len = 20;
                    }
#endif
                }
            }
#endif
            fm1_irq_on();
            if (!len)
                break;
            bt_fo.len = (uint8_t)len;
            bt_fo.ms = fm1_ms;
        }
        if (!ble_fml_send(bt_fo.b, bt_fo.len))
            break;                                   /* no room (or not an FM-1): this one first, next pass */
        bt_fo.len = 0;
    }
    linked = fml_linked(&bt_fml, fm1_ticks());
    if (linked && !bt_fo.said && role != FML_NONE)
        ui_message(role == FML_LEADER ? "FM-LINK: LEADING" : "FM-LINK: FOLLOWING");
    bt_fo.said = (uint8_t)linked;
}

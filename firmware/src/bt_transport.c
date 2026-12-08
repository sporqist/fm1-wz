/* SPDX-License-Identifier: GPL-3.0-only */
/* Extend the existing clock PING/PONG with an optional operation and receipt.
 * One immutable operation in flight, one accumulated turn and desired
 * transport state behind it. A retry cannot toggle PLAY or add BPM twice.
 * Every ping repeats the operation until the receipt: on a radio whose transmit
 * queue is full most of the time a ping is often refused, held for 50 ms and
 * dropped (bt_fml_frame), so one second of pings may carry none. Give up only
 * after CTL_LIFE, and say so. */
enum { CTL_LIFE = 3000 };
static struct {
    uint32_t since;
#if WZ_WIFI_SESSION
    uint32_t scope;
#endif
    int16_t turn, delta;
    uint8_t play, target, sent, serial, ack, lost;
} ctl;

static void link_control_reset(void)
{
    /* Keep the serial. A relink only this unit noticed (the peer's frames
     * starved for 2 s) leaves the peer holding our last serial as answered,
     * and serials restarting at 1 would be dropped there as repeats. */
    uint8_t serial = ctl.serial;
    memset(&ctl, 0, sizeof ctl);
    ctl.serial = serial ? serial : (uint8_t)(fm1_ticks() | 1u);
    tempo_out = tempo_peer = (tempo_sweep_t){0};
}

static void tempo_note(int delta, int remote)
{
    if (!delta || bt_fml.role != FML_LEADER || !ws_live() ||
        (!bt_time_only() && !(ws.mode == WS_SHARE && live.active))) return;
    tempo_sweep_t *s = remote ? &tempo_peer : &tempo_out;
    s->delta = (int16_t)clamp(tempo_delta(s) + delta, -999, 999);
    if (remote && !tempo_visible()) s->delta = 0;
    s->at = fm1_ms;
    if (!++s->serial) ++s->serial;
    if (!remote) bt_fml.next_ping = fm1_ticks();
}

/* The optional TIME suffix repeats an absolute gesture total. Repeated
 * beacons repair loss without extending the gesture's lifetime. */
static unsigned tempo_beacon(uint8_t *p)
{
    int d = tempo_delta(&tempo_out);
    if (!tempo_out.serial || fm1_ms - tempo_out.at >= 1200u) return 5;
    p[5] = (uint8_t)tempo_out.serial;
    p[6] = tempo_out.serial >> 8;
    p[7] = (uint8_t)d;
    p[8] = (uint16_t)d >> 8;
    p[9] = (uint8_t)((fm1_ms - tempo_out.at) / 5u);
    return 10;
}

static void tempo_receive(const uint8_t *p, uint32_t t)
{
    unsigned serial = p[5] | p[6] << 8;
    int total = (int16_t)(p[7] | p[8] << 8);
    if (!serial || p[9] >= 240 || total < -999 || total > 999 ||
        (tempo_peer.serial && (int16_t)(serial - tempo_peer.serial) <= 0) ||
        (bt_fml.down_n && t - bt_fml.time_rx < FML_PEER_TICKS &&
         (int32_t)(fml_rd32(p+1) - bt_fml.time_sent) <= 0)) return;
    tempo_peer.serial = (uint16_t)serial;
    tempo_peer.at = fm1_ms - p[9] * 5u;
    tempo_peer.delta = bt_fml.off_ok && tempo_visible() &&
        (bt_time_only() || (ws.mode == WS_EDIT && replica.ready)) ? (int16_t)total : 0;
}

static int link_control(int delta)
{
    if (song.g[G_CLOCK] != CLK_LINK) {
        if (!delta && !song.g[G_CLOCK] && (bt_fml.pending || replica.want_start || transport_req == 1)) {
            transport_req = 2;
            return 1;
        }
        return 0;
    }
    if (!ws_live() || (!bt_time_only() && ws.mode != WS_EDIT)) return 0;
    if (!bt_fml.off_ok || (ws.mode == WS_EDIT && !replica.ready)) {
        ui_message("SYNCING");
        return 1;
    }
#if WZ_WIFI_SESSION
    if (ctl.scope != live_key()) {
        ctl.sent = ctl.turn = ctl.play = ctl.target = 0;
        ctl.scope = live_key();
    }
#endif
    if (delta) {
        ctl.turn = (int16_t)clamp(ctl.turn + delta, -200, 200);
        ui.bpm_t = 40;
    } else {
        /* A receipt may precede the scheduled start announcement. */
        unsigned active = bt_fml.l_playing ? 1 : 2;
        if (ctl.target && (ctl.sent || fm1_ms - ctl.since < 150u)) active = ctl.target;
        if (ctl.play) active = ctl.play;
        ctl.play = 3 - active;
        ui_message(ctl.play == 1 ? "PLAY: ASKING HOST" : "STOP: ASKING HOST");
    }
    ctl.since = fm1_ms;
    bt_fml.next_ping = fm1_ticks();
    return 1;
}

static unsigned link_ping(uint8_t *p)
{
#if WZ_WIFI_SESSION
    if (ctl.scope != live_key()) ctl.sent = ctl.turn = ctl.play = ctl.target = 0;
#endif
    if (fm1_ms - ctl.since >= CTL_LIFE || (!bt_time_only() && ws.mode != WS_EDIT)) {
        /* No receipt in time (bt_fml_frame tells the player), unless the
         * transport the leader announces shows the request took effect. */
        unsigned now = bt_fml.l_playing ? 1 : 2;
        if (fm1_ms - ctl.since >= CTL_LIFE && (ctl.turn || (ctl.sent && ctl.delta) ||
            (ctl.play && ctl.play != now) || (ctl.sent && ctl.target && ctl.target != now))) ctl.lost = 1;
        ctl.sent = ctl.play = ctl.turn = 0;
    }
    if (!ctl.sent) {
        if (!ctl.turn && !ctl.play) return 6;
        ctl.sent = 1;
        if (!++ctl.serial) ++ctl.serial;
        ctl.target = ctl.play;
        ctl.delta = ctl.turn;
        ctl.play = ctl.turn = 0;
    }
    p[6] = ctl.serial;
    p[7] = ctl.target;
    p[8] = (uint8_t)ctl.delta;
    p[9] = (uint16_t)ctl.delta >> 8;
    return 10;
}

static void link_receive(const uint8_t *p)
{
    /* The link is in order and the follower repeats one serial until our
     * receipt, so only that serial is a repeat. Its serial may be behind ours
     * after a relink we did not see (link_control_reset). */
    if (!p[6] || p[6] == ctl.ack) return;
    if (song.g[G_CLOCK] || safe_start || UI_RESTORING() || !ws_live() ||
        (!bt_time_only() && !(ws.mode == WS_SHARE && live.active))) return;
    int delta = (int16_t)(p[8] | p[9] << 8);
    if (p[7] > 2 || delta < -200 || delta > 200) return;
    if (delta && tempo_turn(delta, 1) < 0) return;
    if (p[7] == 2 || (p[7] == 1 && !transport_busy() && !chain_busy() && !bt_fml.pending && !replica.want_start))
        transport_req = p[7];
    ctl.ack = p[6];
}

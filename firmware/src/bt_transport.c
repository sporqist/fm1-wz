/* SPDX-License-Identifier: GPL-3.0-only */
/* Extend the existing clock PING/PONG with an optional operation and receipt.
 * One immutable operation in flight, one accumulated turn and desired
 * transport state behind it. A retry cannot toggle PLAY or add BPM twice. */
static struct {
    uint32_t since;
    int16_t turn, delta;
    uint8_t play, target, sent, serial, ack;
} ctl;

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
    if (delta) {
        ctl.turn = (int16_t)clamp(ctl.turn + delta, -200, 200);
        ui.bpm_t = 40;
    } else {
        /* A receipt may precede the scheduled start announcement. */
        unsigned active = bt_fml.l_playing ? 1 : 2;
        if (ctl.target && (ctl.sent || fm1_ms - ctl.since < 150u)) active = ctl.target;
        if (ctl.play) active = ctl.play;
        ctl.play = 3 - active;
    }
    ctl.since = fm1_ms;
    bt_fml.next_ping = fm1_ticks();
    return 1;
}

static unsigned link_ping(uint8_t *p)
{
    if (fm1_ms - ctl.since >= 1000u || (!bt_time_only() && ws.mode != WS_EDIT))
        ctl.sent = ctl.play = ctl.turn = 0;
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
    if (!p[6] || (ctl.ack && (int8_t)(p[6] - ctl.ack) <= 0)) return;
    if (song.g[G_CLOCK] || safe_start || UI_RESTORING() || !ws_live() ||
        (!bt_time_only() && !(ws.mode == WS_SHARE && live.active))) return;
    int delta = (int16_t)(p[8] | p[9] << 8);
    if (p[7] > 2 || delta < -200 || delta > 200) return;
    if (delta && tempo_turn(delta) < 0) return;
    if (p[7] == 2 || (p[7] == 1 && !transport_busy() && !chain_busy() && !bt_fml.pending && !replica.want_start))
        transport_req = p[7];
    ctl.ack = p[6];
}

/* SPDX-License-Identifier: GPL-3.0-only */
/* Optional main-loop extension. Old hosts and guests reject the reserved
 * track number before looking at a grid request. No audio or project state. */
enum { WH_IDLE, WH_OUT, WH_IN, WH_ACCEPT, WH_COMMIT, WH_ACK, WH_SYNC, WH_CANCEL };
enum { WH_HELLO, WH_STATE, WH_OFFER, WH_YES, WH_NO, WH_ASSIGN, WH_SEEN, WH_FOCUS };
enum { WH_RETRY = 90, WH_EXPIRE = 12000, WH_FRESH = 1300, WH_NONE = 255 };
static struct {
    uint32_t epoch, rev, at, sent, started, activity, heard, focus_sent;
    uint16_t id, serial, seen, focus, focus_seen, hello;
    uint8_t phase, mask, track, ready, capable, applied, require_state, reply;
    uint8_t peer[7], peer_ok, resume, resume_layout;
    uint8_t local_track, local_param, dirty, other_track, other_param;
} wh;

static unsigned wh_group(void) { return ws_layout == 1 ? 15u : 240u; }

static void wh_phase(unsigned phase)
{
    wh.phase = (uint8_t)phase;
    wh.sent = fm1_ms - WH_RETRY;
    wh.started = fm1_ms;
    ui.force = 1;
}

static void wh_clear_presence(void)
{
    wh.other_track = WH_NONE;
    wh.dirty = 0;
    wh.focus_seen = wh.focus = 0;
}

static void wh_reset(unsigned old_layout)
{
    /* Only the same host and the same authenticated peer may resume a
     * non-default allocation. A layout change or explicit Leave discards it. */
    if (!ws.mode) wh.require_state = !ws_live() && wh.capable;
    else if (wh.capable) wh.require_state = 1;
    if (!ws.mode && old_layout && wh.peer_ok && !ws_live()) {
        wh.resume = wh.mask;
        wh.resume_layout = (uint8_t)old_layout;
    } else if (ws.mode != WS_SHARE) {
        wh.resume = 0;
    }
    uint8_t id[7];
    wh.peer_ok = ws.mode == WS_SHARE && ble_fml_peer(id);
    wh.mask = (uint8_t)wh_group();
    if (wh.peer_ok) {
        if (wh.resume && ws_layout == wh.resume_layout && !memcmp(id, wh.peer, sizeof id))
            wh.mask = wh.resume;
        memcpy(wh.peer, id, sizeof id);
    }
    if (ws.mode) wh.resume = 0;
    ++wh.rev;
    wh.ready = wh.capable = wh.applied = wh.reply = 0;
    wh.epoch = wh.seen = 0;
    ++wh.hello;
    wh_clear_presence();
    wh_phase(ws.mode == WS_EDIT ? WH_SYNC : WH_IDLE);
}

static int ws_handover_ready(void)
{
    return ws_layout && wh.ready && wh.capable && wh.phase == WH_IDLE && ws_live() &&
           !ws_file_active() && (ws.mode == WS_SHARE ? live.active : replica.ready && bt_fml.off_ok);
}

static void ws_presence_note(unsigned track, unsigned param)
{
    if (!ws.mode || track >= NTRK || (param >= P_COUNT && param != WH_NONE)) return;
    wh.local_track = (uint8_t)track;
    wh.local_param = (uint8_t)param;
    wh.dirty = 1;
    wh.activity = fm1_ms;
}

static int ws_partner_track(void)
{
    return ws.mode && wh.other_track < NTRK && fm1_ms - wh.heard < WH_FRESH && ws_live()
               ? wh.other_track : -1;
}

static unsigned ws_partner_param(void) { return ws_partner_track() < 0 ? WH_NONE : wh.other_param; }

static int ws_handover_start(unsigned track)
{
    if (track >= NTRK || !ws_handover_ready()) return 0;
    unsigned mask = wh.mask ^ (1u << track);
    if (!mask || mask == 255) return 0; /* every panel needs a selectable track */
    wh.track = (uint8_t)track;
    wh.serial += 2;
    if (!wh.serial) wh.serial = 2;
    wh.id = wh.serial | (ws.mode == WS_SHARE);
    wh.at = fm1_ticks() + (ws.mode == WS_EDIT ? (uint32_t)bt_fml.off : 0u) + WH_EXPIRE * FML_MS;
    wh_phase(WH_OUT);
    return 1;
}

static void wh_commit(void)
{
    wh.at = fm1_ticks() + 140u * FML_MS;
    wh.applied = 0;
    wh_phase(WH_COMMIT);
}

static int ws_handover_answer(int accept)
{
    if (wh.phase != WH_IN || !ws_live() || fm1_ms - wh.started >= WH_EXPIRE) return 0;
    if (!accept) {
        wh_phase(WH_CANCEL);
    }
    else if (ws.mode == WS_SHARE) wh_commit();
    else wh_phase(WH_ACCEPT);
    return 1;
}

/* Wire: g,FF, version|layout|sender, op, guest epoch, assignment revision,
 * host tick, host mask, track, serial lo/hi. FOCUS uses tick byte 0 for the
 * parameter. Only the host can publish an assignment. */
static int wh_send(unsigned op)
{
    unsigned assign = op == WH_ASSIGN && !wh.applied;
    uint16_t serial = op == WH_FOCUS ? (uint16_t)(wh.focus + 1u) :
                      op == WH_HELLO || op == WH_STATE ? wh.hello : wh.id;
    uint8_t p[20] = {WS_READ, WH_NONE, 0xd0 | ws_layout | ((ws.mode == WS_EDIT) << 2), (uint8_t)op};
    fml_wr32(p + 4, wh.epoch);
    fml_wr32(p + 8, wh.rev + assign);
    fml_wr32(p + 12, op == WH_FOCUS ? wh.local_param : wh.at);
    p[16] = wh.mask ^ (assign ? 1u << wh.track : 0u);
    p[17] = op == WH_FOCUS ? wh.local_track : wh.track;
    p[18] = (uint8_t)serial;
    p[19] = (uint8_t)(serial >> 8);
    return ble_fml_send(p, sizeof p);
}

static void wh_receive(const uint8_t *p)
{
    int host = ws.mode == WS_SHARE;
    unsigned op = p[3], mask = p[16], track = p[17];
    uint16_t id = p[18] | (uint16_t)p[19] << 8;
    uint32_t rev = fml_rd32(p + 8);
    if (!ws.mode || !ws_live() || !wh.epoch || wh.epoch != live.epoch || fml_rd32(p+4) != wh.epoch ||
        p[2] != (0xd0 | ws_layout | (host << 2)) || !mask || mask == 255 || track >= NTRK)
        return;
    if (host && op == WH_HELLO) {
        /* A duplicated discovery must never cancel an unrelated offer. */
        if (wh.capable && (int16_t)(id - wh.hello) < 0) return;
        if (wh.applied && wh.phase == WH_COMMIT && wh.hello != id) wh_phase(WH_IDLE);
        wh.hello = id;
        wh.capable = wh.reply = 1;
        return;
    }
    if (!host && op == WH_STATE && id == wh.hello && (wh.phase == WH_SYNC || !wh.capable || wh.phase == WH_ACK)) {
        if (wh.phase == WH_ACK && (rev != wh.rev || mask != wh.mask)) return;
        wh.capable = wh.ready = 1;
        wh.rev = rev;
        if (wh.mask != mask) {
            wh.mask = (uint8_t)mask;
            ws_split_invalidate(NTRK);
        }
        wh_phase(WH_IDLE);
        return;
    }
    if (!wh.ready || !wh.capable) return;
    if (!host && op == WH_ASSIGN && ws_layout) {
        if (rev == wh.rev && mask == wh.mask && wh.phase == WH_ACK) {
            wh.sent = fm1_ms - WH_RETRY;
        } else if (rev == wh.rev + 1u && mask == (wh.mask ^ (1u << track)) &&
                   (wh.phase == WH_OUT || wh.phase == WH_ACCEPT) &&
                   id == wh.id && track == wh.track &&
                   (int32_t)(fml_rd32(p+12) - fm1_ticks() - (uint32_t)bt_fml.off) <= (int32_t)(500u * FML_MS)) {
            wh.track = (uint8_t)track;
            wh.id = id;
            wh.at = fml_rd32(p+12);
            wh.applied = 0;
            wh_phase(WH_COMMIT);
        } else if (rev == wh.rev + 1u && wh.phase != WH_COMMIT && wh.phase != WH_SYNC) {
            /* After a long one-way stall the pending offer may have timed out.
             * Ask for a fresh challenged snapshot instead of reviving it. */
            ++wh.hello;
            wh.ready = 0;
            wh_phase(WH_SYNC);
        }
        return;
    }
    if (rev != wh.rev || mask != wh.mask) return;
    if (op == WH_FOCUS) {
        if ((p[12] < P_COUNT || p[12] == WH_NONE) && (int16_t)(id - wh.focus_seen) > 0) {
            wh.focus_seen = id;
            wh.other_track = (uint8_t)track;
            wh.other_param = p[12];
            wh.heard = fm1_ms;
        }
        return;
    }
    if (!ws_layout || !id) return;
    if (op == WH_OFFER && (id & 1u) != (unsigned)host && (int16_t)(id - wh.seen) > 0) {
        int32_t remaining = (int32_t)(fml_rd32(p+12) - fm1_ticks() - (host ? 0u : (uint32_t)bt_fml.off));
        if (remaining <= 0 || remaining > (int32_t)((WH_EXPIRE + 500u) * FML_MS)) return;
        if (!host && wh.phase == WH_ACK) wh_phase(WH_IDLE); /* new host offer confirms the assignment */
        wh.seen = id;
        /* A crossing pair resolves in favour of the host's proposal. */
        if (wh.phase != WH_IDLE && !(wh.phase == WH_OUT && !host)) return;
        unsigned next = mask ^ (1u << track);
        if (!next || next == 255) return;
        wh.id = id;
        wh.track = (uint8_t)track;
        wh_phase(WH_IN);
        if ((unsigned)remaining < WH_EXPIRE * FML_MS)
            wh.started -= WH_EXPIRE - (unsigned)remaining / FML_MS;
    } else if (id == wh.id && track == wh.track) {
        if (op == WH_YES && host && wh.phase == WH_OUT && fm1_ms - wh.started < WH_EXPIRE)
            wh_commit();
        if (op == WH_NO && (wh.phase == WH_OUT || wh.phase == WH_IN || wh.phase == WH_ACCEPT))
            wh_phase(WH_IDLE);
        if (op == WH_SEEN && host && (wh.phase == WH_IDLE || (wh.phase == WH_COMMIT && wh.applied))) {
            wh.reply = 1;
            if (wh.phase == WH_COMMIT) wh_phase(WH_IDLE);
        }
    }
}

static void wh_frame(void)
{
    int host = ws.mode == WS_SHARE;
    if (!ws.mode || !ws_live() || !live.epoch) return;
    if (live.epoch != wh.epoch) {
        wh.epoch = live.epoch;
        wh.ready = wh.capable = wh.reply = 0;
        wh.seen = 0;
        wh.serial = 0;
        wh_clear_presence();
        wh_phase(host ? WH_IDLE : WH_SYNC);
    }
    if (wh.other_track != WH_NONE && fm1_ms - wh.heard >= WH_FRESH)
        wh.other_track = WH_NONE;
    if (wh.phase == WH_COMMIT && !wh.applied) {
        uint32_t now = fm1_ticks() + (host ? 0u : (uint32_t)bt_fml.off);
        if ((int32_t)(now - wh.at) >= 0) {
            wh.mask ^= (uint8_t)(1u << wh.track);
            ++wh.rev;
            wh.applied = 1;
            ws_split_invalidate(wh.track);
            if (!host) wh_phase(WH_ACK);
        }
    }
    uint32_t age = fm1_ms - wh.started;
    if (age >= WH_EXPIRE && (wh.phase == WH_OUT || wh.phase == WH_IN || wh.phase == WH_ACCEPT)) {
        wh_phase(WH_CANCEL);
    }
    if (wh.phase == WH_CANCEL && fm1_ms - wh.started >= 600u) wh_phase(WH_IDLE);
    if (wh.phase == WH_SYNC && !host && !wh.capable && !wh.require_state && age >= 1200u)
        wh.ready = 1; /* legacy host: retain standard group behaviour */
    if (ws_file_active()) return;
    if (host && wh.reply && wh.phase != WH_COMMIT) {
        if (wh_send(WH_STATE)) {
            wh.ready = 1;
            wh.reply = 0;
        }
        return;
    }
    if (wh.phase == WH_IDLE || wh.phase == WH_IN) {
        if (wh.capable && wh.dirty && fm1_ms - wh.activity < WH_FRESH &&
            fm1_ms - wh.focus_sent >= 120u && wh_send(WH_FOCUS)) {
            wh.dirty = 0;
            ++wh.focus;
            wh.focus_sent = fm1_ms;
        }
        return;
    }
    if (wh.phase == WH_COMMIT && !host) return;
    if (fm1_ms - wh.sent < (wh.phase == WH_SYNC && !host && wh.ready ? 1000u : WH_RETRY)) return;
    unsigned op = wh.phase == WH_OUT ? WH_OFFER : wh.phase == WH_ACCEPT ? WH_YES :
                  wh.phase == WH_COMMIT ? WH_ASSIGN : wh.phase == WH_ACK ? WH_SEEN :
                  wh.phase == WH_CANCEL ? WH_NO : WH_HELLO;
    if (wh_send(op)) wh.sent = fm1_ms;
}

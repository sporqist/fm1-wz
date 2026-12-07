/* SPDX-License-Identifier: GPL-3.0-only */
/* Session overview. Browsing never changes song.sel, steals focus on receipt,
 * or sends a handover until its own confirmation edge. */
#define WZ_OVERVIEW_INCLUDED 1
static struct {
    uint32_t epoch, rev;
    uint16_t id;
    uint8_t track, review;
} ov;

static void overview_open(void)
{
    ov.track = song.sel;
    ov.review = 0;
    ui.force = 1;
}

static int overview_can(unsigned t)
{
    unsigned next = wh.mask ^ (1u << t);
    return ws_handover_ready() && next && next != 255;
}

static void overview_input(uint32_t pressed)
{
    int back = (pressed >> panel.btn[B_OCTDN]) & 1u, ok = (pressed >> panel.btn[B_OCTUP]) & 1u;
    int delta = panel_enc(EN_SELECT);
    if ((pressed >> panel.btn[B_PLAY]) & 1u) {
        play_press();
        return;
    }
    if (ov.review) {
        /* A new proposal, role or session must not inherit an open dialog. */
        int valid = ov.epoch == wh.epoch && ov.rev == wh.rev &&
            (ov.review == 2 ? wh.phase == WH_IN && ov.id == wh.id && wh.track == ov.track && ws_live()
                            : overview_can(ov.track));
        if (valid && !back && !ok) return;
        if (valid && ov.review == 2) ws_handover_answer(!back);
        else if (valid && !back) ws_handover_start(ov.track);
        ov.review = 0;
        return;
    }
    if (back) {
        wz_back();
        return;
    }
    if (delta) ov.track = (uint8_t)clamp((int)ov.track + delta, 0, NTRK - 1);
    if (!ok || !ws.mode || !ws_layout || !ws_live()) return;
    if (wh.phase == WH_IN) {
        ov.review = 2;
        ov.track = wh.track;
    } else if (overview_can(ov.track)) ov.review = 1;
    ov.id = wh.id;
    ov.epoch = wh.epoch;
    ov.rev = wh.rev;
}

static const char *overview_sound(unsigned t, char *name)
{
    /* A peer's user-preset slot can name a different patch on this unit. */
    if (trk[t].pre < PRE_NFACT) {
        preset_name_of(preset_of(&trk[t]), name);
        if (*name != '-') return name;
    }
    return N_MODEL[(unsigned)trk[t].p[P_MODEL] % NMODELS];
}

static void overview_draw(void)
{
    int time = bt_time_only(), linked = ws_live(), guest = bt_fml.role == FML_FOLLOWER;
    int session = ws.mode && !time, split = session && ws_layout;
    int synced = linked && (time ? !guest || bt_fml.off_ok :
                  session && (guest ? replica.ready && bt_fml.off_ok : live.active));
    int incoming = split && linked && wh.phase == WH_IN;
    int pending = split && wh.phase != WH_IDLE && wh.phase != WH_SYNC && wh.phase != WH_CANCEL;
    int partner = session ? ws_partner_track() : -1;
    unsigned param = ws_partner_param();
    const char *action = !split ? "" : incoming ? "REVIEW" : pending ? "PENDING" :
        !wh.capable ? "FIXED" : !ws_handover_ready() ? "WAIT" : !overview_can(ov.track) ? "KEEP ONE" :
        !ws_local_track(ov.track) ? "REQUEST" : ((wh_group() >> ov.track) & 1u) == (unsigned)guest ? "RETURN" : "OFFER";
    const char *status = !linked ? "OFFLINE" : synced ? "SYNCED" : "LINKING";
    const char *layout = time ? "TIME SYNC" : !session ? "LOCAL" : split ? "SPLIT" : "SHARED";
    const char *names[] = {wz_player_name(guest), wz_player_name(!guest)};
    uint16_t alt = multicolour ? accents->secondary : C_INK;
    uint16_t cue = multicolour ? accents->caution : C_INK;
    uint32_t state[] = {guest, session, time, split, wh.mask, wh.ready};
    uint32_t base = bt_hash(2166136261u, state, sizeof state);
    uint32_t head = str_hash(str_hash(str_hash(base, status), names[0]), names[1]);
    unsigned transport = linked && fm1_ticks() - ov_transport_at < 3u * FML_HELLO_TICKS ? ov_transport : 0;
    if (time) head ^= (transport << 1) | !!song.playing;
    static uint32_t drawn[6];
    for (unsigned i = 0; i < 6; ++i) {
        int y = i ? 68 + ((int)i - 1) * 28 : 0;
        uint32_t h = head;
        if (i == 5) {
            uint32_t fields[] = {ov.track, ov.review, wh.phase, wh.track, partner, param, trk[ov.track].pre,
                                 trk[ov.track].p[P_MODEL], partner < 0 ? 0 : trk[partner].p[P_MODEL]};
            h = bt_hash(str_hash(ov.review ? head : base, action), fields, sizeof fields);
        } else if (i) {
            unsigned t = i - 1, u = t + 4;
            uint32_t fields[] = {trk[t].pre, trk[t].p[P_MODEL], trk[u].pre, trk[u].p[P_MODEL],
                                 t == ov.track, u == ov.track, (int)t == partner, (int)u == partner};
            h = bt_hash(base, fields, sizeof fields);
        }
        if (!ui.force && h == drawn[i]) continue;
        drawn[i] = h;
        cv_begin_at(240, !i ? 68 : i == 5 ? 60 : 28, y, C_BG);
        char b[20], name[9];
        if (!i) {
            cv_ink(0, 0, 240, 19);
            md_bg(5, 4, layout);
            md_bg(235 - md_width(status), 4, status);
            for (int j = 0; j < 2; j++) {
                int row = 26 + 20 * j, remote = guest != j;
                md_label(6, row, j ? "B" : "A", remote ? alt : C_INK);
                md_ink(23, row, j ? "GUEST" : "HOST");
                md_fit(b, names[j], sizeof b, 95);
                md_ink(82, row, b);
                unsigned run = remote ? transport : 1 + !!song.playing;
                const char *tag = time ? run == 2 ? "PLAY" : run ? "STOP" : "--" : remote ? "PEER" : "YOU";
                md_label(235 - md_width(tag), row, tag, remote ? alt : C_INK);
            }
        } else if (i < 5) {
            for (unsigned col = 0; col < 2; ++col) {
                unsigned t = i - 1 + col * 4;
                int x = 3 + col * 120;
                uint16_t c = track_ink(t);
                if (t == ov.track) cv_frame(x, 1, 114, 25, c);
                char num[] = {(char)('1' + t), 0};
                md_label(x + 5, 8, num, c);
                const char *owner = !session ? (guest ? "B" : "A") : !split ? "AB" :
                                    !wh.ready && guest ? "?" : ws_owned(t, 0) ? "A" : "B";
                md_label(x + 18, 8, owner, alt);
                int off = split || !session ? 33 : 42;
                md_fit(b, overview_sound(t, name), sizeof b, 110 - off);
                md_ink(x + off, 8, b);
                if ((int)t == partner) {
                    cv_rect(x + 104, 2, 9, 3, cue);
                    cv_rect(x + 110, 2, 3, 6, cue);
                }
            }
        } else {
            unsigned t = pending ? wh.track : ov.track;
            char num[] = {'T', (char)('1' + t), 0};
            cv_rect(4, 2, 232, 1, alt);
            int x;
            md_label(6, 10, num, track_ink(t));
            md_fit(b, overview_sound(t, name), sizeof b, 112);
            md_ink(30, 10, b);
            if (ov.review) action = ws_local_track(t) ? "GIVE?" : "TAKE?";
            if (*action) md_label(235 - md_width(action), 10, action, cue);
            if (ov.review) {
                x = md_label(6, 27, ws_local_track(t) ? "TO" : "FROM", cue);
                md_fit(b, names[!guest], sizeof b, 185);
                md_ink(x + 5, 27, b);
            } else if (incoming) {
                md_label(6, 27, "PARTNER PROPOSAL", cue);
            } else if (partner >= 0) {
                num[1] = (char)('1' + partner);
                x = md_label(6, 27, "PEER", cue);
                x = md_ink(x + 5, 27, num);
                if (param < P_COUNT) {
                    const char *label = param_label(track_desc(&trk[partner], param));
                    if (label) md_ink(x + 5, 27, label);
                }
            } else md_label(6, 27, time || !session ? (guest ? "B  YOUR TRACKS" : "A  YOUR TRACKS") : "SELECT TRACK", alt);
            md_ink(6, 45, ov.review == 2 ? "OCT- DECLINE  OCT+ ACCEPT" :
                          ov.review ? "OCT- CANCEL  OCT+ SEND" : incoming ? "OCT- BACK  OCT+ REVIEW" :
                          overview_can(ov.track) ? "OCT- BACK  OCT+ TRACK" : "OCT- BACK");
        }
        cv_blit(0, y);
    }
}

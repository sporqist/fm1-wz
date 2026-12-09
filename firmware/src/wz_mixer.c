/* SPDX-License-Identifier: GPL-3.0-only */
/* Eight independently cached strips. Sampling and resetting peaks is the
 * only part that runs with the audio interrupt masked. */
static struct {
    uint32_t sig[10], peak_at[8], hot_at[8], clip_at[2], last;
    uint8_t level[8], peak[8], hot, clip, selected;
    int16_t gain, pan;
} desk;

static void desk_open(void)
{
    memset(&desk, 0, sizeof desk);
    desk.selected = song.sel;
    (void)master_meter_take();
    fm1_irq_off();
    for (unsigned i = 0; i < 8; i++) trk[i].peak = 0;
    fm1_irq_on();
}

static void desk_input(uint32_t pressed)
{
    if (pressed & (1u << panel.btn[B_OCTDN])) { wz_back(); return; }
    if (pressed & (1u << panel.btn[B_PLAY])) play_press();
    unsigned i = desk.selected = row_turn(desk.selected, panel_enc(EN_SELECT), 8);
    if (!ws_local_track(i)) return;
    if (song.sel != i) {
        unsigned force = ui.force;
        track_select(i);
        ui.force = force; /* Desk signatures include the selected track. */
    }
    for (unsigned k = 0; k < 2; k++) {
        int delta = panel_enc(EN_K1 + k);
        if (!delta) continue;
        unsigned id = k ? P_PAN : P_LEVEL;
        delta = accel(EN_K1 + k, delta, TP[id].max - TP[id].min);
#if WZ_HANDOVER
        ws_presence_note(i, id);
#endif
        if (ws_guest_active() && !ws_full_control()) {
            if (replica.ready && ws_live()) ws_native_knob(k ? 3 : 1, delta);
            continue;
        }
        if (!k && session_value(LIVE_KNOB, i, P_MUTE, trk[i].p[P_MUTE])) {
            if (!session_control(LIVE_KNOB, i, P_MUTE, 0, 0)) trk[i].p[P_MUTE] = 0;
            continue;
        }
        int base = session_value(LIVE_KNOB, i, id, motion_rest(i, id));
        int v = clamp(base + delta, TP[id].min, TP[id].max);
        if (!session_control(LIVE_KNOB, i, id, v, (song.rec >> i) & 1u)) {
            trk[i].p[id] = (int16_t)v;
            motion_capture(&trk[i], id);
        }
        ml_knob(i, id);
    }
}

static void desk_draw(void)
{
    int32_t peaks[8];
    uint32_t now = fm1_ms;
    unsigned decay = (now - desk.last) / 24u;
    if (decay) desk.last = now;
    master_meter_t meter = master_meter_take();
    fm1_irq_off();
    for (unsigned i = 0; i < 8; i++) { peaks[i] = trk[i].peak; trk[i].peak = 0; }
    fm1_irq_on();
    uint16_t alert = multicolour ? accents->error : C_INK;
    for (unsigned i = 0; i < 8; i++) {
        if (peaks[i] > 32767) { desk.hot |= 1u << i; desk.hot_at[i] = now; }
        else if (now - desk.hot_at[i] >= 900u) desk.hot &= ~(1u << i);
        int h = meter_px(peaks[i] > 32767 ? 32767 : peaks[i]) * 2;
        if (desk.level[i] > decay + (unsigned)h) h = desk.level[i] - decay;
        desk.level[i] = h;
        if (h > desk.peak[i] || now - desk.peak_at[i] >= 650u) {
            desk.peak_at[i] = now;
            desk.peak[i] = h;
        }
        int level = trk[i].p[P_LEVEL], mute = trk_silent(&trk[i]), selected = desk.selected == i;
        int hot = (desk.hot >> i) & 1u;
        unsigned partner = 0;
#if WZ_HANDOVER
        partner = (int)i == ws_partner_track();
#endif
        unsigned motion = motion_moved(i, P_LEVEL) || motion_moved(i, P_PAN);
        unsigned locked = lock_held(i, P_LEVEL) || lock_held(i, P_PAN);
        unsigned phase = motion ? (now / 120u) & 3u : 0;
        uint32_t sig = level | h << 7 | desk.peak[i] << 14 | mute << 21 | selected << 22 |
            hot << 23 | partner << 24 | motion << 25 | locked << 26 | phase << 27 | !ws_local_track(i) << 29;
        if (desk.sig[i] == sig && !ui.force) continue;
        uint32_t delta = sig ^ desk.sig[i];
        desk.sig[i] = sig;
        /* Restrict moving meters/faders to their own columns. A change
         * to selection, ownership or alert state still repaints the strip. */
        const unsigned bars = 0x1fff80u; /* 7-bit height and peak */
        if (ui.force || (delta & ~(bars | 127u | 1u << 25 | 3u << 27)))
            cv_begin(30, 120, C_BG);
        else if (!(delta & ~bars)) {
            int old = ((sig ^ delta) >> 7) & 127;
            int lo = old < h ? old : h, hi = old < h ? h : old;
            if (delta >> 14) {
                int marker = ((sig ^ delta) >> 14) & 127;
                if (marker > hi) hi = marker;
                if (desk.peak[i] > hi) hi = desk.peak[i];
                if (marker < lo) lo = marker;
                if (desk.peak[i] < lo) lo = desk.peak[i];
            }
            cv_begin_win(4, 101 - hi, 13, hi - lo + 1, 20, C_BG);
        } else {
            unsigned x = delta & bars ? 4 : 18;
            cv_begin_win(x, 32, 28 - x, 71, 20, C_BG);
        }
        uint16_t ink = track_ink(i);
        char num[2] = {'1' + i, 0};
        cv_rect(2, 2, 26, 15, ink);
        md_bg(5, 5, num);
        if (hot) md_bg(17, 5, "!");
        if (selected) cv_frame(0, 0, 30, 120, C_INK);
        if (partner) md_label(18, 20, "P", panel_cyan());
        if (locked) md_label(5, 20, "L", ink);
        cv_frame(5, 32, 11, 70, ink);
        if (h) cv_rect(6, 101 - h, 9, h, ink);
        if (desk.peak[i]) cv_ink(4, 101 - desk.peak[i], 13, 1);
        cv_ink(22, 33, 1, 68);
        cv_rect(18, 98 - level * 65 / 127, 9, 4, ink);
        if (motion) for (unsigned y = 33 + phase; y <= 101; y += 4) cv_ink(26, y, 2, 2);
        if (mute) md_label(11, 106, "M", alert);
        else if (!ws_local_track(i)) md_ink(7, 106, "RO");
        cv_blit(i * 30, 20);
        ble_headphone_render_yield();
    }
    unsigned l = meter_px(meter.l) * 3, r = meter_px(meter.r) * 3, loss = meter.reduction * 50u / 32768u;
    for (unsigned i = 0; i < 2; i++) {
        if ((meter.clip >> i) & 1u) { desk.clip_at[i] = now; desk.clip |= 1u << i; }
        else if (now - desk.clip_at[i] >= 1000u) desk.clip &= ~(1u << i);
    }
    uint32_t master = l | r << 7 | loss << 14 | desk.clip << 20 | fx_peak_guard << 22 | song.playing << 23;
    uint32_t delta = master ^ desk.sig[8];
    desk.sig[8] = master;
    if (ui.force || (delta & (3u << 22))) {
        cv_begin(240, 20, panel_cyan());
        md_bg(6, 5, "MIXER");
        md_bg(72, 5, song.playing ? "PLAY" : "STOP");
        md_bg(139, 5, fx_peak_guard ? "PEAK GUARD" : "CLASSIC");
        cv_blit(0, 0);
    }
    if (ui.force || (delta & (3u << 20))) {
        cv_begin(240, 38, C_BG);
        md_ink(4, 5, "L"); md_ink(4, 21, "R");
        for (unsigned i = 0; i < 2; i++) {
            unsigned x = i ? r : l;
            cv_frame(17, 5 + i*16, 104, 10, C_INK);
            if (x) cv_rect(18, 6 + i*16, x, 8, panel_cyan());
            if ((desk.clip >> i) & 1u) md_label(126, 5 + i*16, "CLIP", alert);
        }
        md_ink(173, 5, "REDUCE");
        cv_frame(173, 21, 52, 10, C_INK);
        if (loss) cv_rect(174, 22, loss, 8, panel_pink());
        cv_blit(0, 140);
    } else {
        /* Interior runs of the three master bars have a flat background.
         * Their frames, labels and clip holds are outside these windows. */
        for (unsigned i = 0; i < 3; ++i) {
            unsigned end = i == 2 ? loss : i ? r : l;
            unsigned old = ((master ^ delta) >> (7*i)) & (i == 2 ? 63 : 127);
            if (old == end) continue;
            unsigned x = old < end ? old : end;
            cv_begin(old < end ? end - old : old - end, 8,
                     old > end ? C_BG : i == 2 ? panel_pink() : panel_cyan());
            cv_blit((i == 2 ? 174 : 18) + x, i ? 162 : 146);
        }
    }
    unsigned t = desk.selected;
    int level = trk[t].p[P_LEVEL], pan = trk[t].p[P_PAN];
    uint32_t detail[] = {t, trk[t].pre, trk[t].p[P_MODEL], ws_local_track(t), trk_silent(&trk[t])};
    uint32_t sig = bt_hash(0, detail, sizeof detail);
    int title = ui.force || sig != desk.sig[9];
    desk.sig[9] = sig;
    char name[32], b[20];
    if (title) {
        if (ui.force) cv_begin(240, 62, C_BG);
        else cv_begin_win(0, 5, 240, 10, 178, C_BG);
        const char *label = N_MODEL[(unsigned)trk[t].p[P_MODEL] % NMODELS];
        if (trk[t].pre < PRE_NFACT) { preset_name_of(preset_of(&trk[t]), name); if (*name != '-') label = name; }
        md_fit(b, label, sizeof b, 142);
        md_label(6, 5, b, track_ink(t));
        if (!ws_local_track(t)) md_ink(158, 5, "READ ONLY");
        else if (trk_silent(&trk[t])) md_ink(181, 5, "MUTED");
        if (ui.force) {
            md_ink(6, 24, "K1 LVL");
            md_ink(126, 24, "K2 PAN");
            md_label(6, 45, "SEL TRACK    OCT- BACK", panel_cyan());
        } else cv_blit(0, 178);
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (!ui.force && (i ? pan == desk.pan : level == desk.gain)) continue;
        unsigned x = i ? 192 : 72;
        if (!ui.force) cv_begin_win(x, 24, 40, 10, 178, C_BG);
        fmt_int(b, i ? pan : level);
        md_ink(x, 24, b);
        if (!ui.force) cv_blit(0, 178);
    }
    if (ui.force) cv_blit(0, 178);
    desk.gain = level;
    desk.pan = pan;
}

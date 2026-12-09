/* SPDX-License-Identifier: GPL-3.0-only */
/* Included after the session editor. The only audition destination is the
 * headphone tap after USB capture and before the DAC delay line. */
#define WZ_AUDITION_INCLUDED 1
static volatile unsigned audition_left;
static int32_t wz_monitor[2 * CTL] __attribute__((section(".pool")));

static void wz_audition_stop(void) { audition_left = 0; }

static int wz_room(unsigned model)
{
    track_t *t;
    dvoice_t *v;
    unsigned weight = DMODELS[model % NMODELS].weight;
    return song.cpu_q8 < 166 && dv_oldest(&t, &v) + (weight ? weight : 1u) <= DRUM_MAXV;
}

static int wz_audition(const int16_t *params)
{
    wz_audition_stop();
    if (!headphone_radio_has_media() || !wz_room(params[P_MODEL])) return 0;
#ifndef UI_NO_DRAW
    vg.sig = vg.run = 0;
#endif
    vg_patch(params, 82);
    if (!vg_trk.v[0].active) return 0;
    audition_left = FS / 2u;
    return 1;
}

static const int32_t *wz_private_mix(const int32_t *out, unsigned n)
{
    if (!audition_left) return out;
    int32_t b[CTL];
    if (n > CTL || !headphone_radio_has_media() || !wz_room(vg_trk.model) || !vg_render(b, n)) {
        wz_audition_stop();
        return out;
    }
    for (unsigned i = 0; i < n; ++i) {
        int32_t dry = clamp(b[i], -32768, 32767) * (int32_t)song.master_q12 >> 14;
        if (audition_left < 128) dry = dry * (int32_t)audition_left >> 7;
        if (audition_left) --audition_left;
        for (unsigned c = i * 2; c < i * 2 + 2; ++c)
            wz_monitor[c] = clamp(out[c] + dry, -32768, 32767);
    }
    return wz_monitor;
}

/* A catalogue is keyed by guest epoch, track and request number. USER
 * metadata belongs to the host. Never install it in the guest's bank. */
enum { SO_STAGE = 64, SO_WIDE = 128, SO_SAMPLE = 512 };
typedef struct {
    uint32_t stamp, source;
    uint16_t key, playing;
    uint8_t edited, model[PRE_NUSER];
    upr_slot_t user;
} so_list_t;
_Static_assert(sizeof(so_list_t) <= WZ_FILE_BYTES && PRE_NID < SO_SAMPLE, "sound catalogue");
static struct {
    so_list_t list;
    uint32_t epoch, sent, since, original, confirm, touched;
    uint16_t wanted, seq, cursor, active, submitted;
    uint8_t track, role, open, preview, filter, known, applying, edited, action, manage, listen, committing;
    int16_t first;
    const char *notice;
    uint8_t dirty;
} so;
static struct {
    uint32_t key, epoch, sent, since, stamp;
    unsigned track, state, guest;
    upr_slot_t user;
    uint16_t seq;
} staging;

static unsigned so_key(unsigned id)
{
    if (id == PRE_NONE) return PRE_NONE;
    return id >= SO_SAMPLE ? 0xa000u + id - SO_SAMPLE : preset_rec_enc(id);
}
static unsigned so_id(unsigned key)
{
    if (key == PRE_NONE) return PRE_NONE;
    return key >= 0xa000u && key < 0xa000u + SMP_NALL * SMP_SLOT_N ?
           SO_SAMPLE + key - 0xa000u : preset_rec_dec(key);
}
static unsigned so_set(unsigned id) { return (id - SO_SAMPLE) / SMP_SLOT_N; }
static unsigned so_slot(unsigned id) { return (id - SO_SAMPLE) % SMP_SLOT_N; }
static int so_user(unsigned id) { return id >= PRE_NFACT && id < PRE_NID; }
static int so_sample(unsigned id) { return id >= SO_SAMPLE && id < SO_SAMPLE + SMP_NALL * SMP_SLOT_N; }

static uint32_t wz_sound_stamp(unsigned k, unsigned id)
{
    uint32_t h = trk[k].pre + ((unsigned)(proj_loaded() + 1) << 16) + ((unsigned)var_cur << 24);
    for (unsigned i = 0; i < P_COUNT; ++i)
        if (PRE_SOUND(i) || i == P_MODEL) h = (h ^ (uint16_t)motion_rest(k, i)) * 16777619u;
    for (unsigned i = 0; i < UPR_NFX; ++i)
        h = (h ^ (uint16_t)motion_rest(k, UPR_FX[i])) * 16777619u;
    if (id < PRE_NID) h ^= so_key(id) * 16777619u;
    if (so_user(id)) h ^= proj_hash(&upr.s[id - PRE_NFACT], sizeof(upr_slot_t));
    return h;
}

static int so_ok(unsigned k, unsigned id)
{
    preset_t p;
    if (so_sample(id))
        return trk[k].p[P_MODEL] == DM_SMPL && so_slot(id) < smp_slot_count(so_set(id));
    return id < PRE_NID && preset_ok(&trk[k], id, &p);
}

/* Apply one immutable patch at the scheduled block. Never swap a guest
 * USER record into upr, even temporarily. */
static void wz_sound_play(unsigned k, uint32_t key)
{
    if (!staging.state || key != staging.key || staging.track != k || staging.epoch != live.epoch) return;
    track_t *t = &trk[k];
    unsigned id = so_id((uint16_t)key);
    staging.state = 0;
    if (so_sample(id)) {
        if (!so_ok(k, id)) return;
        t->p[P_E4] = (int16_t)so_set(id);
        t->p[P_E5] = (int16_t)SMP_SLOT_V(so_slot(id));
        preset_touch(t);
    } else {
        preset_t p;
        const upr_slot_t *u = &staging.user;
        if (so_user(id)) {
            p.model = u->model;
            for (unsigned i = 0; i < 8; ++i) p.k[i] = (int8_t)upr_knob(u, i);
        } else if (!preset_get(id, &p)) return;
        if (p.model != t->model) wz_transition(t);
        preset_apply(t, &p, so_user(id) ? PRE_NONE : id);
        if (so_user(id)) {
            t->pre = ws.mode == WS_EDIT ? PRE_NONE : (uint16_t)id;
            if (p.model == DM_SMPL) senv_put(t->p, upr_env(u));
        }
    }
    motion_rebase(k);
    if (so_user(id) && staging.user.used == UPR_USED) preset_fx_put(t, staging.user.f);
    if (so.track == k) {
        if (!so_sample(id)) so.active = (uint16_t)id;
        so.edited = t->pre_ed;
        if (so.submitted == id) so.applying = so.committing = 0;
        if (ws.mode == WS_EDIT) {
            ++so.seq;
            so.list.key = PRE_NONE;
            so.sent = fm1_ms - 50;
        }
        if (so.open) so.dirty = 1;
        else ui.force = 1;
    }
}

static int wz_sound_load(unsigned k, unsigned id, int remote)
{
    if (staging.state || !so_ok(k, id) || !ws_owned(k, remote) || ws_file_active()) return 0;
    if (ws.mode == WS_SHARE && (!live.active || fm1_ms - live.heard > 1500u)) return 0;
    staging.track = k;
    staging.guest = remote;
    staging.epoch = live.epoch;
    staging.key = ((uint32_t)++staging.seq << 16) | so_key(id);
    staging.stamp = wz_sound_stamp(k, id);
    if (so_user(id)) staging.user = upr.s[id - PRE_NFACT];
    else memset(&staging.user, 0, sizeof staging.user);
    staging.since = fm1_ms;
    staging.sent = fm1_ms - 100;
    staging.state = 1;
    if (ws.mode != WS_SHARE) {
        fm1_irq_off();
        wz_sound_play(k, staging.key);
        fm1_irq_on();
    }
    return 1;
}

static unsigned so_read16(const uint8_t *p) { return p[0] | ((unsigned)p[1] << 8); }
static void so_write16(uint8_t *p, unsigned n) { p[0] = (uint8_t)n; p[1] = (uint8_t)(n >> 8); }
static void so_header(uint8_t *p, unsigned tag, unsigned flags, unsigned serial)
{
    p[0] = (uint8_t)tag;
    p[1] = (uint8_t)flags;
    fml_wr32(p + 2, live.epoch);
    so_write16(p + 6, serial);
}
static void so_select(int change);
static void so_listen(void);
static void so_fail(const char *msg)
{
    if (so.committing && so.open) {
        so.preview = 1;
        so.committing = so.confirm = 0;
        so.list.key = PRE_NONE;
        ++so.seq;
    }
    so.notice = msg;
    if (!so.open) ui_message(msg);
    so.action = so.applying = so.listen = 0;
    if (so.open) so.dirty = 1;
    else ui.force = 1;
}
static void wz_sound_rx(const uint8_t *p, unsigned n)
{
    if (n < 8 || !ws_live() || !live.epoch || fml_rd32(p + 2) != live.epoch || ws_file_active()) return;
    unsigned k = p[1] & 63u, serial = so_read16(p + 6);
    if (k >= NTRK) return;
    if (ws.mode == WS_SHARE && p[0] == WZ_SOUND_REQ) {
        if (p[1] & SO_STAGE) {
            if (n != 8 || staging.state != 1 || staging.seq != serial || staging.track != k ||
                staging.epoch != live.epoch || !ws_owned(k, staging.guest) ||
                wz_sound_stamp(k, so_id((uint16_t)staging.key)) != staging.stamp) return;
            fm1_irq_off();
            if (!live.pending && live.count < LIVE_COUNT &&
                session_enqueue(LIVE_SOUND, k, 0, 0, staging.key) > 0) staging.state = 2;
            fm1_irq_on();
            return;
        }
        if (n != 10 || !ws_owned(k, 1)) return;
        uint8_t head[8];
        so_header(head, WZ_SOUND_LIST, SO_WIDE | k, serial);
        unsigned id = so_id(so_read16(p + 8));
        so_list_t list = {0};
        list.stamp = wz_sound_stamp(k, id);
        list.source = wz_sound_stamp(k, PRE_NONE);
        list.key = (uint16_t)so_read16(p + 8);
        list.playing = (uint16_t)preset_rec_enc(preset_of(&trk[k]));
        list.edited = trk[k].pre_ed;
        for (unsigned i = 0; i < PRE_NUSER; ++i)
            list.model[i] = upr_used(i) ? upr.s[i].model : 255;
        if (so_user(id)) list.user = upr.s[id - PRE_NFACT];
        wz_wifi_file_send(head, (const uint8_t *)&list, sizeof list);
        return;
    }
    if (ws.mode != WS_EDIT || !replica.ready || p[0] != WZ_SOUND_LIST || !(p[1] & SO_WIDE)) return;
    if (p[1] & SO_STAGE) {
        if (n != 10 + sizeof(upr_slot_t)) return;
        unsigned id = so_id(so_read16(p + 8));
        if (id >= PRE_NID && !so_sample(id)) return;
        if (staging.epoch == live.epoch && (int16_t)(serial - staging.seq) < 0) return;
        if (so_user(id) && (p[11] >= NMODELS || (p[10] != UPR_USED && p[10] != (UPR_USED | UPR_VOICE)))) return;
        if ((so_sample(id) && !so_ok(k, id)) ||
            (so_user(id) && p[11] == DM_SMPL && (p[16] >= SMP_NALL || !smp_slot_count(p[16])))) {
            if (so.applying && so.track == k) so_fail("MISSING SAMPLE");
            return;
        }
        if (staging.epoch != live.epoch || serial != staging.seq) {
            staging.epoch = live.epoch;
            staging.seq = (uint16_t)serial;
            staging.key = serial << 16 | so_read16(p + 8);
            staging.track = k;
            staging.state = 2;
            staging.since = fm1_ms;
            memcpy(&staging.user, p + 10, sizeof staging.user);
        }
        uint8_t ack[8];
        so_header(ack, WZ_SOUND_REQ, SO_STAGE | k, serial);
        ble_fml_send(ack, sizeof ack);
        return;
    }
    if ((!so.open && !so.first && !so.action) || n != 8 + sizeof so.list || so.seq != serial || so.track != k ||
        so.epoch != live.epoch || so.applying) return;
    memcpy(&so.list, p + 8, sizeof so.list);
    so.active = (uint16_t)preset_rec_dec(so.list.playing);
    so.edited = so.list.edited;
    so.touched = fm1_ms;
    ++so.seq; /* a delayed duplicate cannot re-arm preview or replace newer metadata */
    if (!so.known) {
        so.known = 1;
        so.original = so.list.source;
        so.cursor = so.active;
        so_select(so.first);
    } else if (so.listen && so.list.key == so_key(so.cursor)) so_listen();
    so.dirty = 1;
}

static int wz_sound_grant(const uint8_t *p)
{
    if (p[19] != 0x57 || fml_rd32(p + 10) != so.list.stamp) {
        so_fail("PATCH CHANGED - RETRY");
        return 0;
    }
    return 1;
}

static void wz_sound_result(const uint8_t *p)
{
    if (p[19] != 0x57 || !ws_load.grant || (p[9] & 0x70)) so_fail("CHECK SOUND / RETRY");
}

/* The guest's one outstanding load (ws_load): a native query for a grant on the host's current sound, then the turn
 * carrying the sound id. The reply carries the host's patch stamp and is correlated by the request number. A load the
 * host may have applied is never replayed with a new grant. */
static void ws_load_finish(void) { ws_load.count = ws_load.active = 0; }

static void ws_load_result(const uint8_t *p)
{
    if (!ws_load.active || fml_rd32(p + 1) != ws_load.request) return;
    if (!ws_load.grant && (p[9] & WS_CAN_TURN)) {
        if (!wz_sound_grant(p)) { ws_load_finish(); return; }
        ws_load.grant = fml_rd32(p + 5);
        ++ws_load.request;
        ws_load.sent = fm1_ms - 150u;
    } else {
        wz_sound_result(p);
        ws_load_finish();
    }
}

static int ws_load_frame(void)
{
    if (!ws_load.count) return 0;
    if (!ws_load.active) {
        if (ws.menu.op >= WS_TURN) return 0;
        ++ws_load.request;
        ws_load.active = 1;
        ws_load.grant = 0;
        ws_load.started = fm1_ms;
        ws_load.sent = fm1_ms - 150u;
    }
    if (fm1_ms - ws_load.started >= 1800u) {
        ui_message("CHECK SOUND / RETRY");
        ws_load_finish();
        return 0;
    }
    if (fm1_ms - ws_load.sent >= (replica.valid == RP_BULK_FORMAT ? 24u : 45u)) {
        uint8_t p[16] = {WS_QUERY, ws_load.track, WS_PRESET, 2, 1};
        fml_wr32(p + 5, ws_load.request);
        fml_wr32(p + 9, ws_load.grant);
        p[13] = ws_load.grant ? WS_TURN : WS_VALUE;
        p[14] = (uint8_t)ws_load.delta;
        p[15] = (uint8_t)((uint16_t)ws_load.delta >> 8);
        if (ble_fml_send(p, sizeof p)) ws_load.sent = fm1_ms;
    }
    return 1;
}

static void wz_sound_frame(void)
{
    if (staging.state) {
        if (staging.epoch != live.epoch || fm1_ms - staging.since >= 1200u || !ws.mode) {
            staging.state = 0;
            if (so.applying) so_fail("SOUND LINK TIMEOUT");
        } else if (staging.state == 1 && ws.mode == WS_SHARE && fm1_ms - staging.sent >= 32u) {
            uint8_t head[8], patch[2 + sizeof staging.user];
            so_header(head, WZ_SOUND_LIST, SO_WIDE | SO_STAGE | staging.track, staging.seq);
            so_write16(patch, staging.key);
            memcpy(patch + 2, &staging.user, sizeof staging.user);
            if (wz_wifi_file_send(head, patch, sizeof patch)) staging.sent = fm1_ms;
        }
    }
    if (!so.open && !so.action && !so.applying && !so.first) return;
    if (so.role != ws.mode || (so.role && (!ws_live() || so.epoch != live.epoch || !ws_local_track(so.track)))) {
        wz_audition_stop();
        ui.pr.lst = so.open = so.first = 0;
        song.seq_mode = seq_mode_now();
        so_fail("TRACK REASSIGNED");
        ui_message("SESSION / TRACK CHANGED");
        return;
    }
    if (so.applying) {
        if (fm1_ms - so.since >= 1800u) so_fail("SOUND LINK TIMEOUT");
        return;
    }
    if (so.role == WS_EDIT && (!so.known || so.list.key != so_key(so.cursor) || fm1_ms - so.touched >= 360u)) {
        if (fm1_ms - so.sent >= 40u) {
            uint8_t req[10];
            so_header(req, WZ_SOUND_REQ, so.track, so.seq);
            so_write16(req + 8, so.known ? so_key(so.cursor) : PRE_NONE);
            if (ble_fml_send(req, sizeof req)) so.sent = fm1_ms;
        }
        if (fm1_ms - so.touched > 1500u && !so.notice) { so.first = 0; so_fail("UPDATE BOTH DEVICES"); }
        return;
    }
    if (!so.action || staging.state || ws_load.count) return;
    if (so.committing && so.original != (so.role == WS_EDIT ? so.list.source : wz_sound_stamp(so.track, PRE_NONE))) {
        so_fail("PATCH CHANGED - RETRY");
        return;
    }
    so.submitted = so.wanted;
    so.applying = 1;
    so.since = fm1_ms;
    so.action = 0;
    if (so.role == WS_EDIT) {
        ws_load.track = so.track;
        ws_load.delta = (int16_t)(WZ_SOUND_ID + so.submitted);
        ws_load.count = 1;
    } else if (!wz_sound_load(so.track, so.submitted, 0)) so_fail("SOUND UNAVAILABLE");
}

static unsigned so_model(unsigned id)
{
    if (so_sample(id)) return DM_SMPL;
    if (id < PRE_NFACT) return preset_factory_model(id);
    if (!so_user(id)) return 255;
    unsigned i = id - PRE_NFACT;
    return so.role == WS_EDIT ? so.list.model[i] : upr_used(i) ? upr.s[i].model : 255;
}

static int so_available(unsigned id)
{
    if (so_sample(id)) return so_ok(so.track, id);
    unsigned m = so_model(id);
    return m < NMODELS && (m != DM_ACID || acid_tracks(&trk[so.track]) < ACID_MAXTRK);
}

static void so_listen(void)
{
    unsigned id = so.cursor;
    wz_audition_stop();
    if (!so_available(id)) { so_fail("EMPTY OR VOICE LIMIT"); return; }
    if (so_user(id) && so.role == WS_EDIT && so.list.key != so_key(id)) {
        so.listen = 1;
        return;
    }
    so.listen = 0;
    int16_t params[P_COUNT];
    memcpy(params, trk[so.track].p, sizeof params);
    if (so_sample(id)) {
        params[P_E4] = (int16_t)so_set(id);
        params[P_E5] = (int16_t)SMP_SLOT_V(so_slot(id));
    } else {
        unsigned m = so_model(id);
        params[P_MODEL] = (int16_t)m;
        const upr_slot_t *u = so_user(id) ? (so.role == WS_EDIT ? &so.list.user : &upr.s[id - PRE_NFACT]) : 0;
        preset_t p;
        if (!u && !preset_get(id, &p)) return;
        for (unsigned i = 0; i < 8; ++i)
            params[P_E0 + i] = (int16_t)knob_in(model_edit(&DMODELS[m], i), u ? upr_knob(u, i) : p.k[i]);
        if (m == DM_SMPL) senv_put(params, u ? upr_env(u) : 0u);
    }
    so.notice = wz_audition(params) ? 0 : !headphone_radio_has_media() ? "CONNECT BT HEADPHONES" : "BUSY / MISSING SAMPLE";
    so.dirty = 1;
}

static void so_choose(unsigned id, int turn)
{
    so.cursor = (uint16_t)id;
    so.notice = 0;
    so.confirm = ui.pr.arm = 0;
    ++so.seq;
    so.sent = fm1_ms - 50;
    so.dirty = 1;
    if (!turn || so.manage) return;
    if (so.preview) so_listen();
    else if (so_available(id)) {
        so.wanted = (uint16_t)id;
        so.action = 1;
    } else so_fail("EMPTY OR VOICE LIMIT");
}

static void so_select(int change)
{
    if (!so.known) { so.first = (int16_t)clamp(so.first + change, -255, 255); return; }
    so.first = 0;
    unsigned id = so.cursor;
    if (so_sample(id)) {
        int n = (int)smp_slot_count(so_set(id));
        so_choose(id - so_slot(id) + (unsigned)clamp((int)so_slot(id) + change, 0, n ? n - 1 : 0), 1);
        return;
    }
    int dir = change < 0 ? -1 : 1;
    if (id >= PRE_NID) {
        id = preset_first_of(trk[so.track].p[P_MODEL]);
        if (id >= PRE_NID) id = 0;
        if (change) change -= dir;
    }
    for (unsigned n = 0; change && n < PRE_NID * 2u; ++n) {
        id = (id + PRE_NID + dir) % PRE_NID;
        if ((!so.filter || so_model(id) == so.filter - 1u) && (so.preview || so.manage || so_available(id))) change -= dir;
    }
    so_choose(id, 1);
}

static void wz_sound_open(int turn)
{
    if (so.open) { so_select(turn); return; }
    if (so.applying || so.action || so.first) { ui_message("APPLYING SOUND"); return; }
    ui.pr.lst = so.open = 1;
    song.seq_mode = ws_guest_active() ? 4u : 1u;
    so.track = song.sel;
    so.role = ws.mode;
    so.epoch = live.epoch;
    so.preview = !turn;
    so.filter = so.manage = so.confirm = so.listen = so.committing = 0;
    so.active = so.cursor = (uint16_t)preset_of(TSEL);
    so.original = wz_sound_stamp(song.sel, PRE_NONE);
    so.known = so.role != WS_EDIT;
    so.sent = fm1_ms - 50;
    so.touched = fm1_ms;
    so.notice = 0;
    ++so.seq;
    ui.pr.pop = ui.pr.arm = 0;
    ui.force = 1;
    so_select(turn);
}

static void so_close(void)
{
    wz_audition_stop();
    ui.pr.lst = so.open = so.listen = 0;
    song.seq_mode = seq_mode_now();
    ui.force = 1;
    ui.pr.arm = 0;
    if (so.preview && !so.action) so.first = 0;
}

static void wz_sound_invalidate(unsigned k)
{
    /* An already scheduled event still belongs to both engines. Discard
     * pre-acceptance state even when the track is immediately handed back. */
    if (staging.state == 1 && (k >= NTRK || staging.track == k)) staging.state = 0;
    if ((so.open || so.first || so.action || so.applying) && (k >= NTRK || k == so.track)) {
        so_close();
        so.first = so.action = so.applying = 0;
        ++so.seq;
        ui_message("TRACK REASSIGNED");
    }
}

static int wz_sound_input(uint32_t pressed, uint32_t notes, uint32_t home, uint32_t now)
{
    int edit = (pressed >> panel.btn[B_EDIT]) & 1u;
    if (!so.open) return 0;
    cue_poll();
    if (home || ui.menu || ui.confirm || song.sel != so.track || !ws_local_track(so.track)) {
        so_close();
        return 1;
    }
    ui.pr.now = now;
    if ((pressed >> panel.btn[B_PLAY]) & 1u) play_press();
    for (unsigned k = 0; k < NTRK; ++k)
        if ((notes >> KEY_TRK_KEY[k]) & 1u && ws_local_track(k) && k != song.sel) {
            so_close();
            track_select(k);
            return 1;
        }
    if ((pressed >> panel.btn[B_OCTDN]) & 1u) {
        if (so.manage) { ui.pr.cur = so.cursor; pl_delete(); ui.force = 1; }
        else so_close();
        return 1;
    }
    if (!so.known) { so_select(panel_enc(EN_PRESET) + panel_enc(EN_K1)); return 1; }
    if ((pressed >> panel.btn[B_SAVE]) & 1u && so.role != WS_EDIT) {
        if (so.manage) { ui.pr.cur = so.cursor; pl_save(); so.cursor = ui.pr.cur; }
        else { wz_audition_stop(); so.manage = 1; so_choose(PRE_NFACT, 0); }
        ui.force = 1;
        return 1;
    }
    uint32_t current = 0;
    if (edit || ((pressed >> panel.btn[B_OCTUP]) & 1u))
        current = so.role == WS_EDIT ? so.list.source : wz_sound_stamp(so.track, PRE_NONE);
    if (edit && !so.manage && !so.applying) {
        so.preview = 1;
        so.original = current;
        so.cursor = so.role == WS_EDIT ? so.active : (uint16_t)preset_of(TSEL);
        so_select(0);
    }
    if ((pressed >> panel.btn[B_OCTUP]) & 1u && so.preview && !so.manage) {
        if (current != so.original && so.confirm != current) {
            so.confirm = current;
            so.notice = "CHANGED - OCT+ REPLACE?";
            ui.force = 1;
        } else if (so_available(so.cursor)) {
            wz_audition_stop();
            so.preview = 0;
            so.committing = 1;
            so.original = current;
            so_choose(so.cursor, 1);
        }
        return 1;
    }
    int turn = panel_enc(EN_PRESET) + panel_enc(EN_K1), bank = panel_enc(EN_K2);
    if (panel_enc(EN_K4) && !so.manage && TSEL->p[P_MODEL] == DM_SMPL) {
        unsigned set = TSEL->p[P_E4];
        int slot = smp_slot_of(set, TSEL->p[P_E5]);
        so_choose(SO_SAMPLE + set * SMP_SLOT_N + (slot < 0 ? 0u : (unsigned)slot), 0);
    } else if (panel_enc(EN_K3) && !so.manage && !so_sample(so.cursor)) {
        so.filter = so.filter ? 0 : (uint8_t)(so_model(so.cursor) + 1u);
        ui.force = 1;
    } else if (bank && !so.manage) {
        so.filter = 0;
        if (so_sample(so.cursor)) {
            unsigned set = (so_set(so.cursor) + SMP_NALL + (bank > 0 ? 1 : -1)) % SMP_NALL;
            so_choose(SO_SAMPLE + set * SMP_SLOT_N, 1);
        } else {
            unsigned b = (preset_bank_of(so.cursor) + PB_N + (bank > 0 ? 1 : -1)) % PB_N;
            unsigned id = PRE_BANK_START[b];
            while (!so.preview && id + 1 < PRE_BANK_START[b + 1] && !so_available(id)) ++id;
            so_choose(id, 1);
        }
    } else if (turn) {
        if (so.manage) so_choose((unsigned)clamp((int)so.cursor + turn, PRE_NFACT, PRE_NID - 1), 0);
        else so_select(turn);
    }
    return 1;
}

static const char *so_name(unsigned id, char *name)
{
    if (so_sample(id)) {
        if (!so_available(id)) return "EMPTY";
        if (so_set(id) == 0) {
            /* The factory PERC kit follows tools/gen_samples.py's GM map.
             * Uploaded slots carry a collection name but no per-zone label. */
            static const uint8_t key[] = {35,37,38,39,41,42,46,47,49,51,54,56,62,69,75,76};
            static const char *const label[] = {"KICK","RIM","SNARE","CLAP","LOW TOM","CHH","OHH","HI TOM",
                                                "CRASH","RIDE","TAMB","COWBELL","CONGA","SHAKER","CLAVES","WOOD"};
            unsigned lo = smp_lo_of(0, sl_z[0][so_slot(id)]);
            for (unsigned i = 0; i < sizeof key; ++i) if (lo == key[i]) return label[i];
        }
        str_cpy(name, "SLOT ", 9);
        fmt_int(name + 5, (int)so_slot(id) + 1);
    } else if (so_user(id)) {
        if (so_model(id) >= NMODELS) return "EMPTY";
        upr_name(name, id - PRE_NFACT, so_model(id));
    } else preset_name_of(id, name);
    return name;
}

static int wz_sound_draw(void)
{
    if (!so.open) return 0;
    draw_head();
    unsigned own = so.role == WS_EDIT ? so.active : preset_of(TSEL);
    unsigned edited = so.role == WS_EDIT ? so.edited : TSEL->pre_ed;
    unsigned id = so.cursor, sample = so_sample(id);
    uint32_t sig = id + own * 65537u + edited * 37u + so.action * 41u + so.applying * 71u;
    if (so.role == WS_EDIT && replica.fetching) sig ^= replica.offset * 16777619u;
    if (!ui.force && !so.dirty && ui.pr.sig == sig) return 1;
    ui.pr.sig = sig;
    so.dirty = 0;
    static uint32_t page, row[5], foot[3];
    static uint16_t pos;
    static uint8_t models[5];
    char number[16], name[9], tn[] = {'T', (char)('1' + so.track), 0};
    uint16_t ink = track_ink(so.track), accent = multicolour ? accents->secondary : C_INK;
    unsigned bank = sample ? so_set(id) : preset_bank_of(id) % PB_N;
    unsigned start = sample ? id - so_slot(id) : PRE_BANK_START[bank];
    unsigned count = sample ? smp_slot_count(bank) : PRE_BANK_START[bank + 1] - start;
    unsigned header = bank | sample << 8 | so.manage << 9 | so.preview << 10 | so.known << 11 | count << 12;
    if (ui.force || page != header || pos != id) {
        if (ui.force || ((page ^ header) & 0xf00u)) cv_begin_at(240, 42, H_HEAD, C_BG);
        else if (page != header) cv_begin_win(0, 25, 240, 10, H_HEAD, C_BG);
        else cv_begin_win(152, 25, 80, 10, H_HEAD, C_BG);
        page = header;
        pos = id;
        md_label(6, 5, tn, ink);
        md_ink(32, 5, sample ? "SAMPLE ONLY" : "SOUNDS");
        const char *tag = so.manage ? "MANAGE" : so.preview ? "PREVIEW" : "LIVE";
        cv_tab(232 - md_width(tag) - 6, 3, tag, so.preview ? accent : ink, C_BG);
        if (so.known) {
            md_label(6, 25, sample ? SMP_ALL_NAMES[bank] : N_PBANK[bank], accent);
            fmt_int(number, count ? (int)(id - start + 1) : 0);
            str_cpy(number + str_len(number), "/", 2);
            fmt_int(number + str_len(number), (int)count);
            md_ink(232 - md_width(number), 25, number);
        }
        cv_blit(0, H_HEAD);
    }
    for (int i = -2; i <= 2; ++i) {
        unsigned r = id + i;
        int y = 58 + (i + 2) * PL_RH;
        unsigned j = i + 2, used = so.known && r >= start && r - start < count;
        unsigned model = used ? so_model(r) : 255;
        unsigned type = model < NMODELS && !so_available(r) ? NMODELS : model;
        const char *label = used ? so_name(r, name) : "";
        uint32_t key = used ? str_hash(2166136261u, label) ^ ((r - start) * 2u + (r == own)) : 0;
        if (!ui.force && row[j] == key && models[j] == type) continue;
        /* The centre band stays put while its text scrolls. Repaint the
         * whole band only when entering or leaving an empty bank. */
        if (ui.force || (!i && (!row[j] != !used))) cv_begin_at(240, PL_RH, y, C_BG);
        else cv_begin_win(7, 5, models[j] == type ? 124 : 225, 10, y, C_BG);
        row[j] = key;
        models[j] = type;
        if (used) {
            uint16_t c = i ? C_INK : C_BG;
            if (!i) cv_rect(3, 1, 234, PL_RH - 2, ink);
            if (r == own) cv_rect(7, 7, 6, 6, c);
            fmt_int(number, (int)(r - start + 1));
            md_label(18, 5, number, c);
            md_label(51, 5, label, c);
            if (model < NMODELS) {
                const char *v = type == NMODELS ? "LIMIT" : N_MODEL[model];
                md_label(231 - md_width(v), 5, v, i ? accent : c);
            }
        }
        cv_blit(0, y);
    }
    const char *playing = so.known ? so_name(own, name) : "-";
    const char *status = so.notice ? so.notice : !so.known || so.listen ? "GETTING HOST SOUNDS" :
        so.action || so.applying ? "APPLYING..." : so.manage ? ui.pr.arm == 1 ? "SAVE AGAIN TO OVERWRITE" :
        ui.pr.arm == 2 ? "OCT- AGAIN TO DELETE" : "SAVE STORE / OCT- DELETE" :
        so.filter ? "K3 SAME ENGINE" : sample ? "K2 SET / K1 SLOT" : "K2 BANK / K3 TYPE";
    if (so.role == WS_EDIT && replica.fetching && replica.part >= RP_SAMPLE && replica.part < RP_PROJECT && replica.length) {
        str_cpy(number, "SAMPLE ", sizeof number);
        fmt_int(number + 7, (int)(replica.offset * 100u / replica.length));
        str_cpy(number + str_len(number), "%", 2);
        status = number;
    }
    const char *hint = so.manage ? "USER BANK" : so.preview ? "OCT+ APPLY / OCT- CANCEL" :
        TSEL->p[P_MODEL] == DM_SMPL ? "EDIT PREVIEW / K4 SLOT" : "EDIT PREVIEW";
    if (ui.force) cv_begin_at(240, 82, 158, C_BG);
    for (unsigned i = 0; i < 3; ++i) {
        unsigned y = !i ? 5 : i == 1 ? 24 : 44;
        uint32_t key = str_hash(2166136261u, !i ? playing : i == 1 ? status : hint) ^ (!i ? edited : 0);
        if (!ui.force && foot[i] == key) continue;
        foot[i] = key;
        if (!ui.force) cv_begin_win(0, y, 240, 10, 158, C_BG);
        if (!i) {
            md_label(6, 5, edited ? "PLAYING *" : "PLAYING", ink);
            md_ink(100, 5, playing);
        } else if (i == 1) md_label(6, 24, status, accent);
        else md_ink(6, 44, hint);
        if (!ui.force) cv_blit(0, 158);
    }
    if (ui.force) {
        md_ink(6, 64, so.role == WS_EDIT ? "HOME BACK" : "SAVE MANAGE / HOME BACK");
        cv_blit(0, 158);
    }
    ui.force = 0;
    return 1;
}

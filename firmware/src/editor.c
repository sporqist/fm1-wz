/* SPDX-License-Identifier: GPL-3.0-only
 * Drum machine fork: 2026 DEADACTIVE
 * Parts ported from upstream Felucca's editor (hugelton/Felucca 5d9694d, firmware/src/editor.c: the framing helpers,
 * ed_unpack7, the ed_service frame peek, the per-command length check, the live-sync shadows with ED_PUSH_MAX and the
 * half-empty ring rule, the WATCH keep-alive; GPL-3.0-only, Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton
 * Instruments). */
/* Hortator editor protocol 1, the core (web/EDITOR_PROTOCOL.md; the numbers: editor_proto.h). Included last of the
 * editor's files (felucca.c, FELUCCA_OTA): framing, the 7-bit fields, the duplicate rule, dispatch; INFO, PAGES, DESC,
 * GET, SET, TEXT, DUMP, SELECT, WATCH and the CHANGED / STATE pushes; the update-silence rule. editor_backup.c,
 * editor_pattern.c and editor_sample.c, when included before it, define ED_HAS_BACKUP / ED_HAS_PATTERN /
 * ED_HAS_SAMPLES and their hooks (editor_proto.h).
 *
 * Frames come through usb_app.c's one received frame (sx_frame, ota_frame_get) and leave through its SysEx out ring
 * (ota_wire_send). main.c (frozen) calls ed_service() before ota_service() every pass and again in its 15 ms wait:
 * a 7D 48 54 frame is taken and freed in the same pass (a short one copied first, so the slot is free while the reply
 * goes out; a long one read in place); anything else is left for ota_take(), and an update's own frame (its packed
 * header, ed_ota_frame) or the upgrade command silences the editor for ED_SILENCE_MS (no replies, no pushes, WATCH
 * off, an uncommitted restore dropped); other SysEx (a DAW's F0 7E identity request) does not. Main loop only:
 * knob writes go as a learned MIDI CC's (midi_learn.c ml_set: motion's base, a lock's value under it), a MODEL as the
 * MODEL knob's (drum_set_model), with the audio IRQ off for the moment of the write. */
#define ED_NV (P_COUNT + G_COUNT)          /* push shadows: the selected track's knobs, then the globals */
#define ED_REQ_COPY 64u                    /* a request this short is copied out of sx_frame before it is answered */
#define ED_DUP_MAX 48u                     /* a write's reply kept for a retry (every write's reply is shorter) */
#define ED_SCAN_MS 10u                     /* pushes: the device's state compared at most this often */
#define ED_STALL_MS 1000u                  /* ed_service not called this long while silent (an update session ran):
                                            * the silence starts again from now */
_Static_assert(ED_NV <= 255u, "ed.pos is a byte");

static uint8_t ed_out[ED_REPLY_MAX] __attribute__((section(".pool")));   /* the reply / push being built */
static struct {
    uint32_t n;                            /* bytes in ed_out */
    uint32_t rx_ms;                        /* the last request (WATCH keep-alive, the duplicate memory) */
    uint32_t hush_ms, call_ms, scan_ms;    /* the last update traffic; the last ed_service; the last push scan */
    uint8_t hush, on, seq, write;          /* silent; WATCH on; the request's seq; it is a write (its reply kept) */
    uint8_t last, last_cmd, last_seq;      /* the last (cmd, seq) handled (the duplicate rule) */
    uint8_t dup_n, pos;                    /* bytes of its kept reply (0: none); the CHANGED scan's round robin */
    uint8_t st[ED_STATE_N];                /* the state block as last pushed */
    int16_t v[ED_NV];                      /* the knobs as the editor knows them */
    uint8_t dup[ED_DUP_MAX];
    uint8_t req[ED_REQ_COPY];
} ed;

/* ---------------------------------------------------------------- framing --- */
static void ed_head(uint32_t cmd, uint32_t seq)
{
    ed_out[0] = 0xF0;
    ed_out[1] = ED_H0;
    ed_out[2] = ED_H1;
    ed_out[3] = ED_H2;
    ed_out[4] = (uint8_t)(cmd & 0x7Fu);
    ed_out[5] = (uint8_t)(seq & 0x7Fu);
    ed.n = 6;
}
static void ed_b(uint32_t v)
{
    if (ed.n < ED_REPLY_MAX - 1u)
        ed_out[ed.n++] = (uint8_t)(v & 0x7Fu);
}
static void ed_reply(uint32_t cmd, uint32_t rc)
{
    ed_head(cmd, ed.seq);
    ed_b(rc);
}
static void ed_push(uint32_t cmd) { ed_head(cmd, ED_SEQ_PUSH); }
static void ed_u14(uint32_t v)
{
    ed_b(v);
    ed_b(v >> 7);
}
static void ed_v14(int32_t v) { ed_u14((uint32_t)(clamp(v, -8192, 8191) + 8192)); }
static void ed_u35(uint32_t v)
{
    uint32_t i;
    for (i = 0; i < 5u; i++, v >>= 7)
        ed_b(v);
}
static void ed_str(const char *s)          /* ASCII 32..126 (the font's degree sign: "deg"), then 0 */
{
    for (; s && *s; s++) {
        uint32_t c = (uint8_t)*s;
        if (c == 0xB0u) {
            ed_b('d');
            ed_b('e');
            ed_b('g');
        } else if (c >= 32u && c <= 126u) {
            ed_b(c);
        }
    }
    ed_b(0);
}
static void ed_pack(const void *d, uint32_t n)   /* groups of up to 7 bytes after a byte of their bit 7s */
{
    const uint8_t *p = d;
    uint32_t i, j, k;
    for (i = 0; i < n; i += k) {
        uint32_t hi = 0;
        k = n - i < 7u ? n - i : 7u;
        for (j = 0; j < k; j++)
            hi |= (uint32_t)(p[i + j] >> 7) << j;
        ed_b(hi);
        for (j = 0; j < k; j++)
            ed_b(p[i + j]);
    }
}
static uint32_t ed_room(void) { return ED_REPLY_MAX - 1u - ed.n; }
static void ed_wire(const uint8_t *p, uint32_t n)   /* into the SysEx out ring; midi_out.c: not update traffic */
{
    mout.ed_tx = 1;
    RING_PUBLISH();
    ota_wire_send(p, n);
    mout.ed_end = so_w;
    RING_PUBLISH();
    mout.ed_tx = 0;
}
static void ed_send(void)
{
    ed_out[ed.n++] = 0xF7;
    if (ed.hush)
        return;
    if (ed.write && ed_out[5] != ED_SEQ_PUSH && ed.n <= sizeof ed.dup) {   /* a write's reply: kept for a retry */
        memcpy(ed.dup, ed_out, ed.n);
        ed.dup_n = (uint8_t)ed.n;
    }
    ed_wire(ed_out, ed.n);
}
static void ed_fail(uint32_t cmd, uint32_t rc, uint32_t detail, const char *msg)
{
    ed_reply(cmd, rc);
    ed_b(detail);
    ed_str(msg);
    ed_send();
}
static uint32_t ed_get_u14(const uint8_t *a) { return (uint32_t)a[0] | (uint32_t)a[1] << 7; }
static int32_t ed_get_v14(const uint8_t *a) { return (int32_t)ed_get_u14(a) - 8192; }
static uint32_t ed_get_u35(const uint8_t *a)
{
    return (uint32_t)a[0] | (uint32_t)a[1] << 7 | (uint32_t)a[2] << 14 | (uint32_t)a[3] << 21 | (uint32_t)a[4] << 28;
}
static uint32_t ed_unpack7(const uint8_t *in, uint32_t n, uint8_t *out, uint32_t max)   /* (upstream's) */
{
    uint32_t o = 0;
    while (n && o < max) {
        uint32_t m = *in++, j, k;
        n--;
        k = n > 7u ? 7u : n;
        if (!k || o + k > max || (m >> k))
            return 0;                      /* a group without data, too much, or mask bits past its bytes */
        for (j = 0; j < k; j++, n--)
            out[o++] = (uint8_t)(*in++ | ((m >> j) & 1u) << 7);
    }
    return n ? 0u : o;
}

/* ------------------------------------------------------------ the state --- */
static void ed_state_get(uint8_t *s)       /* web/EDITOR_PROTOCOL.md section 3 */
{
    int32_t ld = proj_loaded();
    uint32_t i, used = 0, dirty = 0, m;
    s[0] = song.playing ? 1u : 0u;
    s[1] = ld < 0 ? ED_NONE : (uint8_t)ld;
    s[2] = var_cur & 7u;
    s[3] = cue.q_slot ? (uint8_t)(cue.q_slot - 1u) : ED_NONE;
    s[4] = cue.q_var ? (uint8_t)(cue.q_var - 1u) : ED_NONE;
    s[5] = song.sel;
    s[6] = (chain_busy() ? ED_SF_SONG : 0u) | (flash_ok ? 0u : ED_SF_NOFLASH);
#ifdef ED_HAS_BACKUP
    s[6] |= ed_restoring() ? ED_SF_RESTORING : 0u;
#endif
    for (i = 0; i < 4u; i++) {
        int on = proj_slot[i].magic == PROJ_MAGIC;
        used |= (uint32_t)on << i;
        dirty |= (uint32_t)(slot_dirty(i) != 0) << i;
        m = on ? slot_var_mask(i) : 1u;
        if ((int32_t)i == ld)
            m |= 1u << (var_cur & 7u);
        s[9u + 2u * i] = (uint8_t)(m & 0x7Fu);
        s[10u + 2u * i] = (uint8_t)((m >> 7) & 0x7Fu);
    }
    s[7] = (uint8_t)used;
    s[8] = (uint8_t)dirty;
}
static void ed_state(void)
{
    uint8_t s[ED_STATE_N];
    uint32_t i;
    ed_state_get(s);
    for (i = 0; i < ED_STATE_N; i++)
        ed_b(s[i]);
}

/* ------------------------------------------------------------ the knobs --- */
#define ED_RO_G ((1u << G_MIDI) | (1u << G_INFO) | (1u << G_SLOT) | (1u << G_NAME) | (1u << G_LOAD) | (1u << G_SAVE) | \
                 (1u << G_CLRSEQ) | (1u << G_INITSND))   /* globals shown, not settable */
_Static_assert(G_INITSND < 32, "ED_RO_G is a word");
static int ed_ro_global(uint32_t id) { return id < 32u && ((ED_RO_G >> id) & 1u); }
typedef struct {
    const param_desc_t *d;
    const track_t *t;                      /* scope track: the track (else 0) */
    uint32_t k, flags, nnames;             /* the track's index; DESC flags; value names */
} ed_knob_t;
static uint32_t ed_names_n(const param_desc_t *d)
{
    uint32_t n = 0;
    if (d->fmt == F_LDEST)
        return 28u;
    const char *const *names = param_names(d);
    if (!names)
        return 0;
    if (d->fmt == F_ENUM)
        return (uint32_t)(d->max - d->min + 1);
    while (names[n])
        n++;
    return n;
}
static const char *ed_name(const ed_knob_t *x, uint32_t i)
{
    if (x->d->fmt == F_LDEST)
        return lfo_dest_label(x->t ? x->t : TSEL, (int32_t)i);
    return param_names(x->d)[x->d->fmt == F_ENUM ? x->d->min + (int32_t)i : (int32_t)i];
}
/* (scope, track, id) -> its knob; 0, or the rc 1 detail 45 reply sent */
static int ed_knob(uint32_t cmd, uint32_t scope, uint32_t track, uint32_t id, ed_knob_t *x)
{
    x->t = 0;
    x->k = 0;
    x->flags = 0;
    if (scope == ED_SC_TRACK && (track < NTRK || track == ED_NONE) && id < P_COUNT) {
        x->k = track == ED_NONE ? song.sel : track;
        x->t = &trk[x->k];
        x->d = track_desc(x->t, id);
        x->flags = (motion_param(id) ? ED_DF_LOCK : 0u) | (id == P_MODEL || enum_order(x->d) ? ED_DF_ORDER : 0u) |
                   ((id >= P_E0 && id <= P_E7) || (id >= P_IA && id <= P_IC) || id == P_RSTRCT || x->d->fmt == F_LDEST
                        ? ED_DF_CONTEXT : 0u);
    } else if (scope == ED_SC_GLOBAL && id < G_COUNT) {
        x->d = &GP[id];
        x->flags = (enum_order(x->d) ? ED_DF_ORDER : 0u) | (ed_ro_global(id) ? ED_DF_RO : 0u);
    } else if (scope == ED_SC_MODEL && track < NMODELS && id < 8u) {
        x->d = model_edit(&DMODELS[track], id);
    } else {
        ed_fail(cmd, ED_E_BAD, ED_D_RANGE, "OUT OF RANGE");
        return 0;
    }
    if (param_names(x->d) && x->d->fmt != F_ENUM)
        x->flags |= ED_DF_SPLIT;
    x->nnames = ed_names_n(x->d);
    return 1;
}
static int32_t ed_value(const ed_knob_t *x, uint32_t scope, uint32_t id)   /* the knob as set (never modulated) */
{
    return scope == ED_SC_GLOBAL ? song.g[id] : motion_rest(x->k, id);
}
/* Share the panel's formatter. Only the LFO fields historically follow
 * the editor's addressed track. All other fields keep the panel context. */
static void ed_format(const track_t *t, const param_desc_t *d, int32_t v, char *val, const char **unit)
{
    int lfo = d->fmt == F_LDEST || d->fmt == F_LRATE1 || d->fmt == F_LRATE2;
    param_format_track(t && lfo ? t : TSEL, d, v, val, unit);
}
static void ed_value_text(const ed_knob_t *x, int32_t v)   /* value v14, text str, unit str */
{
    char val[16];
    const char *unit = "";
    val[0] = 0;
    ed_format(x->t, x->d, v, val, &unit);
    ed_v14(v);
    ed_str(val);
    ed_str(unit);
}
static uint32_t ed_text_len(const ed_knob_t *x, int32_t v)   /* bytes ed_value_text needs */
{
    char val[16];
    const char *unit = "";
    val[0] = 0;
    ed_format(x->t, x->d, v, val, &unit);
    return 2u + str_len(val) + 1u + str_len(unit) + 3u;   /* (a degree sign: 3 bytes) */
}
static void ed_shadow_track(void)          /* the editor knows the selected track's knobs as they are */
{
    uint32_t i;
    for (i = 0; i < P_COUNT; i++)
        ed.v[i] = motion_rest(song.sel, i);
}
static void ed_shadow_all(void)
{
    uint32_t i;
    ed_shadow_track();
    for (i = 0; i < G_COUNT; i++)
        ed.v[P_COUNT + i] = song.g[i];
    ed_state_get(ed.st);
}

/* a knob set as the device would (midi_learn.c ml_set, the MODEL knob's drum_set_model): 0, or the refusal sent */
static int ed_set(uint32_t cmd, const ed_knob_t *x, uint32_t scope, uint32_t id, int32_t v)
{
    if (scope == ED_SC_GLOBAL) {
        if (id == G_BPM && song.g[G_CLOCK])
            return 0;                      /* following a clock: its tempo (the knob says CLK) */
#if WZ_WIFI_SESSION
        if (ws.mode == WS_SHARE && id == G_CLOCK) {
            ed_fail(cmd, ED_E_BUSY, ED_D_NONE, "SESSION CLOCK");
            return 1;
        }
        int queued = session_control(LIVE_GLOBAL, 0, id, v, 0);
        if (queued < 0) ed_fail(cmd, ED_E_BUSY, ED_D_NONE, "SESSION BUSY");
        if (queued) return queued < 0;
#endif
        song.g[id] = (int16_t)v;
        return 0;
    }
#if WZ_WIFI_SESSION
    if (ws.mode == WS_SHARE && !ws_owned(x->k, 0)) {
        ed_fail(cmd, ED_E_REFUSED, ED_D_NONE, "PARTNER TRACK");
        return 1;
    }
#endif
    if (!panel_asset_ok(x->k, id, v)) {
        ed_fail(cmd, ED_E_BUSY, ED_D_NONE, "STOP TO SYNC SAMPLE");
        return 1;
    }
    const char *why = remote_track_set(x->k, id, v);
    if (why == remote_busy)
        ed_fail(cmd, ED_E_BUSY, ED_D_NONE, why);
    else if (why)
        ed_fail(cmd, ED_E_REFUSED, id == P_MODEL ? ED_D_ACID_CAP : ED_D_NONE, why);
    return why != 0;
}

/* ------------------------------------------------------------- commands --- */
static int ed_len(uint32_t cmd, uint32_t n, uint32_t want)   /* upstream's ed_args_ok: 0, or rc 1 detail 44 sent */
{
    if (n == want)
        return 1;
    ed_fail(cmd, ED_E_BAD, ED_D_LENGTH, "BAD LENGTH");
    return 0;
}
static void ed_info(void)
{
    const char *fw = FELUCCA_VERSION;
    uint32_t caps = ED_CAP_LIVE | ED_CAP_UPR2;
#ifdef ED_HAS_PATTERN
    caps |= ED_CAP_PRESETS | ED_CAP_PATTERNS | ED_CAP_NUDGE;
#endif
#ifdef ED_HAS_BACKUP
    caps |= ED_CAP_BACKUP | ED_CAP_RESTORE;
#endif
#ifdef ED_HAS_SAMPLES
    caps |= ED_CAP_SAMPLES;
#endif
    if (fw[0] == 'D' && fw[1] == 'R' && fw[2] == 'U' && fw[3] == 'M' && fw[4] == '-')
        fw += 5;                           /* as VERSION.txt holds it */
    ed_reply(ED_INFO, ED_OK);
    ed_str(ED_MAGIC);
    ed_str(fw);
    ed_b(ED_PROTO_MAJOR);
    ed_b(ED_PROTO_MINOR);
    ed_u14(caps);
    ed_b(NTRK);
    ed_b(NSTEP);
    ed_b(P_COUNT);
    ed_b(G_COUNT);
    ed_b(NMODELS);
    ed_u14(PRE_NFACT);
    ed_u14(PRE_NUSER);
    ed_b(PB_USER);
    ed_b(4);
    ed_b(VAR_N);
    ed_u14(ED_REQ_MAX);
#if FELUCCA_BLE
    ed_b(1);                               /* the Bluetooth build (the editor's link stays USB) */
#else
    ed_b(0);
#endif
    ed_state();
    ed_send();
}
/* the device's pages the editor shows (EDITOR_PROTOCOL.md 2.2), resolved for the selected track now: page i, its
 * sub-page s (the LFO DEST page: its 4 slots) -> its 4 columns; 0: not shown */
static int ed_page(uint32_t i, uint32_t s, uint16_t *ids)
{
    const page_t *pg = &PAGES[i];
    uint32_t c, any = 0;
    if ((pg->scope != SC_TRACK && pg->scope != SC_GLOBAL) || pg->graph == GR_SLOTS || pg->graph == GR_MOTION ||
        pg->graph == GR_SONG || s >= (pg->graph == GR_LDEST ? LS_N : 1u))
        return 0;
    for (c = 0; c < 4u; c++)
        if (pg->scope == SC_GLOBAL && pg->id[c] != 0xFFu && pg->id[c] >= G_COUNT)
            return 0;                      /* TOOLS, GLOBAL 3/7 (MUTE METRO THRU QUANT): past the globals */
    for (c = 0; c < 4u; c++) {
        uint32_t id = pg->graph == GR_LDEST ? (c < 3u ? LS_ID[s][c] : 0xFFu) : page_id(pg, c);
        ids[c] = (uint16_t)(id == 0xFFu ? ED_U14_NONE : id);
        any |= id != 0xFFu;
    }
    return (int)any;
}
static void ed_pages(uint32_t first)
{
    uint32_t i, s, at, idx = 0, cnt = 0, full = 0, c;
    uint16_t ids[4];
    ed_reply(ED_PAGES, ED_OK);
    at = ed.n;
    ed_b(0);                               /* total, patched */
    ed_b(first);
    ed_b(0);                               /* count, patched */
    for (i = 0; i < NPAGES; i++)
        for (s = 0; s < LS_N; s++) {
            char title[12];
            if (!ed_page(i, s, ids))
                continue;
            if (idx++ < first || full)
                continue;
            str_cpy(title, PAGES[i].title, 8);
            if (PAGES[i].graph == GR_LDEST) {
                str_cpy(title, "DEST 1", 8);
                title[5] = (char)('1' + s);
            }
            if (ed_room() < str_len(title) + 1u + 2u + 8u) {
                full = 1;
                continue;
            }
            ed_str(title);
            ed_b(PAGES[i].scope == SC_TRACK ? ED_SC_TRACK : ED_SC_GLOBAL);
            ed_b(PAGES[i].graph);
            for (c = 0; c < 4u; c++)
                ed_u14(ids[c]);
            cnt++;
        }
    ed_out[at] = (uint8_t)(idx & 0x7Fu);
    ed_out[at + 2u] = (uint8_t)cnt;
    ed_send();
}
static void ed_desc(const uint8_t *a)
{
    uint32_t scope = a[0], track = a[1], id = ed_get_u14(a + 2), first = a[4], at, cnt = 0, i;
    ed_knob_t x;
    if (!ed_knob(ED_DESC, scope, track, id, &x))
        return;
    ed_reply(ED_DESC, ED_OK);
    ed_b(scope);
    ed_b(track);
    ed_u14(id);
    ed_b(x.d->fmt);
    ed_b(x.flags);
    ed_v14(x.d->min);
    ed_v14(x.d->max);
    ed_v14(x.d->def);
    const char *label = param_label(x.d);
    ed_str(label ? label : "");
    ed_str(param_unit(x.d) ? param_unit(x.d) : "");
    ed_b(x.nnames);
    ed_b(first);
    at = ed.n;
    ed_b(0);                               /* count, patched */
    if (first == ED_DESC_ORDER) {          /* the shown order: value - min by place */
        const uint8_t *o = scope == ED_SC_TRACK && id == P_MODEL ? MODEL_LIST : enum_order(x.d);
        for (i = 0; o && i <= (uint32_t)(x.d->max - x.d->min) && ed_room() > 0u; i++, cnt++)
            ed_b(o[i]);
    } else {
        for (i = first; i < x.nnames; i++, cnt++) {
            const char *nm = ed_name(&x, i);
            if (ed_room() < str_len(nm) + 4u)
                break;
            ed_str(nm);
        }
    }
    ed_out[at] = (uint8_t)cnt;
    ed_send();
}
static void ed_get(const uint8_t *a)
{
    uint32_t scope = a[0], track = a[1], id = ed_get_u14(a + 2), count = a[4], n, at, cnt = 0;
    ed_knob_t x;
    if (scope > ED_SC_GLOBAL || !count) {
        ed_fail(ED_GET, ED_E_BAD, ED_D_RANGE, "OUT OF RANGE");
        return;
    }
    if (!ed_knob(ED_GET, scope, track, id, &x))
        return;
    n = scope == ED_SC_GLOBAL ? G_COUNT : P_COUNT;
    ed_reply(ED_GET, ED_OK);
    ed_b(scope);
    ed_b(track);
    ed_u14(id);
    at = ed.n;
    ed_b(0);                               /* count, patched */
    for (; id < n && cnt < count; id++, cnt++) {
        int32_t v;
        x.d = scope == ED_SC_GLOBAL ? &GP[id] : track_desc(x.t, id);
        v = ed_value(&x, scope, id);
        if (ed_room() < ed_text_len(&x, v))
            break;
        ed_value_text(&x, v);
    }
    ed_out[at] = (uint8_t)cnt;
    ed_send();
}
static void ed_set_cmd(uint32_t cmd, const uint8_t *a)   /* SET, TEXT */
{
    uint32_t scope = a[0], track = a[1], id = ed_get_u14(a + 2);
    int32_t v = ed_get_v14(a + 4);
    ed_knob_t x;
    if (scope > ED_SC_GLOBAL) {
        ed_fail(cmd, ED_E_BAD, ED_D_RANGE, "OUT OF RANGE");
        return;
    }
    if (!ed_knob(cmd, scope, track, id, &x))
        return;
    v = clamp(v, x.d->min, x.d->max);
    if (cmd == ED_SET) {
        if (x.flags & ED_DF_RO) {
            ed_fail(cmd, ED_E_BAD, ED_D_RANGE, "READ ONLY");
            return;
        }
#ifdef ED_HAS_BACKUP
        if (ed_restoring()) {
            ed_fail(cmd, ED_E_BUSY, ED_D_RESTORING, "RESTORING");
            return;
        }
#endif
        if (ed_set(cmd, &x, scope, id, v))
            return;
        if (scope == ED_SC_TRACK)
            x.d = track_desc(x.t, id);     /* (a MODEL change: the knob's new context) */
        v = ed_value(&x, scope, id);
#if WZ_WIFI_SESSION
        /* A SET acknowledges the accepted target, even before its audio block. */
        if (ws.mode == WS_SHARE && song.playing && live.active)
            v = scope == ED_SC_GLOBAL ? session_value(LIVE_GLOBAL, 0, id, v) :
                                        session_value(LIVE_KNOB, x.k, id, v);
#endif
        if (scope == ED_SC_GLOBAL)         /* WATCH follows the engine until the queued target applies. */
            ed.v[P_COUNT + id] = song.g[id];
        else if (x.k == song.sel)
            ed_shadow_track();             /* (a MODEL moves the 8 SOUND knobs too) */
    }
    ed_reply(cmd, ED_OK);
    ed_b(scope);
    ed_b(track);
    ed_u14(id);
    ed_value_text(&x, v);
    ed_send();
}
static void ed_dump(uint32_t track)
{
    uint32_t k = track == ED_NONE ? song.sel : track, i;
    const track_t *t;
    if (k >= NTRK) {
        ed_fail(ED_DUMP, ED_E_BAD, ED_D_RANGE, "OUT OF RANGE");
        return;
    }
    t = &trk[k];
    ed_reply(ED_DUMP, ED_OK);
    ed_b(k);
    ed_b((uint32_t)t->p[P_MODEL]);
    ed_u14(t->pre == PRE_NONE ? ED_U14_NONE : t->pre);
    ed_b(t->pre_ed ? 1u : 0u);
    ed_b(P_COUNT);
    for (i = 0; i < P_COUNT; i++)
        ed_v14(motion_rest(k, i));
    ed_b(G_COUNT);
    for (i = 0; i < G_COUNT; i++)
        ed_v14(song.g[i]);
    ed_send();
}

static int ed_is_write(uint32_t cmd)
{
    return cmd == ED_SET || cmd == ED_SELECT || cmd == ED_PRESET_LOAD || cmd == ED_STEPS_SET || cmd == ED_LOCK_EDIT ||
           cmd == ED_CUE || cmd == ED_SAVE || cmd == ED_RESTORE || cmd == ED_SMP_BEGIN || cmd == ED_SMP_DATA ||
           cmd == ED_SMP_END || cmd == ED_SMP_CLEAR || cmd == ED_SMP_RENAME;
}
static void ed_dispatch(uint32_t cmd, const uint8_t *a, uint32_t n)
{
#ifdef ED_HAS_BACKUP
    if (ed_backup_cmd(cmd, a, n))          /* first: every request keeps a restore alive (ED_RESTORE_IDLE_MS) */
        return;
#endif
#ifdef ED_HAS_SAMPLES
    if (ed_sample_cmd(cmd, a, n))          /* (and an upload) */
        return;
#endif
    switch (cmd) {
    case ED_INFO:
        if (ed_len(cmd, n, ED_LEN_INFO))
            ed_info();
        return;
    case ED_PAGES:
        if (ed_len(cmd, n, ED_LEN_PAGES))
            ed_pages(a[0]);
        return;
    case ED_DESC:
        if (ed_len(cmd, n, ED_LEN_DESC))
            ed_desc(a);
        return;
    case ED_GET:
        if (ed_len(cmd, n, ED_LEN_GET))
            ed_get(a);
        return;
    case ED_SET:
    case ED_TEXT:
        if (ed_len(cmd, n, ED_LEN_SET))
            ed_set_cmd(cmd, a);
        return;
    case ED_DUMP:
        if (ed_len(cmd, n, ED_LEN_DUMP))
            ed_dump(a[0]);
        return;
    case ED_SELECT:
        if (!ed_len(cmd, n, ED_LEN_SELECT))
            return;
        if (a[0] != ED_NONE) {
            if (a[0] >= NTRK) {
                ed_fail(cmd, ED_E_BAD, ED_D_RANGE, "OUT OF RANGE");
                return;
            }
            track_select(a[0]);            /* as the track keys: one selection */
            ed_shadow_track();             /* the editor reads it (a STATE push follows) */
        }
        ed_reply(cmd, ED_OK);
        ed_b(song.sel);
        ed_send();
        return;
    case ED_WATCH:
        if (!ed_len(cmd, n, ED_LEN_WATCH))
            return;
        if (a[0] && !ed.on) {
            ed_shadow_all();               /* from what the device holds now */
#ifdef ED_HAS_PATTERN
            ed_pattern_sync();
#endif
        }
        ed.on = a[0] ? 1u : 0u;
        ed.scan_ms = fm1_ms;
        ed_reply(cmd, ED_OK);
        ed_b(ed.on);
        ed_send();
        return;
    default:
        break;
    }
#ifdef ED_HAS_PATTERN
    if (ed_pattern_cmd(cmd, a, n))
        return;
#endif
    if (cmd >= ED_NAMES && cmd < ED_CMD_N)
        ed_fail(cmd, ED_E_BAD, ED_D_NO_CAP, "NOT IN THIS FIRMWARE");
    else
        ed_fail(cmd, ED_E_BAD, ED_D_UNKNOWN, "UNKNOWN COMMAND");
}
/* f: the bytes between F0 and F7 (header, cmd, seq, arguments), n >= ED_MIN_FRAME */
static void ed_handle(const uint8_t *f, uint32_t n, uint32_t now)
{
    uint32_t cmd = f[3], seq = f[4];
    if (seq == ED_SEQ_PUSH)
        return;                            /* (a push's seq: answered by nothing) */
    ed.rx_ms = now;                        /* any request keeps WATCH on */
    ed.seq = (uint8_t)seq;
#if FELUCCA_HEADPHONE_AUDIO
#if WZ_WIFI_SESSION
    /* Restore and sample transactions have no session commit protocol.
     * The READ commands remain available for non-destructive backups. */
    if (ws.mode == WS_SHARE && (cmd == ED_RESTORE || cmd == ED_SMP_BEGIN ||
        cmd == ED_SMP_DATA || cmd == ED_SMP_END || cmd == ED_SMP_CLEAR || cmd == ED_SMP_RENAME)) {
        ed_fail(cmd, ED_E_BUSY, ED_D_NONE, "LEAVE SESSION");
        return;
    }
#endif
    if (ws.mode == WS_EDIT && ed_is_write(cmd)) {
        ed_fail(cmd, ED_E_BUSY, ED_D_NONE, "LEAVE SESSION");
        return;
    }
#endif
    if (ed_is_write(cmd) && ed.last && ed.last_cmd == cmd && ed.last_seq == seq && ed.dup_n) {
        ed_wire(ed.dup, ed.dup_n);         /* a retry of the write just done: its reply again, not done twice */
        return;
    }
    ed.last = 1;                           /* (INFO: it replaces, so forgets, the last write) */
    ed.last_cmd = (uint8_t)cmd;
    ed.last_seq = (uint8_t)seq;
    ed.dup_n = 0;
    ed.write = (uint8_t)ed_is_write(cmd);
    ed_dispatch(cmd, f + ED_MIN_FRAME, n - ED_MIN_FRAME);
    ed.write = 0;
}

/* ------------------------------------------------------------------ pushes --- */
static int ed_ring_ok(void) { return so_w - so_r + 8u <= SXQ / 2u; }   /* a push never makes a reply wait */
static void ed_sync(uint32_t now)
{
    uint8_t st[ED_STATE_N];
    uint32_t i, sent = 0;
    if (!ed.on)
        return;
    if (now - ed.rx_ms > ED_WATCH_MS || !usb.config) {
        ed.on = 0;                         /* 3 s without a request, or no host */
        return;
    }
    if (now - ed.scan_ms < ED_SCAN_MS || !ed_ring_ok())
        return;
    ed.scan_ms = now;
    ed_state_get(st);
    if (memcmp(st, ed.st, sizeof st)) {
        if (st[5] != ed.st[5])
            ed_shadow_track();             /* another selection: the page reads its knobs (DUMP) */
        memcpy(ed.st, st, sizeof st);
        ed_push(ED_P_STATE);
        for (i = 0; i < ED_STATE_N; i++)
            ed_b(st[i]);
        ed_send();
        sent++;
    }
    for (i = 0; i < ED_NV && sent < ED_PUSH_MAX; i++) {   /* round robin: nothing starves */
        uint32_t j = (ed.pos + i) % ED_NV, g = j >= P_COUNT, id = g ? j - P_COUNT : j;
        ed_knob_t x;
        int32_t v = g ? song.g[id] : motion_rest(song.sel, id);
        if (v == ed.v[j])
            continue;
        if (!ed_ring_ok())
            return;
        ed.v[j] = (int16_t)v;
        x.t = g ? 0 : TSEL;
        x.d = g ? &GP[id] : track_desc(TSEL, id);
        ed_push(ED_P_CHANGED);
        ed_b(g ? ED_SC_GLOBAL : ED_SC_TRACK);
        ed_b(g ? 0u : song.sel);
        ed_u14(id);
        ed_value_text(&x, v);
        ed_send();
        sent++;
        ed.pos = (uint8_t)((j + 1u) % ED_NV);
    }
#ifdef ED_HAS_PATTERN
    if (sent < ED_PUSH_MAX && ed_ring_ok())
        ed_pattern_push(ED_PUSH_MAX - sent);
#endif
}

/* ------------------------------------------------------- the main loop's --- */
/* an update's frame (ota.c): F0 pack7(00 59 cmd len24 body chk) F7, pack7 a bit stream LSB first, so its first three
 * wire bytes are 00, 32 and 01 | cmd << 2 (the installer's handshake: F0 00 32 45 ...). ota_take() decodes byte 0 =
 * w0 | (w1 & 1) << 7 and byte 1 = w1 >> 1 | (w2 & 3) << 6 and wants 00 59: exactly these three bytes, so every frame
 * ota_take() could accept matches (and frames under 3 bytes decode to under 7: never one) */
static int ed_ota_frame(const uint8_t *p, uint32_t n)
{
    return n >= 3u && p[0] == 0x00u && p[1] == 0x32u && (p[2] & 3u) == 1u;
}
static void ed_hush(uint32_t now)          /* update traffic: silent ED_SILENCE_MS from now */
{
    if (!ed.hush) {
        ed.on = 0;
#ifdef ED_HAS_BACKUP
        ed_backup_drop();                  /* an uncommitted restore: dropped, its RAM homes reloaded */
#endif
#ifdef ED_HAS_SAMPLES
        ed_sample_drop();                  /* a sample upload: dropped, its slot stays empty */
#endif
    }
    ed.hush = 1;
    ed.hush_ms = now;
}
/* main.c: every main-loop pass before ota_service(), and in its 15 ms wait. FELUCCA_BLE: the BT stack's slice first */
#if WZ_LINK_DIAG
/* WZ_LINK_DIAG=1 (a Wi-Fi diagnostics build): the raw link's diagnostics query, in the update protocol's framing
 * with command 0x12, next to its handshake 0x11 (ota.c): F0 pack7(00 59 12 len24 [01 filter32] chk) F7, answered in
 * the same framing and command with wz_link_diag()'s body (wz_link_diag.c, tools/linkdiag.py). Taken before
 * ed_ota_frame() would read it as update traffic, so the editor stays awake. */
#include "wifi/wz_wifi.h"
#include "ble/headphone_audio.h"
#include "ble/headphone_radio.h"
#ifndef HP_EXTRA_START
#define HP_EXTRA_START 0
#endif
#include "remote_panel.c"          /* command 0x13: the remote panel (injected input, screen text) */
/* After the link's body, the headphone stream's counters, the console's `phones stats`
 * (docs/experiments/headphone-queues.md): 'H', the length, then little-endian u32s: now (ms), the HP_COUNT
 * hp_audio_stats() values (hz frame_b pcm_f sbc_b pcm_max sbc_max drops full early source age_ms pull_ms
 * pull_max_ms gap_ms encode_us prev_drops prev_full prev_pull_ms), radio_ms, starts, dma_late, dma_gap_us
 * (since the previous query: it resets, as the console's does), mix_us (since boot), mix_q_us (the longest
 * render since the previous query; resets), cpu_q8 (render load, 256 = a whole half), halves, packets, active,
 * the ACL RSSI (-127: none), extra_start, then the appended hp_audio_stats() values (bitpool bitpool_min
 * low_frames shed shed_events drop_events queue_ms queue_max_ms), the BR/EDR power level (HP_BT_TX_LEVEL), then
 * the state label (16 bytes, NUL padded). Older readers take the words they know and the label at the end. */
enum { ED_PHONES_N = 1 + HP_COUNT + 13 };
_Static_assert(4u * ED_PHONES_N + 16u <= 255u, "one-byte section length");
static uint32_t ed_diag_phones(uint8_t *o)
{
    unsigned v[HP_COUNT];
    uint32_t w[ED_PHONES_N], n = 0, i;
    const char *label = headphone_radio_label();
    hp_audio_stats(v);
    w[n++] = fm1_ms;
    for (i = 0; i < HP_WIRE_OLD; i++)
        w[n++] = v[i];
    w[n++] = hp_radio_peak();
    w[n++] = hp_starts();
    w[n++] = felucca_dbg.late;
    w[n++] = audio_gap_max / FM1_TICKS_PER_US;
    audio_gap_max = 0;
    w[n++] = felucca_dbg.max_us;
    w[n++] = audio_max_us;
    audio_max_us = 0;
    w[n++] = song.cpu_q8;
    w[n++] = felucca_dbg.halves;
    w[n++] = headphone_audio_packets();
    w[n++] = headphone_audio_active();
    w[n++] = (uint32_t)headphone_radio_rssi();
    w[n++] = HP_EXTRA_START;
    for (i = HP_WIRE_OLD; i < HP_COUNT; i++)
        w[n++] = v[i];
    w[n++] = HP_BT_TX_LEVEL;
    o[0] = 'H';
    o[1] = (uint8_t)(4u * ED_PHONES_N + 16u);
    for (i = 0; i < 4u * ED_PHONES_N; i++)
        o[2 + i] = (uint8_t)(w[i / 4u] >> 8u * (i % 4u));
    for (i = 0; i < 16u; i++)
        o[2 + 4u * ED_PHONES_N + i] = 0;
    for (i = 0; label && i < 15u && label[i]; i++)
        o[2 + 4u * ED_PHONES_N + i] = (uint8_t)label[i];
    return 2u + 4u * ED_PHONES_N + 16u;
}
/* Then why the unit last restarted ('R', 52 bytes, little-endian u32s): the P33 reset source found at this boot (bit 0
 * power-on, 2 watchdog, 6 soft), RST_SRC (bit 5 soft), the boot count, the main loop's breadcrumbs as the reset left
 * them (stage, page, home, UI frames: felucca_dbg prev_*), and the watchdog record (audio.c wz_wdt: the boot that
 * captured it, the radio step it was in, the BT task, the interrupted PC and its UI frame; 0 when none). */
enum { ED_RESET_N = 13 };
static uint32_t ed_diag_reset(uint8_t *o)
{
    uint32_t w[ED_RESET_N] = {felucca_dbg.prev_rst, fm1_boot.rst_src, felucca_dbg.boots, felucca_dbg.prev_stage,
                              felucca_dbg.prev_page, felucca_dbg.prev_home, felucca_dbg.prev_frames};
    uint32_t i;
#if defined(__PI32V2__) && FELUCCA_BLE
    w[7] = wz_wdt.boot;
    w[8] = wz_wdt.saved_op;
    w[9] = wz_wdt.saved_task;
    w[10] = wz_wdt.saved_pc;
    w[11] = wz_wdt.saved_frame;
#endif
    w[12] = fm1_boot.wdt_con;
    o[0] = 'R';
    o[1] = (uint8_t)(4u * ED_RESET_N);
    for (i = 0; i < 4u * ED_RESET_N; i++)
        o[2 + i] = (uint8_t)(w[i / 4u] >> 8u * (i % 4u));
    return 2u + 4u * ED_RESET_N;
}
/* The whole reply always fits: the link's body (WZ_LINK_DIAG_BYTES), then 'H' and 'R' (hardware, 2026-12-08: the 'H'
 * fields had grown past the old 880-byte buffer and the reset record was left out without a word). The wire buffer
 * holds the reply packed seven bits a byte, between F0 and F7. */
enum { ED_DIAG_H = 2 + 4 * ED_PHONES_N + 16, ED_DIAG_R = 2 + 4 * ED_RESET_N,
       ED_DIAG_BODY = WZ_LINK_DIAG_BYTES + ED_DIAG_H + ED_DIAG_R, ED_DIAG_WIRE = 2 + ((7 + ED_DIAG_BODY) * 8 + 6) / 7 };
_Static_assert(ED_DIAG_BODY >= RP_BODY && ED_DIAG_BODY < 65536, "ed_diag holds either reply");
static uint8_t ed_diag[7 + ED_DIAG_BODY] __attribute__((section(".pool"))),
               ed_diag_wire[ED_DIAG_WIRE] __attribute__((section(".pool")));
static int ed_link_diag(const uint8_t *p, uint32_t n)
{
    uint8_t q[16];
    uint32_t d, i, s = 0;
    if (n < 8u || n > 20u || !ed_ota_frame(p, n))
        return 0;
    d = ota_unpack7(p, n, q, sizeof q);
    if (d < 7u || d > sizeof q || q[1] != 0x59u || (q[2] != 0x12u && q[2] != 0x13u) || ota_rd24(q + 3) + 7u != d)
        return 0;
    for (i = 6; i + 1u < d; i++)
        s += q[i];
    if ((uint8_t)~s != q[d - 1u])
        return 0;
    ota_frame_done();                      /* decoded: the slot is free while the reply goes out */
    if (q[2] == 0x13u) {
        const char *ack = rp_cmd(q + 6, d - 7u);
        n = rp_reply(ed_diag + 6, RP_BODY, ack);
    } else {
        n = wz_link_diag(ed_diag + 6, WZ_LINK_DIAG_BYTES, q + 6, d - 7u);
        if (n) {
            n += ed_diag_phones(ed_diag + 6 + n);
            n += ed_diag_reset(ed_diag + 6 + n);
        }
    }
    ed_diag[0] = 0;
    ed_diag[1] = 0x59;
    ed_diag[2] = q[2];
    ed_diag[3] = (uint8_t)n;
    ed_diag[4] = (uint8_t)(n >> 8);
    ed_diag[5] = 0;
    for (i = 0, s = 0; i < n; i++)
        s += ed_diag[6 + i];
    ed_diag[6 + n] = (uint8_t)~s;
    ed_diag_wire[0] = 0xF0;
    i = 1u + ota_pack7(ed_diag, 7u + n, ed_diag_wire + 1);
    ed_diag_wire[i++] = 0xF7;
    ota_wire_send(ed_diag_wire, i);
    return 1;
}
#endif
static void ed_service(void)
{
    const uint8_t *p;
    uint32_t n, now;
#if FELUCCA_BLE
    bt_service();                          /* bt_page.c: the BT stack's slice, then the core's Bluetooth work */
#endif
    now = fm1_ms;
    if (ed.hush && now - ed.call_ms > ED_STALL_MS)
        ed.hush_ms = now;                  /* the main loop was held (an update session): silent from now */
    ed.call_ms = now;
#if WZ_LINK_DIAG
    rp_service();                          /* the remote panel: its taps end on time */
#endif
    if (ed.hush && now - ed.hush_ms >= ED_SILENCE_MS)
        ed.hush = 0;
    if (usb.ota_req)
        ed_hush(now);                      /* the upgrade command (main.c takes it after this) */
    if (ota_frame_get(&p, &n)) {
#if WZ_LINK_DIAG
        if (ed_link_diag(p, n))
            ;                              /* the link diagnostics query: answered, freed */
        else
#endif
        if (p[0] != ED_H0) {
            if (ed_ota_frame(p, n))
                ed_hush(now);              /* update traffic: left for ota_take() */
                                           /* (other SysEx, F0 7E ...: not ours, ota_take frees it, no silence) */
        } else if (n >= ED_HDR_N && p[1] == ED_H1 && p[2] == ED_H2) {
            if (ed.hush || n < ED_MIN_FRAME) {
                ota_frame_done();          /* silent, or too short: freed unanswered */
            } else if (n <= sizeof ed.req) {
                memcpy(ed.req, p, n);
                ota_frame_done();          /* the slot free while the reply goes out */
                ed_handle(ed.req, n, now);
            } else {
                ed_handle(p, n, now);      /* a long one read in place */
                ota_frame_done();
            }
        }                                  /* (another 7D frame: not ours, ota_take frees it) */
    }
    if (ed.hush)
        return;
    if (ed.last && now - ed.rx_ms > ED_DUP_MS)
        ed.last = 0;                       /* the duplicate memory forgets */
#ifdef ED_HAS_BACKUP
    ed_backup_poll();
#endif
#ifdef ED_HAS_SAMPLES
    ed_sample_poll();
#endif
    ed_sync(now);
}

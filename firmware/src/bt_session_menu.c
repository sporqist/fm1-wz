/* SPDX-License-Identifier: GPL-3.0-only */
/* Independent guest cursor. Only the leader resolves the address into a
 * project object. A query fits in one FM-Link write; labels and formatted
 * values are fetched separately, correlated by the leader's view token. */
static const char *const WS_TITLES[] = {
    "STEP GRID", "SOUND",      "MIX",      "EFFECTS",   "LFO",  "PATTERN", "STEP DETAIL", "PARAMETER LOCK",
    "PRESETS",   "VARIATIONS", "PROJECTS", "MASTER FX", "SONG", "MOTION",  "GRIDS",       "TRANSPORT"};
static const uint8_t WS_SOUND_IDS[] = {P_MODEL, P_E0,   P_E1,   P_E2,    P_E3,     P_E4,    P_E5,
                                       P_E6,    P_E7,   P_LSET, P_LKEY,  P_LLEVEL, P_LTUNE, P_LDEC,
                                       P_SATK,  P_SSUS, P_SREL, P_SLOOP, P_SPLAY,  P_SCUT};
static const uint8_t WS_MIX_IDS[] = {P_LEVEL, P_PAN, P_MUTE, P_CHOKE, P_NOTE, P_PRIO, P_DUCK};
static const uint8_t WS_FX_IDS[] = {P_DIST,   P_CHOR, P_DLY,   P_REV,    P_FTYPE,   P_FCUT,   P_FRESO,
                                    P_FENV,   P_FDEC, P_ITYPE, P_IA,     P_IB,      P_IC,     P_IMIX,
                                    P_SRR,    P_SLCR, P_SLPAT, P_SLRATE, P_SLDEPTH, P_RMODEL, P_RTUNE,
                                    P_RDECAY, P_RMIX, P_RTONE, P_RSTRCT, P_RPOS,    P_RKEY};
static const uint8_t WS_PATTERN_IDS[] = {P_SLEN, P_SDIV, P_SSWING, P_SRC};
static const uint8_t WS_ROUTING_IDS[] = {P_LSRC1,    P_LSRC2,  P_LS3SRC,  P_LS3DEST,
                                         P_LS3DEPTH, P_LS4SRC, P_LS4DEST, P_LS4DEPTH};
static const uint8_t WS_GRIDS_IDS[] = {G_GMODE,  G_GX,     G_GY,    G_GCHAOS, G_GFILL1,
                                       G_GFILL2, G_GFILL3, G_GLEN1, G_GLEN2,  G_GLEN3};
static const uint8_t WS_MASTER_IDS[] = {G_BPM,   G_SWING, G_DTIME, G_DFDBK, G_DCOLOR, G_DMIX,  G_DMODE,
                                        G_RTYPE, G_RSIZE, G_RDAMP, G_CRATE, G_CDEPTH, G_CSRC,  G_CTHR,
                                        G_CRAT,  G_CREL,  G_CATK,  G_CKNEE, G_CMKUP,  G_CGHOST};
static const char *const WS_STEP_NAMES[] = {"GATE",      "ACCENT", "NOTE",  "RATCHET",
                                            "CONDITION", "NUDGE",  "SLIDE", "TIE"};
static const uint8_t WS_FIELDS[] = {1,
                                    sizeof WS_SOUND_IDS,
                                    sizeof WS_MIX_IDS,
                                    sizeof WS_FX_IDS,
                                    LF_N * 2 + sizeof WS_ROUTING_IDS,
                                    sizeof WS_PATTERN_IDS,
                                    8,
                                    P_COUNT,
                                    2,
                                    1,
#if FELUCCA_HEADPHONE_AUDIO
                                    5,
#else
                                    3,
#endif
                                    sizeof WS_MASTER_IDS,
                                    5,
                                    2,
                                    sizeof WS_GRIDS_IDS,
                                    3};
_Static_assert(PRE_NID <= 256 && P_COUNT <= 255 && NSTEP <= 256, "session cursor address size");
static int ws_targets(unsigned section)
{
    switch (section) {
    case WS_STEP:
    case WS_LOCK: return NSTEP;
    case WS_PRESET: return PRE_NID;
    case WS_VARIATION: return VAR_N;
    case WS_PROJECT: return 4;
    case WS_SONG: return CHAIN_ROWS;
    default: return 1;
    }
}
static unsigned ws_param(ws_cursor_t c)
{
    switch (c.section) {
    case WS_SOUND: return WS_SOUND_IDS[c.field];
    case WS_MIX: return WS_MIX_IDS[c.field];
    case WS_EFFECT: return WS_FX_IDS[c.field];
    case WS_LFO: return c.field < 2 * LF_N ? P_LFO1 + c.field : WS_ROUTING_IDS[c.field - 2 * LF_N];
    case WS_PATTERN: return WS_PATTERN_IDS[c.field];
    case WS_MASTER: return WS_MASTER_IDS[c.field];
    case WS_GRIDS: return WS_GRIDS_IDS[c.field];
    default: return c.field;
    }
}
enum { WS_CAN_TURN = 1, WS_CAN_APPLY = 2, WS_CAN_CLEAR = 4, WS_IS_LOCKED = 8 };
typedef struct {
    const char *label;
    const param_desc_t *desc;
    int16_t v;
    uint8_t flags;
    uint32_t identity;
    char text[32];
} ws_item_t;

static int ws_step_value(step_t s, unsigned field)
{
    switch (field) {
    case 0: return s.on;
    case 1: return s.acc;
    case 2: return s.nt + 60;
    case 3: return s.rat + 1;
    case 4: return cond_pos(s.cond);
    case 5: return s.micro;
    case 6: return s.slide;
    default: return s.tie;
    }
}
static void ws_step_set(track_t *t, ws_cursor_t c, int value)
{
    step_t *s = &t->step[c.target];
    switch (c.field) {
    case 0:
        if (s->on != clamp(value, 0, 1))
            toggle_track_step(t, c.target);
        break;
    case 1: s->acc = clamp(value, 0, 1); break;
    case 2: s->nt = (int8_t)(clamp(value, 0, 127) - 60); break;
    case 3: s->rat = clamp(value, 1, 4) - 1; break;
    case 4: s->cond = (uint8_t)cond_store(clamp(value, 0, COND_MAX)); break;
    case 5: s->micro = (int8_t)clamp(value, -MICRO_MAX, MICRO_MAX); break;
    case 6: s->slide = clamp(value, 0, 1); break;
    case 7: s->tie = clamp(value, 0, 1); break;
    }
}

/* Short snapshot under the audio IRQ guard. Project checksums here are the
 * stored word; the normal load/save routines perform the full validation. */
static void ws_item(ws_cursor_t c, ws_item_t *x, uint32_t destination)
{
    track_t *t = &trk[c.track];
    uint32_t id = ws_param(c);
    memset(x, 0, sizeof *x);
    x->identity = (uint32_t)(proj_loaded() + 1) | (uint32_t)var_cur << 3 | (uint32_t)t->p[P_MODEL] << 8 |
                  (uint32_t)t->p[P_ITYPE] << 16 | (uint32_t)t->p[P_RMODEL] << 24;
    if (c.section == WS_TRANSPORT) {
        static const char *const labels[] = {"PLAY", "STOP", "PLAY SONG"};
        x->label = labels[c.field];
        int running = song.playing || chain_busy();
        const char *state = transport_req == 1 ? "STARTING" : transport_req == 2 ? "STOPPING" :
                            running ? "RUNNING" : "STOPPED";
        str_cpy(x->text, state, sizeof x->text);
        x->v = (int16_t)running;
        if (!transport_req && (c.field == 1) == running)
            x->flags = WS_CAN_APPLY;
    } else if (c.section == WS_MOTION) {
        x->label = c.field ? "CLEAR" : "PLAY";
        x->v = (int16_t)(c.field ? motion_count(c.track) : (mo.b.on >> c.track) & 1u);
        if (!chain_busy())
            x->flags = c.field ? (x->v ? WS_CAN_APPLY : 0) : WS_CAN_TURN;
    } else if (c.section == WS_SONG) {
        static const char *const labels[] = {"SLOT", "REPEATS", "LOOP", "ADD ROW", "DELETE ROW"};
        x->label = labels[c.field];
        unsigned rows = chain.cfg.count;
        x->identity ^= rows * 193u;
        if (c.field == 2) {
            x->v = chain.cfg.loop;
            x->flags = WS_CAN_TURN;
        } else if (c.target < rows) {
            chain_row_t r = chain.cfg.row[c.target];
            x->identity ^= (r.slot | (unsigned)r.repeat << 3) * 65537u;
            x->v = c.field == 1 ? r.repeat : r.slot + 1;
            x->flags = c.field < 2 ? WS_CAN_TURN : c.field == 4 ? WS_CAN_APPLY : 0;
            if (c.field != 1) {
                x->text[0] = 'A' + r.slot;
                x->text[1] = 0;
            }
        } else {
            str_cpy(x->text, "EMPTY", sizeof x->text);
            if (c.field == 3 && c.target == rows)
                x->flags = WS_CAN_APPLY;
        }
        if (chain_busy())
            x->flags = 0;
    } else if (c.section == WS_PROJECT || c.section == WS_VARIATION || c.section == WS_PRESET) {
        x->flags = WS_CAN_APPLY;
        if (c.section == WS_VARIATION || (c.section == WS_PROJECT && c.field == 2))
            x->identity ^= (cue.q_slot | (unsigned)cue.q_var << 4 | (unsigned)cue.now << 8) * 65537u;
        if (c.section == WS_PROJECT) {
#if FELUCCA_HEADPHONE_AUDIO
            if (c.field == WS_SAVE_HOST || c.field >= WS_SAVE_GUEST) {
                x->label = c.field == WS_SAVE_HOST ? "SAVE HOST" :
                           c.field == WS_SAVE_GUEST ? "SAVE GUEST" : "RECOVER";
                x->identity = destination;
                str_cpy(x->text, destination ? "OCCUPIED" : "EMPTY", sizeof x->text);
                if (!flash_ok || chain_busy() || transport_busy() || ws_file_active())
                    x->flags = 0;
                return;
            }
#else
            (void)destination;
#endif
            static const char *const actions[] = {"SAVE SLOT", "LOAD SLOT", "CUE SLOT"};
            const project_t *p = &proj_slot[c.target];
            x->label = actions[c.field];
            if (!c.field && p->magic == PROJ_MAGIC)
                x->label = "OVERWRITE";
            x->identity ^= p->sum;
            if (p->magic == PROJ_MAGIC)
                proj_name_get(x->text, p->name);
            else {
                str_cpy(x->text, "EMPTY", sizeof x->text);
                if (c.field)
                    x->flags = 0;
            }
            if (chain_busy() || (c.field < 2 && transport_busy()))
                x->flags = 0;
#if FELUCCA_FLASH
            if (!flash_ok && c.field == 0)
                x->flags = 0;
#endif
        } else if (c.section == WS_VARIATION) {
            x->label = "CUE VAR";
            const char *state = cue.q_var == c.target + 1u           ? "QUEUED"
                                : !cue.q_slot && var_cur == c.target ? "CURRENT"
                                                                     : "READY";
            str_cpy(x->text, state, sizeof x->text);
            if (proj_loaded() < 0 || chain_busy())
                x->flags = 0;
        } else {
            preset_t p;
            if (c.field == 2) {
                x->flags = WS_CAN_TURN;
                x->v = t->pre;
                if (preset_get(t->pre, &p)) str_cpy(x->text, p.name, sizeof x->text);
                return;
            }
            x->label = c.field ? "STORE USER" : "LOAD SOUND";
            if (c.target >= PRE_NFACT)
                x->identity ^= proj_hash(&upr.s[c.target - PRE_NFACT], sizeof upr.s[0]);
            for (unsigned i = 0; i < P_COUNT; i++)
                x->identity = (x->identity ^ (uint16_t)motion_rest(c.track, i)) * 16777619u;
            if (preset_get(c.target, &p))
                str_cpy(x->text, p.name, sizeof x->text);
            else {
                str_cpy(x->text, "EMPTY", sizeof x->text);
                if (!c.field)
                    x->flags = 0;
            }
            if (c.field && (c.target < PRE_NFACT || transport_busy()))
                x->flags = 0;
#if FELUCCA_FLASH
            if (c.field && !flash_ok)
                x->flags = 0;
#endif
        }
    } else if (c.section == WS_STEP) {
        x->label = WS_STEP_NAMES[c.field];
        step_t step = t->step[c.target];
        x->v = (int16_t)ws_step_value(step, c.field);
        if (c.field == 4)
            cond_format(step.cond, x->text);
        if (c.target < t->p[P_SLEN] && !view_src(t) && !chain_busy())
            x->flags = WS_CAN_TURN;
    } else {
        int global = c.section == WS_MASTER || c.section == WS_GRIDS;
        x->desc = global ? &GP[id] : track_desc(t, id);
        if (x->desc->fmt == F_SLOT || x->desc->fmt == F_LSLOT)
            x->identity ^= (unsigned)t->p[x->desc->fmt == F_SLOT ? P_E4 : P_LSET] * 65537u;
        if (x->desc->fmt == F_LRATE1 || x->desc->fmt == F_LRATE2) {
            unsigned lfo = x->desc->fmt == F_LRATE1 ? P_LFO1 : P_LFO2;
            x->identity ^= (unsigned)t->p[lfo + LF_MODE] * 65537u;
        }
        if (x->desc->fmt == F_CMKUP)
            x->identity ^= (unsigned)song.g[G_CTHR] * 65537u;
        x->label = param_label(x->desc);
        x->v = global ? session_value(LIVE_GLOBAL, 0, id, song.g[id]) :
                        session_value(LIVE_KNOB, c.track, id, motion_rest(c.track, id));
        if (x->label && x->label[0] != '-' && x->desc->max > x->desc->min)
            x->flags = WS_CAN_TURN;
#if FELUCCA_HEADPHONE_AUDIO
        if (c.target == 1 && c.section == WS_MIX && id == P_LEVEL)
            x->identity ^= (unsigned)session_value(LIVE_KNOB, c.track, P_MUTE, t->p[P_MUTE]) << 30;
#endif
        if ((c.section == WS_PATTERN && chain_busy()) ||
            (c.section == WS_MASTER && id == G_BPM && song.g[G_CLOCK]))
            x->flags = 0;
        if (c.section == WS_SOUND && c.field >= 14 && t->p[P_MODEL] != DM_SMPL)
            x->flags = 0;
        if (c.section == WS_LOCK) {
            if (!motion_param(id) || c.target >= t->p[P_SLEN] || view_src(t) || chain_busy())
                x->flags = 0;
            else if (lock_get(c.track, c.target, id, &x->v))
                x->flags |= WS_IS_LOCKED | WS_CAN_CLEAR;
            else if (x->flags)
                x->flags |= WS_CAN_APPLY;
        }
    }
    if (!x->label)
        x->label = "-";
    if (UI_RESTORING() || ui.confirm)
        x->flags = 0;
}

/* Include the object, the specific field's value, and its editability. A
 * simultaneous change elsewhere on the track does not invalidate this knob. */
static uint32_t ws_stamp(const ws_item_t *x)
{
    return (x->identity * 16777619u ^ (uint16_t)x->v) * 16777619u ^ x->flags;
}

static uint8_t ws_apply(ws_cursor_t c, const ws_item_t *x, unsigned op, int delta)
{
    track_t *t = &trk[c.track];
    unsigned id = ws_param(c);
    if (op == WS_CLEAR) {
        uint32_t ids[MO_W] = {0};
        ids[id >> 5] = 1u << (id & 31);
        lock_clear_step(c.track, c.target, ids);
    } else if (c.section == WS_TRANSPORT) {
        if (c.field == 2) {
            if (chain_prepare())
                return WS_REFUSED;
        } else
            transport_req = c.field == 0 ? 1 : 2;
    } else if (c.section == WS_MOTION) {
        if (c.field)
            motion_clear(c.track);
        else
            motion_set_play(c.track, delta > 0);
    } else if (c.section == WS_SONG) {
        chain_config_t *s = &chain.cfg;
        if (c.field == 0)
            s->row[c.target].slot = (uint8_t)clamp(x->v - 1 + delta, 0, 3);
        else if (c.field == 1)
            s->row[c.target].repeat = (uint8_t)clamp(x->v + delta, 1, 16);
        else if (c.field == 2)
            s->loop = delta > 0;
        else if (c.field == 3) {
            s->row[s->count] = (chain_row_t){s->count ? s->row[s->count - 1].slot : 0, 1};
            ++s->count;
        } else {
            for (unsigned i = c.target; i + 1u < s->count; i++)
                s->row[i] = s->row[i + 1];
            --s->count;
            if (ui.song_row > s->count)
                ui.song_row = s->count;
        }
    } else if (c.section == WS_PROJECT) {
        if (c.field == 0) {
            project_save_go(c.target);
            if (!str_eq(ui.msg, "SAVED") && !str_eq(ui.msg, "SAVED (RAM)"))
                return WS_REFUSED;
        } else if (c.field == 1) {
            if (!proj_ok(&proj_slot[c.target]))
                return WS_REFUSED;
            if (slot_dirty(c.target) || ((int)c.target == proj_loaded() && live_globals_edited()))
                project_discard(c.target);
            uint8_t selected = song.sel;
            int16_t clock = song.g[G_CLOCK];
            proj_load_from(c.target);
            song.sel = selected;
            song.g[G_CLOCK] = clock;
            if (!str_eq(ui.msg, "LOADED") && !str_eq(ui.msg, "LOCKS LOST") &&
                !str_eq(ui.msg, "VARIATIONS LOST"))
                return WS_REFUSED;
        } else if (cue_slot(c.target))
            return WS_REFUSED;
    } else if (c.section == WS_VARIATION) {
        if (cue_var(c.target))
            return WS_REFUSED;
    } else if (c.section == WS_PRESET) {
        if (c.field == 2) {
#if WZ_WIFI_SESSION
            if (delta >= WZ_SOUND_ID)
                return wz_sound_load(c.track, (unsigned)delta - WZ_SOUND_ID, 1) ? WS_OK : WS_REFUSED;
#endif
            uint32_t id = t->pre;
            if (delta < -255 || delta > 255) return WS_REFUSED;
            for (; delta; delta += delta > 0 ? -1 : 1)
                id = preset_step(t, id, delta);
            if (id >= PRE_NID) return WS_REFUSED;
            c.target = (uint8_t)id;
            c.field = 0;
        }
#if FELUCCA_HEADPHONE_AUDIO
        /* Raw legacy LOAD has no staged peer acknowledgement. A user
         * sampler patch may reference a bank the guest never received. */
        if (!c.field && c.target >= PRE_NFACT && (song.playing || transport_req == 1)) {
            const upr_slot_t *u = &upr.s[c.target - PRE_NFACT];
            if (u->model == DM_SMPL && upr_knob(u, 4) >= SMP_NSETS &&
                (motion_rest(c.track, P_MODEL) != DM_SMPL || motion_rest(c.track, P_E4) != upr_knob(u, 4)))
                return WS_REFUSED;
        }
#endif
        if (c.field ? preset_user_save(c.target - PRE_NFACT, t) < 0 : preset_load(t, c.target) < 0)
            return WS_REFUSED;
        if (c.field) {
            t->pre = c.target;
            t->pre_ed = 0;
        }
    } else if (c.section == WS_STEP) {
        ws_step_set(t, c, x->v + delta);
    } else {
        int v = op == WS_APPLY ? x->v : param_turn(x->desc, x->v, delta);
        if (x->desc->fmt == F_SLOT || x->desc->fmt == F_LSLOT) {
            unsigned set = (unsigned)t->p[x->desc->fmt == F_SLOT ? P_E4 : P_LSET];
            int count = (int)smp_slot_count(set);
            if (!count)
                return WS_REFUSED;
            v = SMP_SLOT_V(clamp(smp_slot_of(set, x->v) + delta, 0, count - 1));
        }
#if FELUCCA_HEADPHONE_AUDIO
        /* Include lock turns and APPLY before lock_set packs the step
         * and value. A declined turn must never be acknowledged as OK. */
        if ((c.section == WS_SOUND || c.section == WS_LOCK) && !session_asset_ok(c.track, id, v))
            return WS_REFUSED;
        if (c.target == 1 && (c.section == WS_MIX || c.section == WS_PATTERN)) {
            /* Match TRACKS' first LEVEL turn on mute and armed motion recording. */
            if (id == P_LEVEL && session_value(LIVE_KNOB, c.track, P_MUTE, t->p[P_MUTE])) {
                if (!session_control(LIVE_KNOB, c.track, P_MUTE, 0, 0)) t->p[P_MUTE] = 0;
            } else if (!session_control(LIVE_KNOB, c.track, id, v, (song.rec >> c.track) & 1u)) {
                t->p[id] = (int16_t)v;
                motion_capture(t, id);
            }
            if (!mix_mode()) /* TRACKS invalidates level, mute and length per row. */
                ui.force = 1;
            return WS_OK;
        }
#endif
        if (c.section == WS_LOCK) {
            if (!(x->flags & WS_IS_LOCKED) && mo.b.count >= LK_MAX)
                return WS_FULL;
            lock_set(c.track, c.target, id, clamp(v, -64, 127));
        } else if (c.section == WS_MASTER || c.section == WS_GRIDS) {
            if (!session_control(LIVE_GLOBAL, 0, id, v, 0)) song.g[id] = (int16_t)v;
        } else if (remote_track_set(c.track, id, v))
            return WS_REFUSED;
    }
    ui.force = 1;
    return WS_OK;
}

/* Project confirmation includes the unsaved work that it commits or discards.
 * Call outside the audio IRQ guard. */
static uint32_t ws_live_stamp(ws_cursor_t c)
{
#if FELUCCA_HEADPHONE_AUDIO
    if (c.section == WS_PROJECT && c.field == WS_RECOVER_HOST)
        return ss_recovery_stamp();
#endif
    if (c.section != WS_PROJECT || c.field >= 2 || transport_busy())
        return 0;
    return live_sum() ^ proj_hash(song.g, sizeof song.g) ^ proj_hash(chain.name, sizeof chain.name);
}

/* Query wire layout: tag, {track,section,field,target}, request:u32,
 * token:u32, op, signed turn:i16. Reply: tag, request:u32, token:u32,
 * flags/status, ten bytes of label or value. A repeated write reports the
 * previous result, or a conflict if the addressed state changed again. */
static int ws_serve(ws_peer_t *m, const uint8_t *p, uint8_t reply[20])
{
    ws_cursor_t c = {p[1], p[2], p[3], p[4]};
    unsigned op = p[13];
    int native = 0;
#if FELUCCA_HEADPHONE_AUDIO
    native = c.target == 1 && ((c.section == WS_MIX && c.field < 2) ||
                              (c.section == WS_PATTERN && !c.field) ||
                              (c.section == WS_PRESET && c.field == 2)) && (op == WS_VALUE || op == WS_TURN);
#endif
    if (!c.section || c.section >= WS_SECTIONS || c.track >= NTRK ||
        (!native && (c.field >= WS_FIELDS[c.section] || c.target >= ws_targets(c.section))) || op > WS_CLEAR)
        return 0;
    uint32_t req = fml_rd32(p + 5), token = fml_rd32(p + 9);
    int delta = (int16_t)(p[14] | (uint16_t)p[15] << 8);
    uint8_t status = WS_OK;
    ws_item_t x;
    if (!native) m->valid = 0;
    uint32_t live = ws_live_stamp(c);
    uint32_t destination = 0;
#if FELUCCA_HEADPHONE_AUDIO
    int save = c.section == WS_PROJECT && (c.field == WS_SAVE_HOST || c.field >= WS_SAVE_GUEST);
    if (save) destination = ss_slot_stamp(c.target);
#endif
    fm1_irq_off();
    ws.guarded = 1;
    ws_item(c, &x, destination);
#if FELUCCA_HEADPHONE_AUDIO
    int permitted = (c.section > WS_PRESET && c.section != WS_MOTION) ||
                    ws_owned(c.track, m == &ws.peer[0]);
    if (!permitted)
        x.flags = 0;
    if (c.section == WS_PROJECT && c.field == WS_RECOVER_HOST && !live) {
        x.flags = 0;
        str_cpy(x.text, "NO BACKUP", sizeof x.text);
    }
#endif
    x.identity ^= live;
#if WZ_WIFI_SESSION
    int sound = native && c.section == WS_PRESET && delta >= WZ_SOUND_ID;
    uint32_t patch = sound ? wz_sound_stamp(c.track, (unsigned)delta - WZ_SOUND_ID) : 0;
    x.identity ^= patch;
#endif
    int same =
        !memcmp(&m->grant_cursor, &c, sizeof c) && m->context == ws_stamp(&x) && fm1_ms - m->heard < 1000u;
    if (op >= WS_TURN) {
#if FELUCCA_HEADPHONE_AUDIO
        if (!permitted)
            status = WS_REFUSED;
        else
#endif
        if (req == m->last_write && token == m->last_token && token)
            status = (same
#if FELUCCA_HEADPHONE_AUDIO
                      || (save && !memcmp(&c, &m->grant_cursor, sizeof c))
#endif
                      ) ? m->last_status : WS_CHANGED;
        else {
            if (!same || !token || token != m->grant || fm1_ms - m->heard >= 1000u)
                status = WS_CHANGED;
            else if (!(x.flags & (1u << (op - WS_TURN))))
                status = WS_BUSY;
#if FELUCCA_HEADPHONE_AUDIO
            else if (ws_file_active())
                status = WS_BUSY;
#endif
            else {
                /* Long project operations run with audio interrupts enabled.
                 * The short track edits validate and mutate in one guard. */
                if (c.section == WS_PROJECT || c.section == WS_VARIATION || c.section == WS_TRANSPORT ||
                    (c.section == WS_PRESET && c.field)) {
                    ws.guarded = 0;
                    fm1_irq_on();
                }
                uint8_t rejected = ws.rejected;
#if FELUCCA_HEADPHONE_AUDIO
                if (save) {
                    if (c.field == WS_SAVE_GUEST)
                        status = ws_file_start(m, c.target, destination);
                    else
                        status = (c.field == WS_SAVE_HOST ? ss_local_save(c.target) : ss_recovery_load(c.target)) ?
                                 WS_OK : WS_REFUSED;
                    destination = ss_slot_stamp(c.target);
                } else
#endif
                    status = ws_apply(c, &x, op, delta);
                if (ws.rejected != rejected) status = WS_BUSY;
                if (c.section == WS_PROJECT)
                    live = ws_live_stamp(c);
                fm1_irq_off();
                ws.guarded = 1;
            }
            m->last_write = req;
            m->last_token = token;
            m->last_status = status;
            same = 0;
        }
        ws_item(c, &x, destination);
        x.identity ^= live;
#if WZ_WIFI_SESSION
        x.identity ^= patch;
#endif
    }
    ws.guarded = 0;
    fm1_irq_on();
    if (!same) {
        if (!++m->grant)
            ++m->grant;
        m->grant_cursor = c;
        m->context = ws_stamp(&x);
    }
    m->heard = fm1_ms;
    reply[0] = WS_RESULT;
    fml_wr32(reply + 1, req);
    fml_wr32(reply + 5, m->grant);
    reply[9] = (uint8_t)(x.flags | status << 4 | (native ? 128u : 0u));
#if WZ_WIFI_SESSION
    if (sound) {
        fml_wr32(reply + 10, patch);
        reply[18] = (uint8_t)delta;
        reply[19] = 0x57;
        return 1;
    }
#endif
    const char *s = x.label;
    if (op != WS_LABEL) {
        if (!x.text[0]) {
            if (x.desc) {
                const char *unit = "";
                param_format_track(&trk[c.track], x.desc, x.v, x.text, &unit);
                unsigned len = str_len(x.text);
                str_cpy(x.text + len, unit, sizeof x.text - len);
            } else
                fmt_int(x.text, x.v);
        }
        s = x.text;
    }
    for (unsigned i = 0; i < 10 && s[i]; i++)
        reply[10 + i] = (uint8_t)s[i];
    return 1;
}

static void ws_menu_reset(void)
{
    ws.menu.labelled = ws.menu.valued = 0;
    ws.menu.confirmed = 0;
    ws.menu.done = 0;
    ws.menu.turning = 0;
    ws.menu.op = WS_LABEL;
    ws.menu.status = WS_OK;
    ws.menu.delta = ws.menu.queued = 0;
    ws_refresh();
}

static void ws_menu_request(unsigned op, int delta)
{
    ws.menu.op = (uint8_t)op;
    ws.menu.delta = (int16_t)delta;
    ws.menu.confirmed = 0;
    ws.menu.done = 0;
    ++ws.request;
    ws.sent = fm1_ms - 150u;
}

static void ws_menu_result(const uint8_t *p)
{
    ws_menu_t *m = &ws.menu;
    if (!m->cursor.section || fml_rd32(p + 1) != ws.request) return;
#if FELUCCA_HEADPHONE_AUDIO
    if ((p[9] >> 4) == WS_SAVING && m->op == WS_APPLY) {
        ws.heard = fm1_ms;
        return; /* poll the original request/grant until the destination commits */
    }
#endif
    uint32_t token = fml_rd32(p + 5);
    if (token != ws.token) {
        if (m->op < WS_TURN) {
            m->queued = 0;
            m->turning = 0;
        }
        m->confirmed = 0;
        m->labelled = m->valued = 0;
    }
    ws.token = token;
    ws.heard = fm1_ms;
    char *dst = m->op == WS_LABEL ? m->label : m->value;
    memcpy(dst, p + 10, 10);
    dst[10] = 0;
    m->flags = p[9] & 15u;
    if (m->status == WS_TIMEOUT)
        m->status = WS_OK;
    if (m->op >= WS_TURN) {
        m->status = p[9] >> 4;
        m->done = m->op >= WS_APPLY && m->status == WS_OK;
        m->turning = m->op == WS_TURN && m->status == WS_OK;
        if (m->status)
            m->queued = 0;
    }
    if (m->op == WS_LABEL)
        m->labelled = 1;
    else
        m->valued = 1;
    ++ws.request; /* a duplicate reply cannot become the next field */
    m->op = m->labelled ? WS_VALUE : WS_LABEL;
    if (!m->labelled || !m->valued)
        ws.sent = fm1_ms - 150u;
    else if (m->queued) {
        int delta = m->queued;
        m->queued = 0;
        ws_menu_request(WS_TURN, delta);
    }
}

static void ws_menu_receive(const uint8_t *p, unsigned n)
{
    if (!ws.mode || !ws_live()) return;
    if (p[0] == WS_QUERY && n == 16 &&
#if FELUCCA_HEADPHONE_AUDIO
        ((p[2] == WS_PROJECT && p[3] == WS_SAVE_GUEST) == (ws.mode == WS_EDIT)) &&
        ((ws.mode == WS_EDIT) == (song.g[G_CLOCK] == CLK_LINK))) {
#else
        ws.mode == WS_SHARE && song.g[G_CLOCK] != CLK_LINK) {
#endif
        uint8_t reply[20] = {0};
        if (ws_serve(&ws.peer[0], p, reply)) ble_fml_send(reply, sizeof reply);
    } else if (p[0] == WS_RESULT && n == 20 &&
#if FELUCCA_HEADPHONE_AUDIO
               ((ws.menu.cursor.section == WS_PROJECT && ws.menu.cursor.field == WS_SAVE_GUEST) ||
                ws.mode == WS_EDIT) && ((ws.mode == WS_EDIT) == (song.g[G_CLOCK] == CLK_LINK)))
#else
               ws.mode == WS_EDIT && song.g[G_CLOCK] == CLK_LINK)
#endif
    {
#if FELUCCA_HEADPHONE_AUDIO
        if (p[9] & 128u) ws_knob_result(p);
        else
#endif
            ws_menu_result(p);
    }
}

static void ws_menu_frame(void)
{
    ws_menu_t *m = &ws.menu;
    if ((m->labelled || m->valued || m->op >= WS_TURN) &&
        fm1_ms - ws.heard >= (m->op >= WS_TURN ? 1800u : 1000u)) {
        ws_menu_reset();
        m->status = WS_TIMEOUT;
    }
    if (fm1_ms - ws.sent < (m->op >= WS_TURN ? 45u : 150u))
        return;
    ws_cursor_t c = m->cursor;
    uint8_t msg[16] = {WS_QUERY, c.track, c.section, c.field, c.target};
    fml_wr32(msg + 5, ws.request);
    fml_wr32(msg + 9, ws.token);
    msg[13] = m->op;
    msg[14] = (uint8_t)m->delta;
    msg[15] = (uint8_t)((uint16_t)m->delta >> 8);
#if FELUCCA_HEADPHONE_AUDIO
    int guest_target = c.section == WS_PROJECT && c.field == WS_SAVE_GUEST;
    if (guest_target == (ws.mode == WS_EDIT)) {
        uint8_t reply[20] = {0};
        ws.sent = fm1_ms;
        if (ws_serve(&ws.peer[1], msg, reply)) ws_menu_result(reply);
        return;
    }
#endif
    if (ble_fml_send(msg, sizeof msg)) ws.sent = fm1_ms;
}

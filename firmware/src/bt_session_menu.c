/* SPDX-License-Identifier: GPL-3.0-only */
/* The guest's independent cursor on the leader's project page: the slots' SAVE, LOAD and CUE, SAVE GUEST and the
 * RECOVER row, and the variation cue. A guest's sound load (wz_sounds.c) uses the same query with its own grant.
 * Only the leader resolves the address into a project object. A query fits in one FM-Link write; labels and
 * formatted values are fetched separately, correlated by the leader's grant. */
static const char *const WS_TITLES[] = {"VARIATIONS", "PROJECTS"};
_Static_assert(PRE_NID <= 256 && NSTEP <= 256, "session cursor address size");

static unsigned ws_fields(unsigned section)
{
    if (section != WS_PROJECT) return 1;
#if FELUCCA_HEADPHONE_AUDIO
    return 5;
#else
    return 3;
#endif
}
static unsigned ws_targets(unsigned section) { return section == WS_VARIATION ? VAR_N : 4; }
static int ws_address(ws_cursor_t c)
{
    return (c.section == WS_PROJECT || c.section == WS_VARIATION) && c.field < ws_fields(c.section) &&
           c.target < ws_targets(c.section);
}

enum { WS_CAN_TURN = 1, WS_CAN_APPLY = 2 };
typedef struct {
    const char *label;
    int16_t v;
    uint8_t flags;
    uint32_t identity;
    char text[32];
} ws_item_t;

/* Short snapshot under the audio IRQ guard. Project checksums here are the
 * stored word; the normal load/save routines perform the full validation. */
static void ws_item(ws_cursor_t c, ws_item_t *x, uint32_t destination)
{
    track_t *t = &trk[c.track];
    memset(x, 0, sizeof *x);
    x->identity = (uint32_t)(proj_loaded() + 1) | (uint32_t)var_cur << 3 | (uint32_t)t->p[P_MODEL] << 8 |
                  (uint32_t)t->p[P_ITYPE] << 16 | (uint32_t)t->p[P_RMODEL] << 24;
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
    } else {                                     /* a sound load: the track's current preset */
        preset_t p;
        x->flags = WS_CAN_TURN;
        x->v = t->pre;
        if (preset_get(t->pre, &p)) str_cpy(x->text, p.name, sizeof x->text);
        return;
    }
    if (!x->label)
        x->label = "-";
    if (UI_RESTORING() || ui.confirm)
        x->flags = 0;
}

/* Include the object, the specific field's value, and its editability. */
static uint32_t ws_stamp(const ws_item_t *x)
{
    return (x->identity * 16777619u ^ (uint16_t)x->v) * 16777619u ^ x->flags;
}

static uint8_t ws_apply(ws_cursor_t c, int delta)
{
    if (c.section == WS_PROJECT) {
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
    } else {
#if WZ_WIFI_SESSION
        return wz_sound_load(c.track, (unsigned)delta - WZ_SOUND_ID, 1) ? WS_OK : WS_REFUSED;
#else
        (void)delta;
        return WS_REFUSED;
#endif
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
    int delta = (int16_t)(p[14] | (uint16_t)p[15] << 8);
    int sound = 0;
#if WZ_WIFI_SESSION
    /* A guest's sound load: field 2 of the preset section at target 1, replied to in its own correlated frame. */
    sound = c.section == WS_PRESET && c.field == 2 && c.target == 1 && (op == WS_VALUE || op == WS_TURN) &&
            delta >= WZ_SOUND_ID;
#endif
    if (c.track >= NTRK || op > WS_APPLY || (!sound && !ws_address(c)))
        return 0;
    uint32_t req = fml_rd32(p + 5), token = fml_rd32(p + 9);
    uint8_t status = WS_OK;
    ws_item_t x;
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
    int permitted = !sound || ws_owned(c.track, m == &ws.peer[0]);
    if (!permitted)
        x.flags = 0;
    if (c.section == WS_PROJECT && c.field == WS_RECOVER_HOST && !live) {
        x.flags = 0;
        str_cpy(x.text, "NO BACKUP", sizeof x.text);
    }
#endif
    x.identity ^= live;
#if WZ_WIFI_SESSION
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
                /* Long project operations run with audio interrupts enabled. */
                if (c.section != WS_PRESET) {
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
                    status = ws_apply(c, delta);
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
    reply[9] = (uint8_t)(x.flags | status << 4 | (sound ? 128u : 0u));
#if WZ_WIFI_SESSION
    if (sound) {
        fml_wr32(reply + 10, patch);
        reply[18] = (uint8_t)delta;
        reply[19] = 0x57;
        return 1;
    }
#endif
    if (op != WS_LABEL && !x.text[0])
        fmt_int(x.text, x.v);
    const char *s = op != WS_LABEL ? x.text : x.label;
    for (unsigned i = 0; i < 10 && s[i]; i++)
        reply[10 + i] = (uint8_t)s[i];
    return 1;
}

static void ws_menu_reset(void)
{
    ws.menu.labelled = ws.menu.valued = 0;
    ws.menu.confirmed = 0;
    ws.menu.done = 0;
    ws.menu.op = WS_LABEL;
    ws.menu.status = WS_OK;
    ws_refresh();
}

static void ws_menu_request(unsigned op)
{
    ws.menu.op = (uint8_t)op;
    ws.menu.confirmed = 0;
    ws.menu.done = 0;
    ws_refresh();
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
        m->confirmed = 0;
        m->labelled = m->valued = 0;
    }
    ws.token = token;
    ws.heard = fm1_ms;
    char *dst = m->op == WS_LABEL ? m->label : m->value;
    memcpy(dst, p + 10, 10);
    dst[10] = 0;
    m->flags = p[9] & 3u;
    if (m->status == WS_TIMEOUT)
        m->status = WS_OK;
    if (m->op >= WS_TURN) {
        m->status = p[9] >> 4;
        m->done = m->op >= WS_APPLY && m->status == WS_OK;
    }
    if (m->op == WS_LABEL)
        m->labelled = 1;
    else
        m->valued = 1;
    ++ws.request; /* a duplicate reply cannot become the next field */
    m->op = m->labelled ? WS_VALUE : WS_LABEL;
    if (!m->labelled || !m->valued)
        ws.sent = fm1_ms - 150u;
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
#if WZ_WIFI_SESSION
        if (p[9] & 128u) ws_load_result(p);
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

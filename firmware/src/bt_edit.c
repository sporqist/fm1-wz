/* Full control on every session unit (Wi-Fi edition, bt_fml.c includes it after bt_split.c).
 *
 * A guest runs the normal pages on its replica. A musical change leaves the guest as one EDIT (20 bytes, the FM-Link
 * limit); the host checks the run and project scope (the live key), the handover revision, the owner and the asset,
 * applies it through the same session_control path as its own panel, and answers with an ACK. The live echo then
 * carries the result to both engines at one presentation time, as for the host's own edits.
 *   Absolute sets (knobs, levels, mute, solo, fill, locks, globals) coalesce per control on the guest and are last
 *   writer wins in host arrival order. Relative or structural operations (bar mute, motion, lock clears, PERFORM keys)
 *   form one ordered stream, one in flight at a time; the host never applies an older one after a newer one (a late
 *   repeat answers CHANGED). A step write carries the step the
 *   guest saw, a song change the song's hash (compare and set): a conflict answers CHANGED with the host's value.
 *   Device settings (non-musical globals, MIDI, the clock, headphones) never leave the unit.
 *   Steps and song rows are written on the guest at once, as the host's own panel writes them; the panel pass's
 *   difference leaves as EDITs (we_pass_end). During playback the guest's sequencer plays such a step's old value
 *   until the echo (we_played). Every other change waits for the echo; until then the pages show the pending value
 *   (session_value, ws_shown, lock_get).
 *   The guest shows SYNCING until the host answered a probe (serial 0), then edits on the normal pages; there is no
 *   native fallback, and an older host is not supported.
 * One unit is host or guest, so the host's duplicate filter shares the guest table's memory. Wire (little endian):
 *   EDIT  0 tag, 1 action | WE_RECORD | WE_ORDERED | WE_CAS, 2 track, 3 id, 4 value:i32, 8 live key:u32, 12 serial,
 *         13 handover revision:u16, 15 ordered serial (0: none), 16 base:i32 (the step seen, the song hash)
 *   ACK   0 tag, 1 serial, 2 status | WE_LOCAL, 3 action byte, 4 host value:i32, 8 live key:u32 */
enum { WE_EDIT = 0xb8, WE_ACK = 0xb9 };
enum { WE_SONG_SET = 24, WE_SONG_ADD, WE_SONG_DEL, WE_SONG_CLEAR, WE_SONG_LOOP };
enum { WE_RECORD = 32, WE_ORDERED = 64, WE_CAS = 128 };
enum { WE_OK, WE_REFUSED, WE_BUSY, WE_CHANGED, WE_ASSET, WE_TIMEOUT, WE_FULL, WE_SYNCING, WE_HOST, WE_LOCAL = 128 };
enum { WE_FREE, WE_NEW, WE_SENT, WE_ACKED };
enum { WE_N = 16, WE_AGAIN = 1, WE_ORDER = 2, WE_REC = 4, WE_HELD = 8, WE_ECHOED = 16 };
enum { WE_GIVE_UP_MS = 1800, WE_ECHO_MS = 600 };
typedef struct {
    int32_t value, sent, base;                /* wanted, in flight, compare-and-set base */
    step_t played;                            /* a held step (WE_HELD): what both units play until its echo */
    uint32_t at, start;                       /* last send or answer; first send */
    uint8_t action, track, id, x;             /* the control; x: a lock's step */
    uint8_t state, serial, oseq, flags;
} we_entry_t;
typedef struct { uint8_t serial, status, action, oseq; int32_t value; } we_seen_t;
static union {
    struct {
        we_entry_t e[WE_N];
        uint32_t key;                         /* the live key the table belongs to */
        uint32_t isr_steps[2];                /* steps of the pass's track a live event wrote during the pass */
        uint8_t serial, oseq, said, snap;     /* snap: the panel pass's track + 1 */
        uint8_t full;                         /* the ISR may queue PERFORM keys */
        uint8_t held;                         /* a held step may be pending (we_played) */
        uint8_t able;                         /* the host answered: it takes EDIT (until then the guest shows SYNCING) */
        uint32_t probed;                      /* the last probe */
    } g;
    struct {
        uint32_t key;
        uint8_t newest, ordered, head, used;
        we_seen_t ring[16];
    } h;
} we;
enum { WE_RING = sizeof we.h.ring / sizeof we.h.ring[0] };

static int ws_full_control(void)
{
    return ws.mode == WS_EDIT && we.g.able && replica.ready && bt_fml.off_ok && live.scope && ws_live() && !wh_waiting();
}

static int ws_guest_refuse(const char *why)
{
    if (ws.mode != WS_EDIT) return 0;
    ui_message(why);
    return 1;
}

static void we_reset(void) { memset(&we, 0, sizeof we); }
static void we_rekey(void)                    /* a guest's table for another live key; the host's answer stays known */
{
    uint8_t full = we.g.full, able = we.g.able;
    we_reset();
    we.g.key = live_key();
    we.g.full = full;
    we.g.able = able;
}

static int we_keyed(unsigned action)
{
    return action == LIVE_KNOB || action == LIVE_GLOBAL || action == LIVE_SOLO || action == LIVE_FILL ||
           action == LIVE_LOCK || action == LIVE_STEP;
}

/* Callers hold the audio IRQ guard, except the read-only foreground lookups (the ISR only adds ordered entries,
 * which no lookup matches). */
static we_entry_t *we_find(unsigned action, unsigned track, unsigned id, unsigned x)
{
    for (unsigned i = 0; i < WE_N; ++i) {
        we_entry_t *e = &we.g.e[i];
        if (e->state && !(e->flags & WE_ORDER) && e->action == action && e->track == track && e->id == id &&
            e->x == x)
            return e;
    }
    return 0;
}

static unsigned we_room(void)
{
    unsigned n = 0;
    for (unsigned i = 0; i < WE_N; ++i) n += !we.g.e[i].state;
    return n;
}

/* The guest's own write is taken back: a step to its base (the host's value after CHANGED), and its part is checked
 * against the host again (rp_join_frame). */
static void we_forget(we_entry_t *e)
{
    if (e->action == LIVE_STEP && e->track < NTRK && e->id < NSTEP) {
        memcpy(&trk[e->track].step[e->id], &e->base, sizeof(step_t));
        replica.changed |= 1u << e->track;
    } else if (e->action >= WE_SONG_SET) {
        replica.changed |= 1u << RP_GLOBAL;
    }
    e->state = WE_FREE;
    ui.force = 1;
}

static int we_put(unsigned action, unsigned track, unsigned id, unsigned x, int32_t value, int32_t base,
                  unsigned flags)
{
    if (we.g.key != live_key()) we_rekey();
    we_entry_t *e = flags & WE_ORDER ? 0 : we_find(action, track, id, x);
    if (e) {
        e->value = value;
        if ((flags & WE_HELD) && !(e->flags & WE_HELD)) memcpy(&e->played, &e->base, sizeof e->played);
        e->flags = (uint8_t)((e->flags & ~(WE_REC | WE_HELD)) | (flags & (WE_REC | WE_HELD)));
        we.g.held |= (uint8_t)(flags & WE_HELD);
        e->flags &= (uint8_t)~WE_ECHOED;
        if (e->state == WE_SENT) e->flags |= WE_AGAIN;
        else if (e->state == WE_ACKED) {
            e->state = WE_NEW;
            e->base = e->sent;
        }
        return 1;
    }
    for (unsigned i = 0; i < WE_N; ++i) {
        e = &we.g.e[i];
        if (e->state) continue;
        memset(e, 0, sizeof *e);
        e->action = (uint8_t)action;
        e->track = (uint8_t)track;
        e->id = (uint8_t)id;
        e->x = (uint8_t)x;
        e->value = value;
        e->base = base;
        memcpy(&e->played, &base, sizeof e->played);
        e->flags = (uint8_t)flags;
        we.g.held |= (uint8_t)(flags & WE_HELD);
        if (flags & WE_ORDER) {
            if (!++we.g.oseq) ++we.g.oseq;
            e->oseq = we.g.oseq;
        }
        e->state = WE_NEW;
        return 1;
    }
    we.g.said = WE_FULL;
    return -1;
}

/* session_value on a guest: the user's value until the host's answer and echo. */
static int32_t we_value(unsigned action, unsigned track, unsigned id, unsigned x, int32_t current)
{
    if (ws.mode != WS_EDIT) return current;
    we_entry_t *e = we_find(action, track, id, x);
    return e ? e->value : current;
}

/* session_control on a guest. 1: sent (or refused with a message), the page writes nothing; 0: a local setting. */
static int we_control(unsigned action, unsigned track, unsigned id, int value, unsigned record)
{
    if (action == LIVE_GLOBAL && !rp_musical_global(id)) return 0;
    if (action == LIVE_STEP) return 1;             /* (the panel pass sends steps: we_pass_end) */
    if (!ws_full_control()) {
        we.g.said = WE_SYNCING;
        return 1;
    }
    if (action != LIVE_GLOBAL && action != LIVE_FILL && !ws_owned(track, 1)) {
        we.g.said = WE_REFUSED;
        return 1;
    }
    unsigned x = 0, flags = record ? WE_REC : 0;
    int guard = !ws.guarded;
    if (guard) fm1_irq_off();
    if (action == LIVE_SOLO && value == 2)
        value = !we_value(LIVE_SOLO, track, 0, 0, (song.solo >> track) & 1u);
    if (action == LIVE_LOCK) x = ((unsigned)value >> 8) & 255u;
    if (!we_keyed(action)) flags |= WE_ORDER;
    we_put(action, track, id, x, value, 0, flags);
    if (guard) fm1_irq_on();
    return 1;
}

/* A guest's live input (the audio ISR): a PERFORM key leaves as an ordered EDIT and plays at the host's echo. Notes
 * from the keys still play only on the host's panel. */
static int we_enqueue(unsigned action, unsigned vel, uint32_t owner)
{
    if (action != LIVE_PERF || !we.g.full || vel >= 27u) return 1;
    unsigned effect = perf_key(vel);
    if (owner && effect >= PF_T1 && effect < PF_N && !ws_owned(effect - PF_T1, 1)) return 1;
    we_put(LIVE_PERF, 0, vel, 0, (int32_t)owner, 0, WE_ORDER);
    return 1;
}

/* A live event on a guest (the ISR, or a guarded install): an echo settles its control; 1 keeps the guest's newer
 * step (its own EDIT is still on the way). A step edited during playback is held: its echo is what both play. */
static int we_heard(unsigned action, unsigned track, unsigned id, uint32_t value)
{
    if (ws.mode != WS_EDIT || !we_keyed(action)) return 0;
    if (action == LIVE_STEP && we.g.snap == track + 1u && id < NSTEP) we.g.isr_steps[id >> 5] |= 1u << (id & 31u);
    we_entry_t *e = we_find(action, track, id, action == LIVE_LOCK ? (value >> 8) & 255u : 0u);
    if (!e) return 0;
    if (action == LIVE_STEP && (e->flags & WE_HELD)) {
        memcpy(&e->played, &value, sizeof e->played);   /* (played from now, as on the host) */
        if (e->state == WE_ACKED || ((uint32_t)e->value == value && e->state != WE_SENT)) e->state = WE_FREE;
        else if ((uint32_t)e->value == value) e->flags |= WE_ECHOED;
        return e->state != WE_FREE;
    }
    if (e->state == WE_ACKED) {
        e->state = WE_FREE;
        return 0;
    }
    return action == LIVE_STEP;
}

/* The step the guest's sequencer plays (seq.c): a step edited during playback plays its old value until the host's
 * echo, so both units change it at the same moment (docs/experiments/live.md). */
static const step_t *we_played(const track_t *t, const step_t *s)
{
    if (ws.mode != WS_EDIT || !we.g.held || s < t->step || s >= t->step + NSTEP) return s;
    unsigned k = (unsigned)(t - trk), j = (unsigned)(s - t->step);
    for (unsigned i = 0; i < WE_N; ++i) {
        const we_entry_t *e = &we.g.e[i];
        if (e->state && (e->flags & WE_HELD) && e->action == LIVE_STEP && e->track == k && e->id == j)
            return &e->played;
    }
    return s;
}

/* A pending lock on a guest (motion.c lock_get): 1 with its value. */
static int we_lock(uint32_t k, uint32_t s, uint32_t id, int16_t *v)
{
    if (ws.mode != WS_EDIT) return 0;
    we_entry_t *e = we_find(LIVE_LOCK, k, id, s);
    if (!e) return 0;
    *v = (int8_t)(e->value & 255);
    return 1;
}

/* What a page shows for a knob or a global on a guest: its pending value. */
static int16_t ws_shown(const int16_t *vp)
{
    if (ws.mode != WS_EDIT) return *vp;
    for (unsigned k = 0; k < NTRK; ++k)
        if (vp >= trk[k].p && vp < trk[k].p + P_COUNT)
            return (int16_t)we_value(LIVE_KNOB, k, (unsigned)(vp - trk[k].p), 0, *vp);
    if (vp >= song.g && vp < song.g + G_COUNT)
        return (int16_t)we_value(LIVE_GLOBAL, 0, (unsigned)(vp - song.g), 0, *vp);
    return *vp;
}

static uint8_t ws_solo_shown(void)
{
    uint8_t solo = song.solo;
    if (ws.mode != WS_EDIT) return solo;
    for (unsigned k = 0; k < NTRK; ++k)
        if (we_value(LIVE_SOLO, k, 0, 0, (solo >> k) & 1u)) solo |= (uint8_t)(1u << k);
        else solo &= (uint8_t)~(1u << k);
    return solo;
}

/* The audio ISR (seq.c keyboard_block): PERFORM and the MUTE screen take a guest's keys. */
static int we_panel_keys(void) { return ws.mode == WS_EDIT && we.g.full; }

/* A fetched part would overwrite a guest write the host has not answered yet: survey it again afterwards. */
static int we_holds_part(unsigned part)
{
    if (ws.mode != WS_EDIT) return 0;
    for (unsigned i = 0; i < WE_N; ++i) {
        const we_entry_t *e = &we.g.e[i];
        if (!e->state) continue;
        if (part < NTRK && e->action == LIVE_STEP && e->track == part) return 1;
        if (part == RP_GLOBAL && e->action >= WE_SONG_SET) return 1;
    }
    return 0;
}

/* Drop the guest's unanswered writes: a handover (one track, or NTRK for all) takes them back; a new run, project or
 * connection (another live key) only forgets them, the replica fetches the new state anyway. */
static void ws_edit_drop(unsigned affected)
{
    if (ws.mode != WS_EDIT) {
        if (affected >= NTRK) we_reset();
        return;
    }
    int guard = !ws.guarded;
    if (guard) fm1_irq_off();
    if (we.g.key != live_key()) we_rekey();
    for (unsigned i = 0; i < WE_N; ++i) {
        we_entry_t *e = &we.g.e[i];
        if (e->state && (affected >= NTRK || (e->track == affected && e->action < WE_SONG_SET &&
                                              e->action != LIVE_GLOBAL && e->action != LIVE_FILL)))
            we_forget(e);
    }
    if (guard) fm1_irq_on();
}

/* A guest's lock clear (motion.c): one ordered LIVE_UNLOCK per knob; id LIVE_ALL_IDS every knob, step 255 every
 * step. 1: sent or refused, nothing cleared here (the echo clears). */
static int we_unlock(uint32_t k, uint32_t s, const uint32_t *ids)
{
    if (ws.mode != WS_EDIT) return 0;
    if (!ws_full_control() || !ws_owned(k, 1)) {
        ui_message(ws_full_control() ? "PARTNER TRACK" : "SYNCING");
        return 1;
    }
    fm1_irq_off();
    if (!ids) we_put(LIVE_UNLOCK, k, LIVE_ALL_IDS, 0, (int32_t)s, 0, WE_ORDER);
    else
        for (unsigned id = 0; id < P_NPARAM; ++id)
            if ((ids[id >> 5] >> (id & 31u)) & 1u) we_put(LIVE_UNLOCK, k, id, 0, (int32_t)s, 0, WE_ORDER);
    fm1_irq_on();
    return 1;
}

/* A guest panel pass (ui_input): the selected track's steps and the song before it, compared afterwards. Every page
 * that writes a step (a tap, an accent, a held step's knobs, step record, PATTERN CLR) or a song row writes the replica
 * as the host's panel writes its own; the difference leaves as compare-and-set EDITs. A step a live event wrote
 * meanwhile is the host's, not the panel's. All or nothing: a change larger than the table's room is taken back.
 * (we_pass_t: ui.c) */

static void we_pass_begin(we_pass_t *p)
{
    p->k1 = 0;
    if (!ws_full_control()) return;
    unsigned k = song.sel;
    fm1_irq_off();
    p->held = (uint8_t)(song.playing != 0);
    memcpy(p->steps, trk[k].step, sizeof p->steps);
    p->song = chain.cfg;
    p->key = live_key();
    we.g.isr_steps[0] = we.g.isr_steps[1] = 0;
    we.g.snap = (uint8_t)(k + 1u);
    p->k1 = (uint8_t)(k + 1u);
    fm1_irq_on();
}

/* The song's change as one operation, or -1 (none, or more than one). */
static int we_song_op(const chain_config_t *a, const chain_config_t *b, unsigned *row, int32_t *value)
{
    unsigned n = a->count < b->count ? a->count : b->count, first = n;
    for (unsigned r = 0; r < n && first == n; ++r)
        if (a->row[r].slot != b->row[r].slot || a->row[r].repeat != b->row[r].repeat) first = r;
    if (!b->count && a->count) return WE_SONG_CLEAR;
    if (a->loop != b->loop) {
        if (a->count != b->count || first != n) return -1;
        *value = b->loop;
        return WE_SONG_LOOP;
    }
    if (b->count == a->count + 1u && first == n) {
        *value = b->row[a->count].slot | b->row[a->count].repeat << 8;
        return WE_SONG_ADD;
    }
    if (b->count + 1u == a->count) {
        *row = first;
        for (unsigned r = first; r < b->count; ++r)
            if (memcmp(&a->row[r + 1u], &b->row[r], sizeof b->row[r])) return -1;
        return WE_SONG_DEL;
    }
    if (b->count == a->count && first < n) {
        for (unsigned r = first + 1u; r < n; ++r)
            if (memcmp(&a->row[r], &b->row[r], sizeof b->row[r])) return -1;
        *row = first;
        *value = b->row[first].slot | b->row[first].repeat << 8;
        return WE_SONG_SET;
    }
    return -1;
}

static void we_pass_end(we_pass_t *p)
{
    if (!p->k1) return;
    unsigned k = p->k1 - 1u, n = 0, take_back = 0, said = 0;
    fm1_irq_off();
    we.g.snap = 0;
    if (ws.mode != WS_EDIT || live_key() != p->key) {   /* left, rejoined or another project: not this pass's */
        fm1_irq_on();
        return;
    }
    uint32_t moved[2] = {0, 0};
    for (unsigned j = 0; j < NSTEP; ++j)
        if (memcmp(&p->steps[j], &trk[k].step[j], sizeof(step_t)) && !((we.g.isr_steps[j >> 5] >> (j & 31u)) & 1u)) {
            moved[j >> 5] |= 1u << (j & 31u);
            if (!we_find(LIVE_STEP, k, j, 0)) ++n;
        }
    int song_changed = memcmp(&p->song, &chain.cfg, sizeof chain.cfg) != 0;
    unsigned row = 0;
    int32_t value = 0;
    int op = song_changed ? we_song_op(&p->song, &chain.cfg, &row, &value) : -1;
    if (!ws_owned(k, 1)) {
        take_back = 1;
        said = WE_REFUSED;
    } else if (n + (unsigned)song_changed > we_room() || (song_changed && op < 0)) {
        take_back = 1;
        said = WE_FULL;
    }
    for (unsigned j = 0; j < NSTEP; ++j) {
        if (!((moved[j >> 5] >> (j & 31u)) & 1u)) continue;
        if (take_back) {
            trk[k].step[j] = p->steps[j];
            continue;
        }
        uint32_t was, now;
        memcpy(&was, &p->steps[j], sizeof was);
        memcpy(&now, &trk[k].step[j], sizeof now);
        we_put(LIVE_STEP, k, j, 0, (int32_t)now, (int32_t)was, p->held ? WE_HELD : 0);
    }
    if (song_changed && take_back) chain.cfg = p->song;
    else if (song_changed)
        we_put((unsigned)op, 0, row, 0, value, (int32_t)proj_hash(&p->song, sizeof p->song), WE_ORDER);
    if (said) we.g.said = (uint8_t)said;
    fm1_irq_on();
    if (take_back) ui.force = 1;
}

static int we_send(const we_entry_t *e)
{
    uint8_t p[20] = {WE_EDIT, e->action, e->track, e->id};
    if (e->flags & WE_REC) p[1] |= WE_RECORD;
    if (e->flags & WE_ORDER) p[1] |= WE_ORDERED;
    if (e->action == LIVE_STEP || e->action >= WE_SONG_SET) p[1] |= WE_CAS;
    fml_wr32(p + 4, (uint32_t)e->sent);
    fml_wr32(p + 8, we.g.key);
    p[12] = e->serial;
    p[13] = (uint8_t)wh.rev;
    p[14] = (uint8_t)(wh.rev >> 8);
    p[15] = e->oseq;
    fml_wr32(p + 16, (uint32_t)e->base);
    return ble_fml_send(p, sizeof p);
}

static void we_say(unsigned said)
{
    static const char *const why[] = {"", "PARTNER TRACK", "SESSION BUSY", "CHANGED ON HOST", "STOP FOR SAMPLE",
                                      "NO REPLY", "TOO MANY EDITS", "SYNCING", "HOST UNIT ONLY"};
    if (said && said < sizeof why / sizeof why[0]) ui_message(why[said]);
}

/* The guest's main-loop service (ws_frame): give up, forget the settled, then send the new and the due, the ordered
 * stream in its order. A send the link refused waits for the next pass. */
static void we_guest_frame(void)
{
    uint32_t now = fm1_ms;
    unsigned retry = replica.valid == RP_BULK_FORMAT ? 24u : 45u, gave_up = 0;
    we.g.full = (uint8_t)ws_full_control();
    if (we.g.key != live_key()) ws_edit_drop(NTRK);
    fm1_irq_off();
    for (unsigned i = 0; i < WE_N; ++i) {
        we_entry_t *e = &we.g.e[i];
        if (e->state == WE_SENT && now - e->start >= WE_GIVE_UP_MS) {
            we_forget(e);
            gave_up = 1;
        } else if (e->state == WE_ACKED && now - e->at >= WE_ECHO_MS) {
            if (e->action == LIVE_STEP) replica.changed |= 1u << e->track;   /* (a held step's echo lost) */
            e->state = WE_FREE;
            ui.force = 1;
        } else if (e->state == WE_NEW && e->action == LIVE_STEP && e->value == e->base) {
            e->state = WE_FREE;             /* toggled back before it left */
        }
    }
    unsigned held = 0;
    for (unsigned i = 0; i < WE_N; ++i)
        held |= we.g.e[i].state ? we.g.e[i].flags & WE_HELD : 0u;
    we.g.held = (uint8_t)held;
    unsigned said = gave_up ? WE_TIMEOUT : we.g.said;
    we.g.said = 0;
    fm1_irq_on();
    we_say(said);
    if (!ws_live() || !live.scope) return;
    if (!we.g.able) {                           /* a probe (serial 0): an older host never answers it; not while
                                                 * the guest waits to enter a running session (its position) */
        if (replica.ready && bt_fml.off_ok && !replica.warming && !(bt_fml.l_playing && !song.playing) &&
            now - we.g.probed >= 250u) {
            uint8_t p[20] = {WE_EDIT, LIVE_KNOB, 255};
            fml_wr32(p + 8, live_key());
            if (ble_fml_send(p, sizeof p)) we.g.probed = now;
        }
        return;
    }
    for (unsigned sends = 0; sends < WE_N; ++sends) {
        we_entry_t *next = 0, copy;
        unsigned ordered_out = 0;               /* the ordered stream: one in flight (stop and wait) */
        fm1_irq_off();
        for (unsigned i = 0; i < WE_N; ++i) ordered_out |= we.g.e[i].state == WE_SENT && we.g.e[i].oseq;
        for (unsigned i = 0; i < WE_N; ++i) {
            we_entry_t *e = &we.g.e[i];
            int due = (e->state == WE_NEW && !(e->oseq && ordered_out)) ||
                      (e->state == WE_SENT && now - e->at >= retry);
            if (!due) continue;
            if (!next || (e->oseq && (!next->oseq || (int8_t)(e->oseq - next->oseq) < 0))) next = e;
        }
        if (next && next->state == WE_NEW) {
            next->sent = next->value;
            if (!++we.g.serial) ++we.g.serial;
            next->serial = we.g.serial;
            next->start = now;
            next->state = WE_SENT;
        }
        if (next) {
            next->at = now;                   /* (a refused send: due again after retry) */
            copy = *next;
        }
        fm1_irq_on();
        if (!next || !we_send(&copy)) return;
    }
}

static void we_guest_ack(const uint8_t *p, unsigned n)
{
    if (n == 12 && fml_rd32(p + 8) == live_key()) we.g.able = 1;
    if (n != 12 || !p[1] || fml_rd32(p + 8) != we.g.key) return;
    unsigned status = p[2] & 127u, local = p[2] & WE_LOCAL, said = 0;
    int32_t current = (int32_t)fml_rd32(p + 4);
    fm1_irq_off();
    for (unsigned i = 0; i < WE_N; ++i) {
        we_entry_t *e = &we.g.e[i];
        if (e->state != WE_SENT || e->serial != p[1] || e->action != (p[3] & 31u)) continue;
        if (status != WE_OK) {
            if (e->action == LIVE_STEP && status == WE_CHANGED) e->base = current;
            we_forget(e);
            said = status;
            break;
        }
        /* Applied on the host without a live echo (stopped): the same write here. */
        if (local && e->action != LIVE_STEP && e->action < WE_SONG_SET)
            session_event(e->action, e->track, e->id, (uint32_t)e->sent, 0);
        if (e->flags & WE_AGAIN) {
            e->flags &= ~WE_AGAIN;
            e->base = e->sent;
            e->state = WE_NEW;
        } else if (local || (e->flags & WE_ORDER) || (e->action == LIVE_STEP && (e->flags & (WE_HELD | WE_ECHOED)) != WE_HELD)) {
            e->state = WE_FREE;
            ui.force = 1;
        } else {
            e->state = WE_ACKED;
            e->at = fm1_ms;
        }
        break;
    }
    fm1_irq_on();
    we_say(said);
}

#include "bt_arp.c"                                  /* the arpeggiators in a session */

/* ---- the host */
static void we_answer(const uint8_t *p, unsigned status, int32_t value)
{
    uint8_t a[12] = {WE_ACK, p[12], (uint8_t)status, p[1]};
    fml_wr32(a + 4, (uint32_t)value);
    memcpy(a + 8, p + 8, 4);
    ble_fml_send(a, sizeof a);
}

static unsigned we_song_apply(unsigned op, unsigned row, int32_t value)
{
    chain_config_t *c = &chain.cfg;
    chain_row_t r = {(uint8_t)(value & 3), (uint8_t)clamp((value >> 8) & 255, 1, 16)};
    if (op == WE_SONG_SET) {
        if (row >= c->count) return WE_CHANGED;
        c->row[row] = r;
    } else if (op == WE_SONG_ADD) {
        if (c->count >= CHAIN_ROWS) return WE_REFUSED;
        c->row[c->count++] = r;
    } else if (op == WE_SONG_DEL) {
        if (row >= c->count) return WE_CHANGED;
        for (unsigned j = row; j + 1u < c->count; ++j) c->row[j] = c->row[j + 1u];
        --c->count;
    } else if (op == WE_SONG_CLEAR) {
        memset(c, 0, sizeof *c);
    } else {
        c->loop = value != 0;
    }
    return WE_OK;
}

/* One EDIT, the audio IRQ masked and ws.guarded set: the checks and writes of the host's own panel. */
static unsigned we_apply(const uint8_t *p, int32_t *current)
{
    unsigned action = p[1] & 31u, track = p[2], id = p[3], record = (p[1] & WE_RECORD) && song.playing;
    int32_t value = (int32_t)fml_rd32(p + 4), base = (int32_t)fml_rd32(p + 16);
    if (track >= NTRK) return WE_REFUSED;
    if (ws_layout && (uint16_t)(p[13] | p[14] << 8) != (uint16_t)wh.rev) return WE_CHANGED;
    int shared = action == LIVE_GLOBAL || action == LIVE_FILL || action >= WE_SONG_SET;
    if (action == LIVE_PERF) {
        unsigned effect = id < 27u ? perf_key(id) : PF_N;
        shared = !value || !(effect >= PF_T1 && effect < PF_N);
        if (!shared) track = effect - PF_T1;
    }
    if (!shared && !ws_owned(track, 1)) return WE_REFUSED;
    if (action >= WE_SONG_SET) {
        if (action > WE_SONG_LOOP) return WE_REFUSED;
        if (chain_busy()) return WE_BUSY;
        if (proj_hash(&chain.cfg, sizeof chain.cfg) != (uint32_t)base) return WE_CHANGED;
        return we_song_apply(action, id, value);
    }
    track_t *t = &trk[track];
    if (action == LIVE_STEP) {
        uint32_t now;
        if (id >= NSTEP) return WE_REFUSED;
        memcpy(&now, &t->step[id], sizeof now);
        *current = (int32_t)now;
        if (view_src(t) || chain_busy()) return WE_BUSY;
        if (now != (uint32_t)base) return WE_CHANGED;
        step_t s;
        memcpy(&s, &value, sizeof s);
        s.nt = (int8_t)clamp(s.nt, NT_MIN, NT_MAX);
        s.micro = (int8_t)clamp(s.micro, -MICRO_MAX, MICRO_MAX);
        t->step[id] = s;
        memcpy(current, &s, sizeof s);
        /* Playing: rp_host_frame publishes it as the host's own panel writes. Stopped: mirrored now. */
        if (!song.playing) session_control(LIVE_STEP, track, id, *current, 0);
        return WE_OK;
    }
    if (action == LIVE_PERF) {
        if (id >= 27u) return WE_REFUSED;
        int queued = session_enqueue(LIVE_PERF, 0, id, 0, (uint32_t)value);
        if (queued < 0) return WE_BUSY;
        if (queued) return WE_OK;
        session_event(LIVE_PERF, 0, id, (uint32_t)value, 0);
        return WE_OK | WE_LOCAL;
    }
    if (action == LIVE_ARP) return arp_guest(track, id, value, base);   /* (bt_arp.c: a guest's chord) */
    switch (action) {
    case LIVE_KNOB:                                   /* (P_AMODE .. : the arp's settings) */
        if (id >= P_NPARAM) return WE_REFUSED;
        if (id < P_COUNT && !session_asset_ok(track, id, value)) return WE_ASSET;
        break;
    case LIVE_GLOBAL:
        if (id >= G_COUNT || !rp_musical_global(id)) return WE_REFUSED;
        break;
    case LIVE_LOCK:
        if (!lock_param(id) || ((uint32_t)value >> 8) >= NSTEP) return WE_REFUSED;
        if (!session_asset_ok(track, id, (int8_t)value)) return WE_ASSET;
        break;
    case LIVE_UNLOCK:
        if ((id >= P_COUNT && id != P_ACHORD && id != LIVE_ALL_IDS) || ((uint32_t)value >= NSTEP && value != 255))
            return WE_REFUSED;                       /* (P_ACHORD: the arp's CHORD) */
        break;
    case LIVE_MOTION:
    case LIVE_SOLO:
    case LIVE_FILL:
    case LIVE_BAR_MUTE:
        break;
    default:
        return WE_REFUSED;
    }
    int queued = session_control(action, track, id, value, record);
    if (queued < 0) return WE_BUSY;
    if (!queued) session_event(action, track, id, (uint32_t)value, (int)record);
    if (action == LIVE_KNOB)
        *current = session_value(LIVE_KNOB, track, id, id < P_COUNT ? motion_rest(track, id) : arp_get(t, id));
    if (action == LIVE_GLOBAL) *current = session_value(LIVE_GLOBAL, 0, id, song.g[id]);
    return queued ? WE_OK : WE_OK | WE_LOCAL;
}

static void we_host_rx(const uint8_t *p, unsigned n)
{
    if (n != 20 || !ws_live()) return;
    if (!p[12]) {
        we_answer(p, WE_OK, 0);                 /* a guest's probe */
        return;
    }
    uint32_t key = fml_rd32(p + 8);
    if (key != live_key()) {
        we_answer(p, WE_CHANGED, 0);           /* an older run or project: dropped (the guest forgets it too) */
        return;
    }
    if (we.h.key != key) {
        memset(&we.h, 0, sizeof we.h);
        we.h.key = key;
    }
    unsigned serial = p[12], oseq = p[15];
    for (unsigned i = 0; i < we.h.used; ++i)
        if (we.h.ring[i].serial == serial && we.h.ring[i].action == p[1] && we.h.ring[i].oseq == oseq) {
            we_answer(p, we.h.ring[i].status, we.h.ring[i].value);   /* a repeat: the first answer again */
            return;
        }
    if (we.h.used && (int8_t)(serial - we.h.newest) <= -(int)WE_RING) return;
    int32_t current = 0;
    unsigned status;
    if (oseq && we.h.ordered && (int8_t)(oseq - we.h.ordered) <= 0) {
        status = WE_CHANGED;                    /* older than an ordered change already applied: never after it */
    } else {
        live_settle();
        fm1_irq_off();
        ws.guarded = 1;
        status = live.stopping ? WE_BUSY : we_apply(p, &current);
        ws.guarded = 0;
        fm1_irq_on();
        if ((status & 127u) == WE_OK) {
            ui.force = 1;
            if (oseq) we.h.ordered = (uint8_t)oseq;
        }
    }
    if (!we.h.used || (int8_t)(serial - we.h.newest) > 0) we.h.newest = (uint8_t)serial;
    we_seen_t *s = &we.h.ring[we.h.head];
    s->serial = (uint8_t)serial;
    s->action = p[1];
    s->oseq = (uint8_t)oseq;
    s->status = (uint8_t)status;
    s->value = current;
    we.h.head = (uint8_t)((we.h.head + 1u) % WE_RING);
    if (we.h.used < WE_RING) ++we.h.used;
    we_answer(p, status, current);
}

static void we_rx(const uint8_t *p, unsigned n)
{
    if (!n) return;
    if (p[0] == WE_EDIT && ws.mode == WS_SHARE) we_host_rx(p, n);
    else if (p[0] == WE_ACK && ws.mode == WS_EDIT) we_guest_ack(p, n);
}


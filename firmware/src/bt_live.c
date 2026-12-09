/* SPDX-License-Identifier: GPL-3.0-only */
/* Clock ticks always name the leader's presentation time. FM-Link's offset
 * translates them at the follower. Keep the audio ISR free of radio calls. */
enum { LIVE_COUNT = 16, LIVE_WAIT = 64 };
typedef struct {
    uint32_t at, owner;
    uint16_t serial;
    uint8_t action, track, vel;
    int8_t nt;
#if WZ_WIFI_SESSION
    uint8_t published:1, mirror:1;
    uint8_t run;
#else
    uint8_t published, mirror;
#endif
} session_note_t;
#if WZ_WIFI_SESSION
static void arp_event(const session_note_t *e);       /* (bt_arp.c: a chord's live events) */
#endif
static struct {
    session_note_t note[LIVE_COUNT];
    uint32_t epoch, heard, retry;
#if WZ_WIFI_SESSION
    volatile uint32_t scope; /* project revision:16, run generation:8, zero until agreed */
    uint32_t project;
    volatile uint8_t stopping;
#endif
    uint16_t serial, seen, newest;
    uint8_t count, next, active, overflow;
    /* Only the first window has wire serials and deadlines. Waiting input gets
     * a full delivery window when it moves up, even after a busy radio frame. */
    session_note_t waiting[LIVE_WAIT];
    uint8_t head, pending;
} live __attribute__((section(".pool")));

#if WZ_WIFI_SESSION
/* The host must remember the old epoch even while a guest is away. A
 * delayed first QUERY is otherwise indistinguishable from a new session. */
static uint32_t live_retired[2];

/* An effective identity is specific to the negotiated guest incarnation.
 * A transport edge advances the low byte. Carry deliberately advances the
 * revision too. A project replacement always advances the high word. */
static uint32_t live_key(void)
{
    return live.epoch ^ (live.scope * 0x9e3779b1u);
}

static void live_boundary(uint32_t scope)
{
    if (!scope) scope = 1;
    if (scope == live.scope) return;
    if (live.scope) {
        /* Neither a matching knob value nor an unchanged grid mask is
         * sufficient authority to write into the next project or run. */
        for (unsigned i = 0; i < 2; ++i) {
            ++ws.peer[i].grant;
            ws.peer[i].last_token = 0;
        }
        if (ws.mode == WS_EDIT) {
            live.count = 0;
            replica.resume = 0;
#if WZ_WIFI_SESSION
            if (ws.menu.op >= WS_TURN || ws_load.count) {
                ws_load.active = ws_load.count = 0;
                ++ws_load.request;
                ws_menu_reset();
            }
#else
            if (ws.menu.op >= WS_TURN) ws_menu_reset();
#endif
            if ((scope >> 8) != (live.scope >> 8) || replica.part == RP_PARTS) {
                /* Retire even an INFO already in flight. A delayed DATA
                 * fragment must not enter the replacement project's buffer. */
                ++replica.cookie;
                replica.fetching = replica.offset = 0;
                replica.sent = fm1_ms - 100u;
            }
        }
    }
    live.scope = scope;
}

/* Called under the audio guard before dequeuing or accepting input. */
static void live_project_sync(void)
{
    if (ws.mode != WS_SHARE || !live.scope || live.project == ws_project_generation) return;
    live.project = ws_project_generation;
    live.count = live.pending = live.next = live.stopping = 0;
    replica.release_start = 0;
    replica.valid = 0;
    live_boundary((live.scope + 256u) & 0xffffffu);
    bt_fml.announce = 1;
}

/* Foreground only. Enter and leave with IRQs masked. */
static void live_drain(int stopping)
{
    /* Retire the wire queue before releasing the IRQ. Keep accepted
     * project changes in order, without replaying notes, cue requests
     * or new performance presses. Honor releases. Process one change
     * per critical section, never a whole backlog with audio masked. */
    unsigned count = live.count, waiting = live.pending;
    unsigned active = live.active;
    live.count = live.pending = live.next = live.active = 0;
    fm1_irq_on();
    for (unsigned i = 0; i < count + waiting; ++i) {
        const session_note_t *e = i < count ? &live.note[i] :
            &live.waiting[(live.head + i - count) % LIVE_WAIT];
        if (e->mirror || e->action < LIVE_RELEASE || e->action == LIVE_CUE ||
            e->action == LIVE_STEP || (e->action == LIVE_PERF && e->owner)) continue;
        /* Never record a scheduled sweep into a stopped or later run. */
        if (stopping && ((e->action == LIVE_KNOB && e->nt) || e->action == LIVE_BAR_MUTE ||
                         (e->action == LIVE_FILL && e->owner))) continue;
        fm1_irq_off();
        if (e->action == LIVE_RELEASE || e->action == LIVE_KEY_OFF)
            live_voice(e->action, &trk[e->track], e->vel, e->nt, e->owner);
#if WZ_WIFI_SESSION
        else if (e->action == LIVE_ARP_HI || e->action == LIVE_ARP) arp_event(e);
#endif
        else session_event(e->action, e->track, e->vel, e->owner, e->nt);
        fm1_irq_on();
    }
    fm1_irq_off();
    live.active = (uint8_t)active;
    live.stopping = 0;
}

static void live_settle(void)
{
    if (!live.stopping) return;
    fm1_irq_off();
    live_project_sync();
    if (live.stopping) live_drain(1);
    fm1_irq_on();
}
#else
#define live_key() live.epoch
#endif

static void live_reset(uint32_t epoch)
{
    fm1_irq_off();
#if WZ_WIFI_SESSION
    live_project_sync();
    if (ws.mode == WS_SHARE && live.epoch && epoch != live.epoch) {
        live_retired[1] = live_retired[0];
        live_retired[0] = live.epoch;
        live_drain(live.stopping);
    }
#endif
    memset(&live, 0, sizeof live);
    live.epoch = epoch;
#if WZ_WIFI_SESSION
    live.project = ws_project_generation;
#endif
    fm1_irq_on();
}

static int live_absolute(unsigned action, unsigned id, int record)
{
    return !record && (action == LIVE_GLOBAL || (action == LIVE_KNOB && id != P_MODEL));
}

/* Keep four send opportunities on the negotiated Wi-Fi path. Busy queues
 * and unsynchronized or older peers retain their existing lead time. */
static unsigned live_interval(void)
{
#if WZ_WIFI_SESSION
    if (replica.valid == RP_BULK_FORMAT) return 7u;
#endif
    return 12u;
}

static void live_schedule(session_note_t e)
{
    e.at = bt_fml_heard + (live.count >= 6 ? FML_START_DELAY : 4u * live_interval() * FML_MS);
    if (live.count && (int32_t)(e.at - live.note[live.count-1].at) < 0)
        e.at = live.note[live.count-1].at;
    e.serial = ++live.serial;
    live.note[live.count++] = e;
}

static void live_promote(void)
{
    while (live.count < LIVE_COUNT && live.pending) {
        live_schedule(live.waiting[live.head]);
        live.head = (live.head + 1u) % LIVE_WAIT;
        --live.pending;
    }
}

static int session_enqueue(unsigned action, unsigned track, unsigned vel, int nt, uint32_t owner)
{
    /* The guest's normal keyboard is a remote editor; other local live input
     * must not add unshared voices to the replicated output. */
#if WZ_WIFI_SESSION
    if (ws.mode == WS_EDIT) return we_enqueue(action, vel, owner);   /* (bt_edit.c: PERFORM keys to the host) */
#else
    if (ws.mode == WS_EDIT) return 1;
#endif
#if WZ_WIFI_SESSION
    if (live.stopping) {
        ++ws.rejected;
        return -1;
    }
#endif
    if (ws.mode == WS_SHARE && action == LIVE_PERF && owner && !ws.guarded) {   /* (guarded: the guest's, checked) */
        unsigned effect = perf_key(vel);
        if (effect >= PF_T1 && effect < PF_N && !ws_owned(effect - PF_T1, 0)) return 1;
    }
    if (!live.active || ws.mode != WS_SHARE || fm1_ms - live.heard > 1500u) return 0;
    session_note_t e = {.action = (uint8_t)action, .track = (uint8_t)track, .vel = (uint8_t)vel,
                        .nt = (int8_t)nt, .owner = owner};
    /* A stopped panel commits immediately. Send its copy to the guest,
     * without replaying it on the host or writing the recovery scratch. */
#if WZ_WIFI_SESSION
    live_project_sync();
    e.run = (uint8_t)live.scope;
#endif
    e.mirror = !song.playing && (action == LIVE_STEP || action == LIVE_KNOB);
    /* An adjacent absolute turn may replace its unpublished predecessor.
     * Keep note edges, model changes and recorded motion in order. Never edit
     * the payload of a serial already visible to the other instrument. */
    if (live_absolute(action, vel, nt)) {
        session_note_t *tail = live.pending ? &live.waiting[(live.head + live.pending - 1u) % LIVE_WAIT] :
                               live.count ? &live.note[live.count - 1u] : 0;
        if (tail && tail->mirror == e.mirror && !tail->published && !tail->nt && tail->action == action &&
            tail->track == track && tail->vel == vel) {
            tail->owner = owner;
            return 1;
        }
    }
    if (!live.pending && live.count < LIVE_COUNT) {
        live_schedule(e);
    } else if (live.pending < LIVE_WAIT) {
        live.waiting[(live.head + live.pending++) % LIVE_WAIT] = e;
    } else {
        /* Sustained simultaneous knob turns may fill the waiting window too.
         * Replace the last turn of this control with its final value. Stop at
         * a note, model change or recording edge that needs the old value. */
        if (live_absolute(action, vel, nt)) {
            for (unsigned i = live.pending; i; --i) {
                session_note_t *old = &live.waiting[(live.head + i - 1u) % LIVE_WAIT];
                if (!live_absolute(old->action, old->vel, old->nt)) break;
                if (old->action == action && old->track == track && old->vel == vel) {
                    for (unsigned j = i; j < live.pending; ++j)
                        live.waiting[(live.head+j-1u) % LIVE_WAIT] = live.waiting[(live.head+j) % LIVE_WAIT];
                    live.waiting[(live.head+live.pending-1u) % LIVE_WAIT] = e;
                    return 1;
                }
            }
        }
        live.overflow = 1;
        ++ws.rejected;
        return -1;
    }
    return 1;
}

static uint32_t session_pending(unsigned action, unsigned track, unsigned id, uint32_t current)
{
    for (unsigned i = live.pending; i; --i) {
        session_note_t *e = &live.waiting[(live.head + i - 1u) % LIVE_WAIT];
        if (e->action == action && e->track == track && e->vel == id) return e->owner;
    }
    for (unsigned i = live.count; i; --i) {
        session_note_t *e = &live.note[i-1];
        if (e->action == action && e->track == track && e->vel == id) return e->owner;
    }
    return current;
}

/* A chord's events (bt_arp.c) come a block early: the arp applies it at its tick. */
static int live_due(uint32_t time, unsigned n)
{
    int32_t ahead = (int32_t)(live.note[0].at - time);
#if WZ_WIFI_SESSION
    if (live.note[0].action == LIVE_ARP_HI || live.note[0].action == LIVE_ARP) return ahead <= (int32_t)(n * FML_TPS * 2);
#endif
    return ahead <= (int32_t)(n * FML_TPS / 2);
}

static void live_block(uint32_t time, unsigned n)
{
    if (ws.mode == WS_EDIT) time += (uint32_t)bt_fml.off;
#if WZ_WIFI_SESSION
    arp_tick = time;                                  /* (the arps' tick on the host's timeline) */
    live_project_sync();
    if (live.stopping) return;
#endif
    while (live.count && live_due(time, n)) {
        session_note_t e = live.note[0];
        --live.count;
        for (unsigned i = 0; i < live.count; ++i) live.note[i] = live.note[i+1];
        if (live.next) --live.next;
        if (e.mirror) continue;
#if WZ_WIFI_SESSION
        if (e.run != (uint8_t)live.scope && (e.action < LIVE_RELEASE ||
            (e.action == LIVE_PERF && e.owner) || e.action == LIVE_CUE)) continue;
#endif
#if WZ_WIFI_SESSION
        if (e.action == LIVE_ARP_HI || e.action == LIVE_ARP) arp_event(&e);
        else
#endif
        if (e.action >= LIVE_CUE) session_event(e.action, e.track, e.vel, e.owner, e.nt);
        else live_voice(e.action, &trk[e.track], e.vel, e.nt, e.owner);
    }
}

static void live_receive(const uint8_t *p, unsigned n)
{
    if (n != 19 || ws.mode != WS_EDIT || !live.epoch || fml_rd32(p + 1) != live_key() ||
        !replica.ready || !bt_fml.off_ok || p[11] > LIVE_ARP || p[12] >= NTRK || p[13] > 127)
        return;
    uint16_t serial = (uint16_t)(p[5] | (uint16_t)p[6] << 8);
    int delta = (int16_t)(serial - live.newest);
    if (delta <= -16 || (delta <= 0 && (live.seen & (1u << -delta)))) return;
    session_note_t e = {.at = fml_rd32(p+7), .owner = fml_rd32(p+15), .serial = serial,
                        .action = p[11], .track = p[12], .vel = p[13], .nt = (int8_t)p[14]};
#if WZ_WIFI_SESSION
    e.run = (uint8_t)live.scope;
#endif
    int32_t ahead = (int32_t)(e.at - (bt_fml_heard + (uint32_t)bt_fml.off));
    if (ahead > (int32_t)(FML_START_DELAY * 2) || ahead < -(int32_t)(FML_MS * 10)) return;
    fm1_irq_off();
    if (live.count < LIVE_COUNT) {
        if (delta > 0) {
            live.seen = delta >= 16 ? 0 : (uint16_t)(live.seen << delta);
            live.newest = serial;
            delta = 0;
        }
        live.seen |= (uint16_t)(1u << -delta);
        unsigned at = live.count++;
        while (at && (int16_t)(serial - live.note[at-1].serial) < 0) {
            live.note[at] = live.note[at-1];
            --at;
        }
        live.note[at] = e;
    }
    fm1_irq_on();
}
static void live_transmit(void)
{
    fm1_irq_off();
    live_promote();
    fm1_irq_on();
    if (!live.count) return;
    /* Repeat unexpired hits. New arrivals go first, even mid retry interval. */
    for (unsigned i = 0; i < LIVE_COUNT; ++i) {
        fm1_irq_off();
        if (live.next >= live.count) {
            if (!live.count || fm1_ms - live.retry < live_interval()) {
                fm1_irq_on();
                break;
            }
            live.next = 0;
            live.retry = fm1_ms;
        }
        live.note[live.next].published = 1;
        session_note_t e = live.note[live.next++];
        uint32_t key = live_key();
        fm1_irq_on();
#if WZ_WIFI_SESSION
        if (e.run != (uint8_t)live.scope) continue;
#endif
        uint8_t p[19] = {RP_NOTE};
        fml_wr32(p+1, key);
        p[5] = (uint8_t)e.serial;
        p[6] = (uint8_t)(e.serial >> 8);
        fml_wr32(p+7, e.at);
        p[11] = e.action; p[12] = e.track; p[13] = e.vel; p[14] = (uint8_t)e.nt;
        fml_wr32(p+15, e.owner);
        if (!ble_fml_send(p, sizeof p)) {
            fm1_irq_off();
            if (live.next) --live.next;
            fm1_irq_on();
            break;
        }
    }
}

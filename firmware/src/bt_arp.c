/* ---------------------------------------------------------------------------- the arpeggiators in a shared session ---
 * (seq.c arp_*) Each player's arp plays on every unit alike, from its inputs only. The settings word is the track's:
 * its ARP ids (P_AMODE .. P_ASLIDE) go as LIVE_KNOB, through EDIT / ACK, the live events and the replica as any knob.
 * The chord leaves the unit whose keys changed it, whole: a guest's as an ordered EDIT (LIVE_ARP: id n | ARP_NEW << 4,
 * value its notes 0..3, base 4..7) to the host, which stamps it with the live lead (live_schedule) and sends it, as its
 * own, as two live events; every unit, the host too, takes them into arp_due and applies the chord at that tick
 * (seq.c arp_take). Every ARP_REFRESH_MS the host sends each arp's chord again with its pattern's start: a lost chord
 * or a guest joining late plays in step from then. A session begun or ended ends the arps; outside one (TIME SYNC
 * too) each unit's arp is its own, and nothing goes on the air.
 *   LIVE_ARP_HI  vel origin | ARP_FIX, nt n0 >> 8, owner notes 5..7 | (n0 & 255) << 24  (just before ..)
 *   LIVE_ARP     vel n | ARP_NEW << 4 | origin << 5, nt note 0, owner notes 1..4 */
enum { ARP_GUEST_ID = 1u, ARP_REFRESH_MS = 500u };
static struct {
    uint32_t ms;                                        /* the host's last refresh */
    uint16_t n0;                                        /* LIVE_ARP_HI's, for the LIVE_ARP after it: */
    uint8_t o, fix;                                     /* .. its origin + 1 (0: none), ARP_FIX */
    int8_t nt[4];                                       /* .. notes 5..7 */
} arp_hi;

static uint32_t arp_link_me(void) { return ws.mode == WS_EDIT ? ARP_GUEST_ID : 0u; }
static uint32_t arp_link_mode(void) { return ws.mode; }
static uint32_t arp_link_run(void) { return ws.mode ? bt_fml.run : arp_runs; }
static uint32_t arp_link_rec(void) { return ws.mode != WS_EDIT; }

/* the host: player o's chord (ARP_N bytes, n of them notes) stamped and sent (1); 0: no guest to send it to; -1: the
 * queue full */
static int arp_send(uint32_t o, uint32_t k, uint32_t flags, uint32_t n, const int8_t *nt, uint32_t n0)
{
    const uint8_t *b = (const uint8_t *)nt;
    int r = session_enqueue(LIVE_ARP_HI, k, o | (flags & ARP_FIX), (int8_t)(n0 >> 8),
                            b[5] | (uint32_t)b[6] << 8 | (uint32_t)b[7] << 16 | (n0 & 255u) << 24);
    if (r <= 0) return r;
    return session_enqueue(LIVE_ARP, k, n | (flags & ARP_NEW) << 4 | o << 5, (int8_t)b[0], fml_rd32(b + 1));
}

/* seq.c arp_out: this unit's chord (ARP_N bytes) to the session (1), or 0: its own (no session, or no guest yet) */
static int arp_link_out(uint32_t k, uint32_t flags, uint32_t n, const int8_t *nt)
{
    if (ws.mode == WS_EDIT) {                           /* the guest: to the host, on its own track */
        const uint8_t *b = (const uint8_t *)nt;
        if (we.g.full && ws_owned(k, 1))
            we_put(LIVE_ARP, k, n | (flags & ARP_NEW) << 4, 0, (int32_t)fml_rd32(b), (int32_t)fml_rd32(b + 4), WE_ORDER);
        return 1;
    }
    return ws.mode == WS_SHARE && arp_send(0, k, flags, n, nt, 0) != 0;
}

/* the host: a guest's chord (we_apply) */
static unsigned arp_guest(unsigned k, unsigned id, int32_t value, int32_t base)
{
    uint8_t b[ARP_N];
    fml_wr32(b, (uint32_t)value);
    fml_wr32(b + 4, (uint32_t)base);
    if ((id & 15u) > ARP_N) return WE_REFUSED;
    return arp_send(ARP_GUEST_ID, k, (id >> 4) & ARP_NEW, id & 15u, (const int8_t *)b, 0) < 0 ? WE_BUSY : WE_OK;
}

/* live_block (the audio ISR), every unit: a chord's live event, into arp_due at its tick */
static void arp_event(const session_note_t *e)
{
    uint32_t o, v = e->owner;
    if (e->action == LIVE_ARP_HI) {
        arp_hi.o = (uint8_t)((e->vel & 3u) + 1u);
        arp_hi.fix = e->vel & ARP_FIX;
        arp_hi.n0 = (uint16_t)((uint32_t)(uint8_t)e->nt << 8 | v >> 24);
        memcpy(arp_hi.nt, &v, 4);                     /* (little-endian: notes 5, 6, 7) */
        return;
    }
    o = e->vel >> 5;
    if (o >= ARP_P || e->track >= NTRK) return;
    /* (an earlier chord not yet applied: a new one's start kept) */
    arp_due[o].flags = (uint8_t)((arp_due[o].has ? arp_due[o].flags & ARP_NEW : 0u) | ((e->vel >> 4) & ARP_NEW));
    arp_due[o].n = e->vel & 15u;
    arp_due[o].trk = e->track;
    arp_due[o].nt[0] = e->nt;
    memcpy(arp_due[o].nt + 1, &v, 4);                 /* (little-endian: notes 1..4) */
    if (arp_hi.o == o + 1u) {
        memcpy(arp_due[o].nt + 5, arp_hi.nt, 3);
        arp_due[o].flags |= arp_hi.fix;
        arp_due[o].n0 = arp_hi.n0;
    }
    arp_hi.o = 0;
    arp_due[o].at = e->at;
    arp_due[o].has = 1;
}

/* player o's chord due by the point off samples into this block (adv samples): into its arp (1; 2: a new one stopped,
 * its grid begun at the tick) */
static uint32_t arp_take(uint32_t o, uint32_t off, uint32_t adv)
{
    arp_t *a = &arp[o];
    int32_t d = (int32_t)(arp_due[o].at - arp_tick);
    uint32_t f = arp_due[o].flags, n;
    if (!arp_due[o].has || d > (int32_t)(off * FML_TPS))
        return 0;
    arp_due[o].has = 0;
    arp_apply(o, arp_due[o].trk, f | ARP_SYNC, arp_due[o].n, arp_due[o].nt);
    if (!song.playing && a->now) {
        a->now = 0;
        a->beat = 0;
        a->sub = 0;
        a->pos = adv - (d > 0 ? (uint32_t)d / FML_TPS : 0u);
        return 2;
    }
    if ((f & ARP_FIX) && a->n) {                        /* a refresh: the pattern's place (a lost start repaired) */
        n = a->beat * a->den + a->sub;
        a->n0 = n - (uint16_t)((uint16_t)n - arp_due[o].n0);
        a->fresh = 0;
    }
    return 1;
}

/* the host: player o's chord in the live queue, not applied yet */
static int arp_queued(uint32_t o)
{
    for (unsigned i = 0; i < live.count + live.pending; ++i) {
        const session_note_t *e = i < live.count ? &live.note[i] : &live.waiting[(live.head + i - live.count) % LIVE_WAIT];
        if (e->action == LIVE_ARP && (e->vel >> 5) == o) return 1;
    }
    return arp_due[o].has;
}

/* the host's service pass: each arp's chord again every ARP_REFRESH_MS (its pattern's start while playing); a guest
 * gone, its arp ends */
static void arp_host_frame(void)
{
    if (fm1_ms - arp_hi.ms < ARP_REFRESH_MS) return;
    arp_hi.ms = fm1_ms;
    for (uint32_t o = 0; o < ARP_P; ++o) {
        fm1_irq_off();
        arp_t a = arp[o];
        int busy = a.fresh || arp_queued(o);
        if (o && !live.active && a.n && !busy) {
            arp_due[o].has = 1;                         /* (applied in the next block) */
            arp_due[o].n = 0;
            arp_due[o].flags = 0;
            arp_due[o].at = arp_tick;
            busy = 1;
        }
        fm1_irq_on();
        if (a.n && !busy) arp_send(o, a.trk, song.playing ? ARP_FIX : 0u, a.n, a.nt, a.n0);
    }
}

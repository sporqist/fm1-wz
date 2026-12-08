/* SPDX-License-Identifier: GPL-3.0-only
 * WZ_LINK_DIAG=1: the remote panel's input side (remote_panel.c, docs/experiments/remote-panel.md). A key or knob the
 * coordinator asked for reaches the firmware as the scan would deliver it, so every page behaves as with real hands:
 *  - a key goes through the HAL's own debounce rules (a press counts after FM1_DEB_PRESS frames, a release after
 *    FM1_DEB_RELEASE) and sets fm1_in.buttons / notes and their edges exactly as fm1__key does;
 *  - a knob turn drives the two contacts of the encoder in fm1_in.raw through the quadrature cycle, a detent (4
 *    transitions) after another, for enc.c's decoder, one state RP_HOLD frames.
 * rp_input() runs once a scan frame, from enc_frame() (the TIMER5 ISR, after the frame is complete). Nothing here
 * runs, and nothing is changed, until the first remote command arrives (rp_in.armed). The command side (the main
 * loop) writes want_* and req[]; this side only reads them. */
#define RP_HOLD 4u                                 /* frames an injected encoder state is held */
static struct {
    volatile uint8_t armed;
    volatile uint32_t want_btn, want_note;         /* contacts the coordinator holds closed (bit n as fm1_in.buttons / notes) */
    volatile int8_t req[FM1_NENC];                 /* detents asked for (matrix direction), taken by the ISR */
    volatile uint8_t ovr[FM1_NENC];                /* 0x80 | the state driven on the encoder now, 0 none */
    uint32_t mine_btn, mine_note;                  /* contacts closed by injection (they release by injection) */
    uint8_t cnt[FM1_NKEY];
    int8_t dir[FM1_NENC];
    uint8_t s0[FM1_NENC], hold[FM1_NENC];
    uint16_t k[FM1_NENC], left[FM1_NENC];
} rp_in;

static inline uint32_t rp_bit(uint32_t btn, uint32_t note, uint32_t id)
{
    return id < 14u ? (btn >> id) & 1u : (note >> (id - 14u)) & 1u;
}

static void rp_input(void)
{
    static const uint8_t cyc[4] = {0, 1, 3, 2};      /* + = clockwise: 0 1 3 2 0 (enc.c 0x4182) */
    uint32_t id, e;
    if (!rp_in.armed)
        return;
    for (id = 0; id < FM1_NKEY; id++) {
        uint32_t want = rp_bit(rp_in.want_btn, rp_in.want_note, id), on = rp_bit(fm1_in.buttons, fm1_in.notes, id);
        uint32_t mine = rp_bit(rp_in.mine_btn, rp_in.mine_note, id), bit = id < 14u ? 1u << id : 1u << (id - 14u);
        if (want && !on) {                             /* a press: closed for FM1_DEB_PRESS frames */
            if (++rp_in.cnt[id] >= FM1_DEB_PRESS) {
                rp_in.cnt[id] = 0;
                if (id < 14u) {
                    fm1_in.buttons |= bit;
                    fm1_in.pressed |= bit;
                    rp_in.mine_btn |= bit;
                } else {
                    fm1_in.note_t0[id - 14u] = FM1_INPUT_NOW();
                    fm1_in.notes |= bit;
                    fm1_in.notes_pressed |= bit;
                    rp_in.mine_note |= bit;
                }
            }
        } else if (!want && mine) {                    /* a release: open for FM1_DEB_RELEASE frames */
            if (++rp_in.cnt[id] >= FM1_DEB_RELEASE) {
                rp_in.cnt[id] = 0;
                if (id < 14u) {
                    fm1_in.buttons &= ~bit;
                    fm1_in.released |= bit;
                    rp_in.mine_btn &= ~bit;
                } else {
                    fm1_in.notes &= ~bit;
                    rp_in.mine_note &= ~bit;
                }
            } else
                fm1_in.cnt[id] = 0;                    /* (the scan sees the contact open: it must not release it first) */
        } else {
            rp_in.cnt[id] = 0;
            if (mine)
                fm1_in.cnt[id] = 0;
        }
    }
    for (e = 0; e < FM1_NENC; e++) {
        const uint8_t *m = FM1_ENC[e];
        if (!rp_in.ovr[e]) {
            int32_t r = rp_in.req[e];
            if (!r)
                continue;
            rp_in.req[e] = 0;
            rp_in.s0[e] = (uint8_t)(((fm1_in.raw[m[0]] >> m[1]) & 1u) << 1 | ((fm1_in.raw[m[2]] >> m[3]) & 1u));
            rp_in.dir[e] = (int8_t)(r > 0 ? 1 : -1);
            rp_in.left[e] = (uint16_t)(4 * (r > 0 ? r : -r));
            rp_in.k[e] = rp_in.hold[e] = 0;
            rp_in.ovr[e] = (uint8_t)(0x80u | rp_in.s0[e]);
        } else if (++rp_in.hold[e] >= RP_HOLD) {
            rp_in.hold[e] = 0;
            if (!rp_in.left[e]) {
                rp_in.ovr[e] = 0;
                continue;
            }
            uint32_t i0 = 0;
            while (cyc[i0] != rp_in.s0[e])
                i0++;
            rp_in.left[e]--;
            rp_in.k[e]++;
            rp_in.ovr[e] = (uint8_t)(0x80u | cyc[(i0 + (uint32_t)(rp_in.dir[e] * (int32_t)rp_in.k[e])) & 3u]);
        }
        if (rp_in.ovr[e]) {                            /* the contacts as the knob would close them */
            uint32_t st = rp_in.ovr[e] & 3u;
            fm1_in.raw[m[0]] = (uint8_t)((fm1_in.raw[m[0]] & ~(1u << m[1])) | ((st >> 1) & 1u) << m[1]);
            fm1_in.raw[m[2]] = (uint8_t)((fm1_in.raw[m[2]] & ~(1u << m[3])) | (st & 1u) << m[3]);
        }
    }
}

/* SPDX-License-Identifier: GPL-3.0-only
 * Drum machine fork: 2026 DEADACTIVE */
/* The UI's LCD traffic on the host (spec: the redraw lag): the pixels each frame sends (lcd_fill + lcd_blit) in the
 * scenarios that lagged on the device (12 MHz SPI: ~1.33 us a pixel, a full screen ~77 ms), against their budgets;
 * and that what the frames left on the screen is what a full repaint draws (no stale region). Built with
 * FELUCCA_BLE=1 for the SMC-Mixer's knob (smc.c smc_knob: a message per click). */
#if FELUCCA_HEADPHONE_AUDIO
#include "session_device.c"  /* packed LCD plus the real session and panel helpers */
#else
#include "ui_host.h"
#if !FELUCCA_BLE
#error "build with -DFELUCCA_BLE=1"
#endif
#include "ble_ui_stub.h"
uint32_t ble_midi_room(void) { return 64u; }
int ble_midi_send(const uint8_t *m, uint32_t n) { (void)m; (void)n; return 1; }
#include "../firmware/src/bt_set.c"
#include "../firmware/src/smc.c"
#include "../firmware/src/bt_midi.c"
#include "../firmware/src/bt_fml.c"
#include "../firmware/src/bt_devs.c"
#include "../firmware/src/bt_page.c"
#endif

static int fails;
static int check(const char *what, int ok)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        fails++;
    return ok;
}

#define FULL_PX (240u * 200u)                         /* a frame this big: a full repaint */
typedef struct {
    uint32_t px, wins;
} fr_t;

static fr_t frame(void)                              /* one UI frame (as ui_frame), its LCD traffic */
{
    fr_t f;
    uint32_t p0 = host_fill_px + host_blit_px, w0 = host_wins;
    ui_input();
    ui_leds();
    ui_draw();
    f.px = host_fill_px + host_blit_px - p0;
    f.wins = host_wins - w0;
    render_mix(0, 0, 704);                            /* ~15 ms of audio a UI frame */
    return f;
}

static void settle(uint32_t n)
{
    while (n--)
        frame();
}

typedef struct {
    uint32_t n, max, full;
    uint64_t sum;
} st_t;
static void add(st_t *s, fr_t f)
{
    s->n++;
    s->sum += f.px;
    s->full += f.px >= FULL_PX;
    if (f.px > s->max)
        s->max = f.px;
}
static void report(const char *name, const st_t *s)
{
    printf("     %-44s px/frame avg %6u  max %6u  full repaints %u  (~%.1f ms max at 12 MHz)\n", name,
           (unsigned)(s->n ? s->sum / s->n : 0), (unsigned)s->max, (unsigned)s->full, s->max * 16.0 / 12e3);
}

static void pattern(void)
{
    uint32_t i, s;
    for (i = 0; i < 4u; i++)
        for (s = 0; s < 16u; s++)
            trk[i].step[s].on = (uint8_t)((s + i) % 4u == 0u);
}

static void start(int home, int playing)
{
    ui_host_init();
    pattern();
    if (home)
        home_screen();
    else
        home_tracks();
    if (playing)
        transport_req = 1;
    settle(60);
}

/* stopped, everything run out (messages, the touched value, the meters): the screen must be what a full repaint
 * draws */
static uint16_t fb_inc[240 * 240];
static void vs_full(const char *what)                 /* the screen against a full repaint drawn now */
{
    uint32_t i, diff = 0, y0 = 240, y1 = 0;
    char b[192];
    memcpy(fb_inc, fb, sizeof fb);
    ui.force = 1;
    frame();
    for (i = 0; i < 240u * 240u; i++)
        if (fb[i] != fb_inc[i]) {
            diff++;
            if (i / 240u < y0)
                y0 = i / 240u;
            if (i / 240u > y1)
                y1 = i / 240u;
        }
    snprintf(b, sizeof b, "%s: the screen = a full repaint's (%u px differ, rows %u..%u)", what, (unsigned)diff,
             (unsigned)(diff ? y0 : 0), (unsigned)y1);
    check(b, diff == 0);
}
static void same_as_full(const char *what)
{
    uint32_t i;
    transport_req = 2;
    release_all();
    keys(0);
    settle(120);
    for (i = 0; i < 4000u && (ui.pr.pop || ui.msg_t || ui.bpm_t || ui.hot_t); i++)   /* (PRESETS' popup: 1.5 s) */
        frame();
    settle(60);
    vs_full(what);
}

/* the trig strip after BANK: bank 1's trigs (on 0b10100, no accent) and bank 2's (on 0b111, all accented) once had
 * the same signature (on * 7 + acc * 13: 140 both), so bank 1's stayed on the screen */
static void trig_banks(void)
{
    uint32_t s;
    ui_host_init();
    for (s = 0; s < NSTEP; s++)
        trk[0].step[s].on = trk[0].step[s].acc = 0;
    trk[0].p[P_SLEN] = 32;
    trk[0].step[2].on = trk[0].step[4].on = 1;
    for (s = 16; s < 19u; s++)
        trk[0].step[s].on = trk[0].step[s].acc = 1;
    ui.page = (uint8_t)page_first(FAM_SEQ);
    ui.home = 0;
    ui.force = 1;
    settle(10);
    ui.bank = 1;                                      /* (as the BANK knob) */
    frame();
    vs_full("trig strip: BANK 1 -> 2 (trigs 0b10100 / 0b111 accented)");
    ui.bank = 0;
    frame();
    vs_full("trig strip: BANK 2 -> 1");
    same_as_full("trig strip after the BANK changes");
}

/* a message inside TEMPO's box: TEMPO coming up, and a BPM change under it, draw TEMPO again; the message stays over
 * it (as a full repaint draws them) */
static void msg_tempo(void)
{
    start(0, 0);
    ui_message("A MUCH LONGER MESSAGE");
    settle(2);
    turn(EN_SELECT, 1);                               /* TRACKS: SELECT is the BPM (TEMPO) */
    frame();
    vs_full("a message, TEMPO comes up: the message over it");
    turn(EN_SELECT, 1);
    frame();
    vs_full("a message, TEMPO up, a BPM change: the message over it");
    turn(EN_SELECT, -3);
    settle(2);
    vs_full("a message, TEMPO up, BPM changes: the message over it");
    same_as_full("after the message and TEMPO");
}

/* PRESETS' popup up on HOME (y 61..180, over the strip's last rows 61..68): the strip's changes (a knob's cell, LEV's
 * level) leave the popup as it is */
static void popup_strip(void)
{
    uint32_t i;
    start(1, 0);
    turn(EN_PRESET, 1);
    settle(2);
    check("HOME: PRESETS' popup up", pp_on());
    for (i = 0; i < 6u; i++) {
        TSEL->p[P_LEVEL] = (int16_t)(30 + i * 15u);   /* LEV's marker */
        frame();
        turn(EN_K1, 1);                               /* a knob's cell */
        frame();
        turn(EN_K1 + 2, -1);
        frame();
    }
    check("HOME: PRESETS' popup still up", pp_on());
    vs_full("HOME, PRESETS' popup up, the strip's level and knobs moving: the popup over the strip");
    same_as_full("HOME after PRESETS' popup");
}

/* random use (knobs, SELECT, the preset knob, buttons, keys, SMC knob clicks, messages, start / stop, FX held:
 * PERFORM, GLO held: MUTE, ZOOM, the theme, TEMPO), then stopped and run out: the screen must be a full repaint's (a
 * region left stale shows here) */
static uint32_t rnd_s;
static uint32_t rnd(uint32_t n)
{
    rnd_s = rnd_s * 1664525u + 1013904223u;
    return (rnd_s >> 8) % n;
}
static void fuzz(uint32_t seed, uint32_t steps)
{
    static const uint32_t BTN[] = {B_HOME, B_EDIT, B_FX, B_SEQ, B_LFO, B_ARP, B_ENV, B_GLO, B_SCL, B_OCTUP, B_OCTDN,
                                   B_REC, B_HOME, B_HOME};
    static const char *const MSG[] = {"OK", "A MUCH LONGER MESSAGE", "T1 TUNE 64", "SAVED"};
    uint32_t i, k, held = 0, hold = 0;
    char b[48];
    rnd_s = seed;
    ui_host_init();
    settings.palette = THEME_TAG | THEME_NEON;
    theme_set(settings.palette);
    pattern();
    if (seed & 1u)
        home_screen();
    for (i = 0; i < steps; i++) {
        switch (rnd(14)) {
        case 0:
        case 1:
            turn(EN_K1 + rnd(4), (int32_t)rnd(5) - 2);
            break;
        case 2:
            turn(EN_SELECT, rnd(2) ? 1 : -1);
            break;
        case 3:
            if (!rnd(3))
                turn(EN_PRESET, rnd(2) ? 1 : -1);
            break;
        case 4:
            press(BTN[rnd(sizeof BTN / sizeof BTN[0])]);
            break;
        case 5:
            keys(1u << rnd(8));
            break;
        case 6:
            smc_knob(rnd(4), rnd(2) ? 1 : -1);
            break;
        case 7:
            if (!rnd(4))
                ui_message(MSG[rnd(4)]);
            break;
        case 8:
            if (!rnd(6))
                transport_req = song.playing ? 2 : 1;
            break;
        case 9:                                       /* FX held (PERFORM) / GLO held (MUTE) a while */
            if (!rnd(3)) {
                held = rnd(2) ? B_FX : B_GLO;
                hold = rnd(40) + 1u;
            }
            break;
        case 10:                                      /* ZOOM (the menu's) */
            if (!rnd(6)) {
                settings.zoom ^= 1u;
                ui.force = 1;
            }
            break;
        case 11:                                      /* a stored COLOR of an earlier firmware, loaded as NEON */
            if (!rnd(10)) {
                settings.palette = THEME_TAG | rnd(8);
                settings.palette = THEME_TAG | theme_index(settings.palette);
                theme_set(settings.palette);
                ui.force = 1;
            }
            break;
        case 12:                                      /* TEMPO (TRACKS: SELECT is the BPM) */
            if (mix_mode())
                turn(EN_SELECT, rnd(2) ? 1 : -1);
            break;
        default:
            break;
        }
        for (k = rnd(3) + 1u; k; k--) {
            if (hold) {                               /* (held: knobs and keys under it) */
                fm1_in.buttons |= 1u << panel.btn[held];
                if (!rnd(3))
                    turn(EN_K1 + rnd(4), 1);
                if (!rnd(4))
                    keys(1u << rnd(8));
                hold--;
            }
            frame();
            if (!hold)
                release_all();
            keys(0);
        }
    }
    snprintf(b, sizeof b, "random use (seed %u)", (unsigned)seed);
    same_as_full(b);
}

/* every pixel drawn: the screen filled with a colour no theme has, a full repaint of each page / overlay must leave
 * none of it */
#define SENTINEL 0x1234u
static void no_holes(const char *what)
{
    uint32_t i, n = 0, y0 = 240, y1 = 0;
    char b[128];
    for (i = 0; i < 240u * 240u; i++)
        fb[i] = SENTINEL;
    ui.force = 1;
    ui_draw();
    for (i = 0; i < 240u * 240u; i++)
        if (fb[i] == SENTINEL) {
            n++;
            if (i / 240u < y0)
                y0 = i / 240u;
            if (i / 240u > y1)
                y1 = i / 240u;
        }
    if (n) {
        snprintf(b, sizeof b, "a full repaint draws every pixel: %s (%u px left, rows %u..%u)", what, (unsigned)n,
                 (unsigned)y0, (unsigned)y1);
        check(b, 0);
    }
}
static void sentinel(void)
{
    uint32_t p, h, l, z, x, ok = 1, f0;
    char b[160];
    ok &= C_BG != SENTINEL && C_INK != SENTINEL;
    for (p = 0; p < 8u; p++)
        ok &= NEON_ACCENTS.track[p] != SENTINEL;
    ok &= NEON_ACCENTS.surface != SENTINEL && NEON_ACCENTS.secondary != SENTINEL && NEON_ACCENTS.edge != SENTINEL &&
          NEON_ACCENTS.caution != SENTINEL && NEON_ACCENTS.error != SENTINEL && NEON_ACCENTS.ok != SENTINEL;
    check("NEON has no sentinel colour", ok);
    f0 = fails;
    ui_host_init();
    pattern();
    settle(5);
    for (p = 0; p < NPAGES; p++)
            for (h = 0; h < 2u; h++)
                for (l = 0; l < 2u; l++)
                    for (z = 0; z < 2u; z++)
                        for (x = 0; x < 8u; x++) {   /* x: a message, TEMPO, PRESETS' popup */
                            settings.palette = THEME_TAG | THEME_NEON;
                            theme_set(settings.palette);
                            ui.page = (uint8_t)p;
                            ui.home = (uint8_t)h;
                            ui.layer = (uint8_t)l;
                            settings.zoom = z;
                            ui.hot_t = z ? 10 : 0;
                            ui.hot_col = 1;
                            ui.msg_t = x & 1u ? 20 : 0;
                            if (x & 1u)
                                str_cpy(ui.msg, "HELLO THERE", sizeof ui.msg);
                            ui.bpm_t = x & 2u ? 20 : 0;
                            ui.pr.pop = (uint8_t)(x >> 2 & 1u);
                            ui.pr.pop_id = (uint16_t)preset_of(TSEL);
                            snprintf(b, sizeof b, "NEON page %u home %u layer %u zoom %u popups %u",
                                     (unsigned)p, (unsigned)h, (unsigned)l, (unsigned)z, (unsigned)x);
                            no_holes(b);
                        }
    ui.msg_t = ui.bpm_t = 0, ui.layer = 0, ui.home = 0, ui.pr.pop = 0, settings.zoom = 0;
    settings.palette = THEME_TAG | THEME_NEON;
    theme_set(settings.palette);
    ui.mute = 1;
    no_holes("MUTE");
    ui.mute = 0;
    for (p = 0; p < NPAGES; p++)
        for (h = 0; h < 2u; h++) {
            ui.page = (uint8_t)p;
            ui.home = (uint8_t)h;
            ui.confirm = 1;
            ui.msg_t = 5;
            snprintf(b, sizeof b, "a confirm, page %u home %u", (unsigned)p, (unsigned)h);
            no_holes(b);
        }
    ui.confirm = 0;
    ui.msg_t = 0;
    ui.pr.lst = 1;                                    /* PRESETS' list, NAME: their own screens */
    ui.pr.sig = 0;
    no_holes("the PRESETS list");
    ui.pr.lst = 0;
    name_open(NK_RENAME, 0);
    no_holes("NAME");
    name_close();
    snprintf(b, sizeof b, "a full repaint draws every pixel (%u pages x home x PERFORM x ZOOM x popups in NEON, "
             "MUTE, confirms, lists)", (unsigned)NPAGES);
    check(b, fails == f0);
}

/* locks (2026-10-24): a held step's knob turn (a lock) sends no more than a plain turn on the page, plus the top line */
static void lock_turn_partial(void)
{
    st_t plain, held;
    uint32_t i;
    ui_host_init();
    pattern();
    press(B_EDIT);
    frame();
    release_all();
    press(B_ENV);                                     /* STEPS */
    frame();
    release_all();
    settle(60);
    memset(&plain, 0, sizeof plain);
    for (i = 0; i < 20u; i++) {
        host_ticks += 300u * 1000u * FM1_TICKS_PER_US;
        turn(EN_K2, (i & 4u) ? -1 : 1);
        add(&plain, frame());
    }
    settle(60);
    keys(1u << 7);                                    /* (step 5's key) */
    frame();
    host_ticks += 400u * 1000u * FM1_TICKS_PER_US;    /* held: LOCK STEP 5, the cells the step's */
    settle(30);
    memset(&held, 0, sizeof held);
    for (i = 0; i < 20u; i++) {
        host_ticks += 300u * 1000u * FM1_TICKS_PER_US;
        turn(EN_K2, (i & 4u) ? -1 : 1);
        add(&held, frame());
    }
    report("SOUND, a knob turn a frame", &plain);
    check("SOUND: turns preserve the displayed waveform while the next hit renders", plain.max <= 12000u);
    report("SOUND, step 5 held: a lock turn a frame", &held);
    check("locks: a held step's knob turn sends no more than a plain turn + the top line",
          held.max <= plain.max + 240u * H_HEAD && held.full == 0u && lock_count(0) > 0u);
    keys(0);
    settle(30);
}

static void sound_plot_partial(void)
{
    st_t s = {0};
    ui_host_init();
    pattern();
    old_set_model(TSEL, DM_KTRX);
    press(B_EDIT);
    frame();
    release_all();
    settle(60);
    for (unsigned i = 0; i < 10u; i++) {
        host_ticks += 300u * 1000u * FM1_TICKS_PER_US;
        turn(EN_K2, 1);
        add(&s, frame());
    }
    report("SOUND KTRX, decay knob a value a frame", &s);
    check("SOUND KTRX: plot updates without repainting the full graph", s.max <= 23000u);
    vs_full("SOUND KTRX after live plot changes");
    TSEL->p[P_CHOKE] = 1;
    TSEL->p[P_LLEVEL] = 36;
    frame();
    vs_full("SOUND KTRX after adding choke and layer labels");
    TSEL->p[P_CHOKE] = 0;
    TSEL->p[P_LLEVEL] = 0;
    frame();
    vs_full("SOUND KTRX after clearing choke and layer labels");
}

/* the top bar's padlock (STEPS): an ENV tap repaints the top bar only, not the screen */
static void lock_icon_partial(void)
{
    st_t e;
    ui_host_init();
    pattern();
    home_tracks();
    settle(60);
    memset(&e, 0, sizeof e);
#if FELUCCA_HEADPHONE_AUDIO
    test_media = 1;
    draw_head();
    check("headset opens: headband, gap and earcups", fb[3*240+211] == C_BG && fb[7*240+211] != C_BG &&
          fb[11*240+209] == C_BG && fb[11*240+213] == C_BG && fb[11*240+211] != C_BG);
    test_media = 0;
    draw_head();
    check("headset disconnect clears the icon", fb[3*240+211] != C_BG && fb[11*240+209] != C_BG);
#endif
    press(B_ENV);
    add(&e, frame());
    release_all();
    add(&e, frame());
    add(&e, frame());
    report("TRACKS: ENV tapped (STEPS: the padlock)", &e);
    check("the padlock: an ENV tap sends no full repaint (the top bar, the keys' strip)", ui.env == 1u && e.full == 0u);
}

static void scope_updates(void)
{
    start(1, 0);
    {
        theme_set(THEME_TAG | THEME_NEON);
        ui.force = 1;
        draw_scope(1, 1);
        ui.force = 0;
        st_t s = {0};
        for (unsigned wave = 0; wave < 30; ++wave) {
            for (unsigned i = 0; i < SCOPE_N; ++i) {
                int tri = (int)((i + wave * 5u) % 80u);
                scope_buf[i] = wave < 28 ? (int16_t)(600 * ((tri < 40 ? tri : 80 - tri) - 20)) : 0;
            }
            if (wave % 3 == 0) scope_buf[17] = -32768;
            scope_w = wave * 13u;
            unsigned px = host_blit_px;
            ui.force = 0;
            draw_scope(wave + 2, 1);
            add(&s, (fr_t){host_blit_px - px, 0});
            memcpy(fb_inc, fb, sizeof fb);
            ui.force = 1;
            draw_scope(wave + 2, 1);
            if (memcmp(fb_inc, fb, sizeof fb)) {
                check("HOME scope incremental trace matches a full redraw", 0);
                break;
            }
        }
        ui.force = 0;
        unsigned px = host_blit_px;
        draw_scope(33, 1);
        check("HOME stationary scope transfers zero pixels", px == host_blit_px);
        report("HOME moving scope, incremental frames", &s);
        check("HOME moving scope averages below 9,000 pixels", s.sum < s.n * 9000u);
    }
}

static void split_tracks(void)
{
    ui_host_init();
    home_tracks();
    theme_set(THEME_TAG | THEME_NEON);
    song.playing = 1;
    rg.dmg.w = rg.nex = 0;
    for (unsigned k = 0; k < NTRK; ++k) {
        track_t *t = &trk[k];
        t->p[P_SRC] = t->p[P_MUTE] = 0;
        t->p[P_LEVEL] = 96;
        t->p[P_SLEN] = 32;
        t->seq_idx = 15;
        t->peak = 0;
        memset(t->step, 0, sizeof t->step);
        t->step[k].on = t->step[k + 16].on = 1;
        t->step[k].acc = t->step[k + 16].acc = 1;
        t->step[k + 8].on = t->step[k + 24].on = 1;
    }
    ui.force = 1;
    draw_mix_group(-1);
    int exact = 1, colours = 1, traffic = 1;
    const int groups[] = {0, 4, 0, -1};
    for (unsigned j = 0; j < 4; ++j) {
        int group = groups[j];
        ui.force = 0;
        draw_mix_group(group);
        memcpy(fb_inc, fb, sizeof fb);
        ui.force = 1;
        draw_mix_group(group);
        if (memcmp(fb_inc, fb, sizeof fb)) exact = 0;
        if (group < 0) break;
        for (unsigned r = 0; r < 4; ++r) {
            unsigned k = group + r, y = MX_ROW_Y(2 * r);
            for (unsigned p = 1; p < 25; ++p) {
                unsigned row = (y + p) * 240u;
                if (fb[row + MX_CELL_X(k)] != track_ink(k) ||
                    fb[row + MX_CELL_X(k + 8)] != (p < 11 ? C_BG : track_ink(k))) colours = 0;
            }
        }
        ui.force = 0;
        unsigned before = host_blit_px;
        for (unsigned k = 0; k < NTRK; ++k) trk[k].seq_idx = j & 1 ? 15 : 16;
        draw_mix_group(group);
        if (host_blit_px - before != 4 * 24) traffic = 0;
        song.sel = group + 2;
        song.rec = 1u << (group + 1);
        trk[group].p[P_MUTE] = 1;
        trk[group + 1].peak = 20000;
        trk[group + 2].p[P_LEVEL] = 39;
        draw_mix_group(group);
        memcpy(fb_inc, fb, sizeof fb);
        trk[group + 1].peak = 20000;
        ui.force = 1;
        draw_mix_group(group);
        if (memcmp(fb_inc, fb, sizeof fb)) exact = 0;
        trk[group].p[P_MUTE] = 0;
    }
    check("Split shows the real track inks and taller gates on both banks", colours);
    check("Split bank crossing transfers just four pairs of underlines", traffic);
    check("Split peek, meters, mute, REC and return to eight rows match full repaints", exact);
    song.playing = ui.force = 0;
}

static void tracks_bank_updates(void)
{
    ui_host_init();
    home_tracks();
    song.playing = 1;
    rg.dmg.w = rg.nex = 0;
    for (unsigned k = 0; k < NTRK; ++k) {
        track_t *t = &trk[k];
        t->p[P_SRC] = 0;
        t->p[P_SLEN] = 64;
        t->seq_idx = 15;
        memset(t->step, 0, sizeof t->step);
        t->step[0].on = t->step[16].on = 1;
    }
    ui.force = 1;
    draw_mix();
    ui.force = 0;
    unsigned before = host_blit_px;
    for (unsigned k = 0; k < NTRK; ++k) trk[k].seq_idx = 16;
    draw_mix();
    printf("     TRACKS matching bank crossing: %u px\n", host_blit_px - before);
    check("identical banks transfer only the moving underlines", host_blit_px - before == 24u * NTRK);
    before = host_blit_px;
    for (unsigned k = 0; k < NTRK; ++k) trk[k].step[45].on = 1;
    draw_mix();
    check("hidden bank edits leave all visible rows intact", host_blit_px == before);
    before = host_blit_px;
    for (unsigned k = 0; k < NTRK; ++k) trk[k].step[16].acc = 1;
    draw_mix();
    printf("     TRACKS eight simultaneous accents: %u px\n", host_blit_px - before);
    check("accent changes touch only their cells", host_blit_px - before <= 6u * 11u * NTRK);
    memcpy(fb_inc, fb, sizeof fb);
    ui.force = 1;
    draw_mix();
    check("incremental bank and accent drawing matches a full repaint", !memcmp(fb_inc, fb, sizeof fb));
    /* Exercise the label boundary, clipped last banks, muted dither and
     * both sides of the level bar as the meter moves from left to right. */
    int exact = 1;
    for (unsigned i = 0; i < 16; ++i) {
        int16_t peak = (int16_t)(96u + i * 2100u);
        song.sel = i % NTRK;
        song.rec = 1u << ((i + 1u) % NTRK);
        for (unsigned k = 0; k < NTRK; ++k) {
            track_t *t = &trk[k];
            t->p[P_MODEL] = (i * NTRK + k) % NMODELS;
            t->p[P_SLEN] = 17 + i;
            t->p[P_LEVEL] = 13 * (k + 1);
            t->p[P_MUTE] = k == 3;
            t->seq_idx = 16 + i;
            t->step[16 + i].on = 1;
            t->peak = peak;
        }
        ui.force = 0;
        draw_mix();
        memcpy(fb_inc, fb, sizeof fb);
        for (unsigned k = 0; k < NTRK; ++k) trk[k].peak = peak;
        ui.force = 1;
        draw_mix();
        if (memcmp(fb_inc, fb, sizeof fb)) exact = 0;
    }
    check("TRACKS labels, short banks and moving meters match full repaints", exact);
    ui.force = 0;
    song.playing = 0;
}

int main(void)
{
#if FELUCCA_HEADPHONE_AUDIO && WZ_LOGO_DELTA
    cv_logo_t seal = {0};
    int exact = 1;
    for (unsigned i = 0; i < 96; ++i)
        exact &= !memcmp(cv_logo_row(&seal, i), WANDERZIRKUS_LOGO[i], sizeof seal.line);
    for (unsigned i = 0; i < 96; ++i) {
        unsigned row = i * 31u % 96u;
        exact &= !memcmp(cv_logo_row(&seal, row), WANDERZIRKUS_LOGO[row], sizeof seal.line);
    }
    check("packed logo decodes to the original 96 x 96 bitmap, including clipped seeks", exact);
#endif
    st_t s;
    uint32_t i;
    fr_t f;

    split_tracks();
    tracks_bank_updates();
    scope_updates();
    lock_turn_partial();
    sound_plot_partial();
    lock_icon_partial();

    /* a full repaint (a page change): at most the screen once, plus the 1 px rules (nothing drawn twice) */
    ui_host_init();
    pattern();
    home_tracks();
    memset(&s, 0, sizeof s);
    add(&s, frame());
    report("TRACKS full repaint", &s);
    check("TRACKS: a full repaint sends the screen about once (<= 58000 px)", s.max <= 58000u);
    ui_host_init();
    pattern();
    home_screen();
    memset(&s, 0, sizeof s);
    add(&s, frame());
    report("HOME full repaint", &s);
    check("HOME: a full repaint sends the screen about once (<= 58000 px)", s.max <= 58000u);

    /* TRACKS playing, nothing touched: the playheads and the meters only */
    start(0, 1);
    memset(&s, 0, sizeof s);
    for (i = 0; i < 120u; i++)
        add(&s, frame());
    report("TRACKS playing, idle", &s);
    check("TRACKS playing idle: <= 4000 px a frame on average", s.sum / s.n <= 4000u);
    check("TRACKS playing idle: no frame over 8000 px", s.max <= 8000u);
    memset(&s, 0, sizeof s);                          /* the 8 meters all moving: a hit on each every 4th frame */
    for (i = 0; i < 120u; i++) {
        uint32_t k;
        for (k = 0; k < NTRK; k++)
            if ((i + k) % 4u == 0u)
                trk[k].peak = (int16_t)(4000 + (int32_t)((i * 7919u + k * 104729u) % 28000u));
        add(&s, frame());
    }
    report("TRACKS playing, idle, 8 meters moving", &s);
    check("TRACKS playing idle, the meters moving: <= 4000 px a frame on average", s.sum / s.n <= 4000u);

    /* TRACKS stopped: an FM-1 knob (KNOB 2: LEVEL), a value a frame */
    start(0, 0);
    memset(&s, 0, sizeof s);
    for (i = 0; i < 30u; i++) {
        turn(EN_K1 + 1, (i & 8u) ? -1 : 1);
        add(&s, frame());
    }
    report("TRACKS stopped, FM-1 knob 2 (LEVEL) a value a frame", &s);
    check("TRACKS: an FM-1 knob value <= 7000 px", s.max <= 7000u);
    same_as_full("TRACKS after the FM-1 knob");

    /* TRACKS stopped: the SMC-Mixer's knob 1 (a message per click: "T1 TUNE 64"), a click a frame, then the
     * message runs out */
    start(0, 0);
    memset(&s, 0, sizeof s);
    for (i = 0; i < 30u; i++) {
        smc_knob(0, (i & 8u) ? -1 : 1);
        add(&s, frame());
    }
    report("TRACKS stopped, SMC knob a click a frame", &s);
    check("TRACKS: an SMC knob click <= 15000 px", s.max <= 15000u);
    check("TRACKS: an SMC knob click never repaints everything", !s.full);
    memset(&s, 0, sizeof s);
    for (i = 0; i < 60u; i++)
        add(&s, frame());
    report("TRACKS stopped, the SMC message running out", &s);
    check("TRACKS: the message's end <= 15000 px, no full repaint", s.max <= 15000u && !s.full);
    same_as_full("TRACKS after the SMC message");

    /* the same playing */
    start(0, 1);
    memset(&s, 0, sizeof s);
    for (i = 0; i < 30u; i++) {
        smc_knob(0, (i & 8u) ? -1 : 1);
        add(&s, frame());
    }
    for (i = 0; i < 60u; i++)
        add(&s, frame());
    report("TRACKS playing, SMC knob, the message out", &s);
    check("TRACKS playing: SMC knob clicks and the message's end never repaint everything", !s.full);
    same_as_full("TRACKS after the SMC message (playing)");

    /* HOME stopped: knob 1 (the model's first knob), a value a frame */
    start(1, 0);
    memset(&s, 0, sizeof s);
    for (i = 0; i < 30u; i++) {
        turn(EN_K1, (i & 8u) ? -1 : 1);
        add(&s, frame());
    }
    report("HOME stopped, knob 1 a value a frame", &s);
    check("HOME: a knob value <= 5000 px (the cell, the breadcrumb's text; the scope waits)", s.max <= 5000u);
    same_as_full("HOME after knob 1");

    /* HOME idle: the scope every other frame (reported) */
    start(1, 0);
    memset(&s, 0, sizeof s);
    for (i = 0; i < 60u; i++)
        add(&s, frame());
    report("HOME stopped, idle", &s);
    start(1, 1);
    memset(&s, 0, sizeof s);
    for (i = 0; i < 60u; i++)
        add(&s, frame());
    report("HOME playing, idle", &s);

    /* a message on HOME and its end; TEMPO's popup and its end */
    start(1, 0);
    memset(&s, 0, sizeof s);
    smc_knob(0, 1);
    for (i = 0; i < 60u; i++)
        add(&s, (f = frame()));
    report("HOME stopped, an SMC message and its end", &s);
    check("HOME: a message and its end never repaint everything", !s.full);
    same_as_full("HOME after a message");
    start(0, 0);
    memset(&s, 0, sizeof s);
    turn(EN_SELECT, 1);                               /* TRACKS: SELECT is the BPM (the TEMPO popup) */
    for (i = 0; i < 80u; i++)
        add(&s, frame());
    report("TRACKS stopped, TEMPO and its end", &s);
    check("TRACKS: TEMPO's popup and its end never repaint everything", !s.full);
    same_as_full("TRACKS after TEMPO");

    start(0, 0);
    turn(EN_K1, 4);
    fr_t selection = frame();
    printf("     TRACKS turn: %u LCD pixels\n", (unsigned)selection.px);
    check("all four TRACK detents move the cursor without a full repaint", song.sel == 4 && selection.px < FULL_PX);
    vs_full("TRACKS selected row");
    ui.menu = 1;
    ui.menu_sel = 0;
    ui.force = 1;
    uint32_t menu_pixels = frame().px;
    turn(EN_SELECT, 5);
    uint32_t row_pixels = frame().px;
    printf("     five menu detents: %u LCD pixels (full menu %u)\n", (unsigned)row_pixels, (unsigned)menu_pixels);
    check("five menu detents move five rows and repaint only two rows", ui.menu_sel == 5 && row_pixels == 2 * 240 * 14);
    vs_full("menu after a fast turn");
    ui.menu = 0;
    trig_banks();
    msg_tempo();
    popup_strip();
    sentinel();

    for (i = 1; i <= 24u; i++)
        fuzz(i * 7919u, 400);
    fuzz(47921u, 400);

    printf(fails ? "redraw_test: %d FAILED\n" : "redraw_test: all passed\n", fails);
    return fails != 0;
}

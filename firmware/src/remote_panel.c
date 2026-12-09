/* SPDX-License-Identifier: GPL-3.0-only
 * WZ_LINK_DIAG=1: the remote panel (docs/experiments/remote-panel.md, tools/fm1_remote.py). Command 0x13 of the update
 * protocol's framing, next to the diagnostics query 0x12 (editor.c ed_link_diag):
 *     F0 pack7(00 59 13 len24 op args chk) F7, chk the inverted low byte of the sum of op and args
 * Ops (args): 0 SCREEN, 1 DOWN id, 2 UP id, 3 TAP id ms16 (0: 120 ms), 4 TURN knob s8, 5 ALLUP.
 *   id    0..13 the buttons by label (panel.c B_*: FX SEL ENV LFO EDIT GLO HOME SAVE ARP SEQ PLAY REC OCT- OCT+, so a
 *         recalibrated panel still answers by label), 14..40 the note keys (0 = F3 .. 26 = G5, the HAL's key ids)
 *   knob  0 SELECT, 1 ALGORITHM, 2 PRESETS, 3..6 K1..K4 (panel.c EN_*), n detents + clockwise, |n| <= 100
 * Every command is answered with the screen text, whatever the op. The input arrives in remote_input.c as the scan
 * would deliver it. A command that cannot run now (a knob still turning, no free tap slot) is answered "busy".
 * The text is what the pages hand to their draw functions (wz_list, draw_menu: title, status line, hint, visible
 * rows, values, the selected row), plus the toast, the route, the transport and the pairing digits. Main loop only.
 * Reply: ASCII lines, the first "RP1 t=<ms> cmds=<n> ack=<result>". Nothing here runs before the first command. */
enum { RP_TXT = 704, RP_BODY = 825 };
static struct {
    char txt[RP_TXT];
    uint16_t n;
    uint8_t menu, route, valid;
    uint32_t seq;
    struct { uint8_t id, on; uint32_t at; } tap[8];
} rmt __attribute__((section(".pool")));

static void rp_cat(char *buf, unsigned cap, unsigned *n, const char *s)      /* our own text */
{
    for (; s && *s && *n + 1u < cap; s++)
        buf[(*n)++] = *s;
    buf[*n] = 0;
}
static void rp_str(char *buf, unsigned cap, unsigned *n, const char *s)      /* what a page hands over: one line */
{
    for (; s && *s && *n + 1u < cap; s++)
        buf[(*n)++] = (char)((uint8_t)*s < 32u ? ' ' : *s);
    buf[*n] = 0;
}
static void rp_num(char *buf, unsigned cap, unsigned *n, int32_t v)
{
    char b[14];
    fmt_int(b, v);
    rp_cat(buf, cap, n, b);
}

/* a list page as it draws it: rows top .. top + shown - 1 of count, row sel highlighted (99: none) */
static void rp_list(const char *kind, const char *title, const char *status, const char *const *rows,
                    const char *const *values, unsigned count, unsigned sel, const char *hint, unsigned top,
                    unsigned shown)
{
    unsigned n = 0, i;
    if (!rp_in.armed)
        return;
    rmt.txt[0] = 0;
    rp_cat(rmt.txt, RP_TXT, &n, "K=");
    rp_cat(rmt.txt, RP_TXT, &n, kind);
    rp_cat(rmt.txt, RP_TXT, &n, "\n");
    rmt.txt[n - 1u] = '\n';
    rp_cat(rmt.txt, RP_TXT, &n, "T=");
    rp_str(rmt.txt, RP_TXT, &n, title);
    rmt.txt[n++] = '\n';
    rp_cat(rmt.txt, RP_TXT, &n, "S=");
    rp_str(rmt.txt, RP_TXT, &n, status);
    rmt.txt[n++] = '\n';
    rp_cat(rmt.txt, RP_TXT, &n, "H=");
    rp_str(rmt.txt, RP_TXT, &n, hint);
    rmt.txt[n++] = '\n';
    rp_cat(rmt.txt, RP_TXT, &n, "N=");
    rp_num(rmt.txt, RP_TXT, &n, (int32_t)count);
    rp_cat(rmt.txt, RP_TXT, &n, " TOP=");
    rp_num(rmt.txt, RP_TXT, &n, (int32_t)top);
    rp_cat(rmt.txt, RP_TXT, &n, " SEL=");
    rp_num(rmt.txt, RP_TXT, &n, sel < count ? (int32_t)sel : -1);
    rmt.txt[n++] = '\n';
    for (i = top; i < count && i < top + shown && n + 48u < RP_TXT; i++) {
        rp_cat(rmt.txt, RP_TXT, &n, "R");
        rp_num(rmt.txt, RP_TXT, &n, (int32_t)i);
        rp_cat(rmt.txt, RP_TXT, &n, i == sel ? " > " : "   ");
        rp_str(rmt.txt, RP_TXT, &n, rows[i]);
        if (values && values[i] && values[i][0]) {
            rp_cat(rmt.txt, RP_TXT, &n, " | ");
            rp_str(rmt.txt, RP_TXT, &n, values[i]);
        }
        rmt.txt[n++] = '\n';
    }
    rmt.txt[n] = 0;
    rmt.n = (uint16_t)n;
    rmt.menu = ui.menu;
#if WZ_WIFI_SESSION
    rmt.route = wz_route;
#endif
    rmt.valid = 1;
}

static void rp_release(unsigned id)
{
    if (id < 14u)
        rp_in.want_btn &= ~(1u << panel.btn[id]);
    else
        rp_in.want_note &= ~(1u << (id - 14u));
}
static void rp_press(unsigned id)
{
    if (id < 14u)
        rp_in.want_btn |= 1u << panel.btn[id];
    else
        rp_in.want_note |= 1u << (id - 14u);
}

/* taps end here (every main-loop pass, ed_service) */
static void rp_service(void)
{
    unsigned i;
    if (!rp_in.armed)
        return;
    for (i = 0; i < 8u; i++)
        if (rmt.tap[i].on && (int32_t)(fm1_ms - rmt.tap[i].at) >= 0) {
            rmt.tap[i].on = 0;
            rp_release(rmt.tap[i].id);
        }
}

static const char *rp_cmd(const uint8_t *b, uint32_t n)
{
    unsigned i, id;
    if (!rp_in.armed) {
        memset(&rmt, 0, sizeof rmt);
        rp_in.armed = 1;
        ui.force = 1;                      /* every page draws again: the readback starts from a whole screen */
    }
    rmt.seq++;
    if (!n || b[0] == 0)
        return "ok";
    id = n > 1u ? b[1] : 0xFFu;
    switch (b[0]) {
    case 1: case 2: case 3:
        if (id > 40u)
            return "badid";
        if (b[0] == 2u) {
            for (i = 0; i < 8u; i++)
                if (rmt.tap[i].on && rmt.tap[i].id == id)
                    rmt.tap[i].on = 0;
            rp_release(id);
            return "ok";
        }
        if (b[0] == 3u) {
            uint32_t ms = n >= 4u ? (uint32_t)b[2] | (uint32_t)b[3] << 8 : 0u;
            unsigned slot = 8;
            for (i = 0; i < 8u; i++)
                if (rmt.tap[i].on && rmt.tap[i].id == id)
                    slot = i;
            for (i = 0; slot == 8u && i < 8u; i++)
                if (!rmt.tap[i].on)
                    slot = i;
            if (slot == 8u)
                return "busy";
            rmt.tap[slot].id = (uint8_t)id;
            rmt.tap[slot].on = 1;
            rmt.tap[slot].at = fm1_ms + (ms ? ms : 120u);
        }
        rp_press(id);
        return "ok";
    case 4: {
        int32_t d = n >= 3u ? (int8_t)b[2] : 0;
        if (id > 6u)
            return "badid";
        if (!d || d > 100 || d < -100)
            return "badarg";
        if (rp_in.req[panel.enc[id]] || rp_in.ovr[panel.enc[id]])
            return "busy";
        rp_in.req[panel.enc[id]] = (int8_t)(d * panel.dir[id]);
        return "ok";
    }
    case 5:
        for (i = 0; i < 8u; i++)
            rmt.tap[i].on = 0;
        rp_in.want_btn = rp_in.want_note = 0;
        return "ok";
    }
    return "badop";
}

#if WZ_WIFI_SESSION
static const char *const rp_route_name[] = {
    "ROOT", "SESSION", "OUTPUT", "PHONES", "OVERVIEW", "CODE", "TIME", "WARN", "ALIGN", "FORGET", "LEAVE",
    "RESUME", "MIXER", "CONTROLS", "DISPLAY", "PROJECTS"
};
#endif

/* the reply body: state lines, then the list the page drew last (rp_list) */
static uint32_t rp_reply(uint8_t *o, uint32_t cap, const char *ack)
{
    char *b = (char *)o;
    unsigned n = 0, i;
    int fresh = rmt.valid && rmt.menu == ui.menu;
#if WZ_WIFI_SESSION
    fresh = fresh && (ui.menu != 3u || rmt.route == wz_route);
#endif
    b[0] = 0;
    rp_cat(b, cap, &n, "RP1 t=");
    rp_num(b, cap, &n, (int32_t)fm1_ms);
    rp_cat(b, cap, &n, " cmds=");
    rp_num(b, cap, &n, (int32_t)rmt.seq);
    rp_cat(b, cap, &n, " ack=");
    rp_str(b, cap, &n, ack);
    rp_cat(b, cap, &n, "\nmenu=");
    rp_num(b, cap, &n, ui.menu);
    rp_cat(b, cap, &n, " home=");
    rp_num(b, cap, &n, ui.home);
    rp_cat(b, cap, &n, " page=");
    rp_num(b, cap, &n, ui.page);
    /* play: the transport as heard, the sequencer running and the output not held silent. A guest renders the
     * host's pattern with its own sequencer, started with the host's (bt_fml_block), and stays silent while it
     * syncs or waits for the next bar (session_quiet). seq: the sequencer alone. lead: the leader's transport as
     * this follower last heard it, -1 when not following (CLK LINK). */
    rp_cat(b, cap, &n, " play=");
#if FELUCCA_BLE && FELUCCA_HEADPHONE_AUDIO
    rp_num(b, cap, &n, song.playing && !session_quiet);
#else
    rp_num(b, cap, &n, song.playing);
#endif
    rp_cat(b, cap, &n, " seq=");
    rp_num(b, cap, &n, song.playing);
    rp_cat(b, cap, &n, " lead=");
#if FELUCCA_BLE
    rp_num(b, cap, &n, bt_fml.role == FML_FOLLOWER ? bt_fml.l_playing : -1);
#else
    rp_num(b, cap, &n, -1);
#endif
    rp_cat(b, cap, &n, " busy=");
    rp_num(b, cap, &n, transport_busy());
#if WZ_WIFI_SESSION
    rp_cat(b, cap, &n, " route=");
    rp_num(b, cap, &n, wz_route);
    rp_cat(b, cap, &n, "(");
    rp_cat(b, cap, &n, wz_route < sizeof rp_route_name / sizeof *rp_route_name ? rp_route_name[wz_route] : "?");
    rp_cat(b, cap, &n, ")");
#endif
    rp_cat(b, cap, &n, "\nfresh=");
    rp_num(b, cap, &n, fresh);
    rp_cat(b, cap, &n, " input=");
    for (i = 0; i < 14u; i++)
        rp_cat(b, cap, &n, (rp_in.want_btn >> panel.btn[i]) & 1u ? "B" : "-");
    rp_cat(b, cap, &n, " notes=");
    rp_num(b, cap, &n, (int32_t)(rp_in.want_note & 0x7FFFFFFu));
    rp_cat(b, cap, &n, " turning=");
    for (i = 0; i < 7u; i++)
        rp_cat(b, cap, &n, rp_in.req[panel.enc[i]] || rp_in.ovr[panel.enc[i]] ? "T" : "-");
    rp_cat(b, cap, &n, "\ntoast=");
    if (ui.msg_t)
        rp_str(b, cap, &n, ui.msg);
    rp_cat(b, cap, &n, "\nbtmsg=");
#if WZ_WIFI_SESSION
    if (btp.msg_t && btp.msg)
        rp_str(b, cap, &n, btp.msg);
    rp_cat(b, cap, &n, "\nguide=");
    rp_num(b, cap, &n, pair_guided);
    rp_cat(b, cap, &n, " fail=");
    rp_num(b, cap, &n, guide.fail);
    rp_cat(b, cap, &n, " sas_state=");
    rp_num(b, cap, &n, pair_guided == 1u ? guide.v.state : 0);
    rp_cat(b, cap, &n, " sas=");
    if (pair_guided == 1u && !guide.fail && (guide.v.state == WZ_SAS_CHECK || guide.v.state == WZ_SAS_WAIT)) {
        char sas[8];
        uint32_t c = guide.v.code;
        for (int k = 6; k >= 0; --k) {
            if (k == 3) { sas[k] = ' '; continue; }
            sas[k] = (char)('0' + c % 10u);
            c /= 10u;
        }
        sas[7] = 0;
        rp_cat(b, cap, &n, sas);
    } else
        rp_cat(b, cap, &n, "-");
    rp_cat(b, cap, &n, " name=");
    rp_str(b, cap, &n, guide.v.name);
    rp_cat(b, cap, &n, " mode=");
    rp_num(b, cap, &n, pair_guided == 1u ? !!guide_guest() : -1);
    rp_cat(b, cap, &n, "\nlinked=");
    rp_num(b, cap, &n, ws_live());
    rp_cat(b, cap, &n, " fml=");
    rp_num(b, cap, &n, ble_fml_ready());
#endif
    rp_cat(b, cap, &n, " hp=");
    rp_str(b, cap, &n, headphone_radio_label());
    rp_cat(b, cap, &n, " media=");
    rp_num(b, cap, &n, headphone_radio_has_media());
    rp_cat(b, cap, &n, " stream=");
    rp_num(b, cap, &n, headphone_audio_active());
    rp_cat(b, cap, &n, "\n");
    if (fresh && n + rmt.n < cap) {
        memcpy(b + n, rmt.txt, rmt.n);
        n += rmt.n;
    } else
        rp_cat(b, cap, &n, "K=NONE\n");
    return n;
}

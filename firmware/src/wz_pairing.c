/* SPDX-License-Identifier: GPL-3.0-only */
/* Guided session pairing (WZ-PANEL-FLOWS.md, Session). Nobody types a code.
 * The guest picks a host by name. Both panels show the same six digits and
 * each player approves. The radio (wifi/wz_sas.c) derives the bond that the
 * existing WPA2 reconnect path saves only after the link comes up.
 * pair_guided: 1 pairing or showing a failure, 2 approved and connecting. */
enum { GUIDE_CONNECT_MS = 20000 };
static struct {
    uint8_t sel, id[6], fail, told;
    uint32_t at;
    wz_sas_view_t v;
} guide;
static struct {
    char sas[8], name[24], host[6][17], tail[6][6];
} guide_text __attribute__((section(".pool")));
static const char *const guide_why[] = {
    "", "PARTNER LOST", "DECLINED", "CANCELLED", "CHECK FAILED", "TIMED OUT"
};

static void wz_quit(int forget);
static int guide_guest(void) { return song.g[G_CLOCK] == CLK_LINK; }
static void guide_restart(void)
{
    guide.fail = guide.told = 0;
    wz_sas_open(wz_player_name(0));
    wz_sas_view(&guide.v);
}
static void guide_start(void)
{
    memset(&guide, 0, sizeof guide);
    pair_guided = 1;
    guide_restart();
}
static void guide_stop(void)
{
    if (pair_guided) wz_sas_close();
    pair_guided = 0;
}
static void guide_failed(unsigned why)
{
    if (!guide_guest()) {
        /* A host keeps waiting. Say once what happened to the last guest. */
        bt_say(guide_why[why]);
        guide_restart();
        return;
    }
    wz_sas_close();
    guide.fail = (uint8_t)why;
}

/* Every main-loop pass, also while the player is elsewhere. */
static void guide_frame(void)
{
    if (!pair_guided) return;
    if (pair_guided == 2) {
        if (ble_fml_ready()) pair_guided = 0;
        else if (fm1_ms - guide.at > GUIDE_CONNECT_MS) {
            /* Nothing was saved. The bond is stored only on a WPA2 link. */
            memset(pair_code, 0, sizeof pair_code);
            pair_guided = 1;
            guide_failed(WZ_SAS_TIMEOUT);
        }
        return;
    }
    if (guide.fail) return;
    wz_sas_view(&guide.v);
    if (guide.v.state == WZ_SAS_DONE && wz_sas_bond(pair_code)) {
        wz_sas_close();
        pair_guided = 2;
        guide.at = fm1_ms;
    } else if (guide.v.state == WZ_SAS_FAIL) guide_failed(guide.v.reason);
    else if (guide.v.state == WZ_SAS_CHECK && !guide.told && (ui.menu != 3 || wz_route != WZ_CODE)) {
        guide.told = 1;
        ui_message("SESSION: CHECK NUMBER");
    }
}

static void guide_input(int move, int ok, int back)
{
    unsigned st = guide.v.state;
    if (pair_guided == 2 || (guide.fail && back)) { if (back) wz_quit(0); return; }
    if (guide.fail) { if (ok) guide_restart(); return; }
    if (st >= WZ_SAS_LINK && st <= WZ_SAS_WAIT) {
        if (back) guide_restart();
        else if (ok && st == WZ_SAS_CHECK) wz_sas_decide(1);
        return;
    }
    if (back) { wz_quit(0); return; }
    if (!guide_guest()) return;
    uint8_t id[6];
    char name[17];
    unsigned n = wz_sas_hosts(0, id, name);
    if (move && n) {
        guide.sel = (uint8_t)row_turn(guide.sel < n ? guide.sel : 0, move, n);
        wz_sas_hosts(guide.sel, guide.id, name);
    /* The identity drawn last, never whatever now sits at that row. */
    } else if (ok && n && !wz_sas_pick(guide.id)) bt_say("HOST GONE");
}

static unsigned guide_draw(const char **title, const char **status, const char **rows, const char **values,
                           const char **hint, unsigned *sel)
{
    int guest = guide_guest();
    if (pair_guided == 1 && !guide.fail) wz_sas_view(&guide.v);
    unsigned st = guide.v.state, n = 1;
    *title = bt_time_only() ? "TIME SYNC" : guest ? "JOIN A PROJECT" : "HOST A PROJECT";
    *hint = "OCT- CANCEL";
    *sel = 99;
    str_cpy(guide_text.name, guide.v.name[0] ? guide.v.name : guest ? "HOST" : "GUEST", sizeof guide_text.name);
    rows[0] = guide_text.name;
    if (guide.fail) {
        *title = "NOT PAIRED";
        *status = guide_why[guide.fail];
        *hint = "OCT+ RETRY   OCT- BACK";
    } else if (pair_guided == 2) {
        *status = "APPROVED  /  CONNECTING";
        values[0] = "OK";
    } else if (st == WZ_SAS_CHECK || st == WZ_SAS_WAIT) {
        uint32_t c = guide.v.code;
        for (int i = 6; i >= 0; --i) {
            if (i == 3) { guide_text.sas[i] = ' '; continue; }
            guide_text.sas[i] = (char)('0' + c % 10u);
            c /= 10u;
        }
        guide_text.sas[7] = 0;
        *title = "CHECK THE NUMBER";
        *status = st == WZ_SAS_CHECK ? "SAME NUMBER ON BOTH?" : "WAITING FOR PARTNER";
        rows[1] = guide_text.sas;
        wz_big_row = 1;
        values[1] = st == WZ_SAS_WAIT ? "OK" : 0;
        n = 2;
        if (st == WZ_SAS_CHECK) *hint = "OCT+ SAME    OCT- NOT SAME";
    } else if (st == WZ_SAS_LINK) {
        *status = "CONNECTING  /  KEYS";
    } else if (!guest) {
        *status = "WAITING FOR A GUEST";
        rows[0] = "VISIBLE AS";
        values[0] = wz_player_name(0);
    } else {
        uint8_t id[6];
        int found = -1;
        n = wz_sas_hosts(0, id, guide_text.host[0]);
        if (n > 6) n = 6;
        for (unsigned i = 0; i < n; ++i) {
            wz_sas_hosts(i, id, guide_text.host[i]);
            /* Two players may share a name: the radio address tells them apart. */
            *bt_hex2(bt_hex2(guide_text.tail[i], id[4]), id[5]) = 0;
            rows[i] = guide_text.host[i];
            values[i] = guide_text.tail[i];
            if (!memcmp(id, guide.id, 6)) found = (int)i;
        }
        /* Keep the highlight on the same host while others come and go. */
        if (found >= 0) guide.sel = (uint8_t)found;
        else if (n) {
            if (guide.sel >= n) guide.sel = (uint8_t)(n - 1);
            wz_sas_hosts(guide.sel, guide.id, guide_text.name);
        }
        *status = n ? "PICK THE HOST" : "SEARCHING";
        if (n) { *sel = guide.sel; *hint = "OCT+ JOIN    OCT- CANCEL"; }

    }
    return n;
}

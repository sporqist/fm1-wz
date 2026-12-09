/* SPDX-License-Identifier: GPL-3.0-only */
/* Local Classic headset flow. FM-Link, output policy and transport stay live. */
enum { PH_HOME, PH_PREP, PH_FIND, PH_DETAILS, PH_LINK, PH_LISTEN, PH_HELP, PH_FORGET, PH_ERROR };
static struct {
    uint8_t page, sel, index, operation, active, live, linked;
    uint32_t since, signature;
    uint8_t confirm[6];
    const char *error;
} ph;

static unsigned ph_live(hp_status_t s) { return s.phase == HP_SENDING || s.phase == HP_PAUSED; }

static void ph_page(unsigned page)
{
    ph.page = page;
    if (page == PH_LINK) ph.linked = 0;
    ph.sel = 0;
    ph.since = fm1_ms;
    ui.force = 1;
}

static void phones_open(void)
{
    bt_st_load();
    ph.active = 1;
    ph.operation = HP_SCAN;
    ph.live = ph_live(hp_status());
    ph_page(PH_HOME);                               /* (BLUETOOTH and AUTOSTART are its last rows) */
}

static void phones_close(void)
{
    if (!ph.active) return;
    if (ph.page == PH_FIND || ph.page == PH_DETAILS || (ph.page == PH_LINK && !ph_live(hp_status())))
        headphone_radio_stop();
    ph.active = 0;
}

static void ph_fail(const char *why)
{
    ph.error = why;
    ph_page(PH_ERROR);
}

static void ph_begin(unsigned op)
{
    ph.operation = op;
    if (safe_start || ble_ui_state() == BLE_ST_FAILED) {
        ph_fail("RADIO UNAVAILABLE");
        return;
    }
    if (!btp.on) wz_start_radio();
    if (!hp_request(op, ph.index)) {
        ph_fail("CANNOT START");
        return;
    }
    ph_page(op == HP_SCAN ? PH_FIND : PH_LINK);
}

static void ph_restart(void)
{
    ph.operation = HP_CONNECT;
    if (headphone_radio_reconnect()) ph_page(PH_LINK);
    else ph_begin(HP_CONNECT);
}

static void phones_input(uint32_t pressed)
{
    hp_status_t s = hp_status();
    unsigned back = (pressed >> panel.btn[B_OCTDN]) & 1u, ok = (pressed >> panel.btn[B_OCTUP]) & 1u;
    int move = panel_enc(EN_SELECT), turn = panel_enc(EN_K1);
    unsigned live = ph_live(s), page = ph.page, age = fm1_ms - ph.since;
    if (back) {
        if (page == PH_DETAILS) {
            ph_page(PH_FIND);
            ph.sel = ph.index;
        } else if (page == PH_HOME) {
            phones_close();
            wz_back();
        } else {
            if (page == PH_FIND || (page == PH_LINK && !live)) headphone_radio_stop();
            ph_page(PH_HOME);
        }
        return;
    }
    if (live != ph.live) {
        ph.live = live;
        ph.sel = 0;
        if (page == PH_LISTEN || page == PH_HELP || page == PH_HOME || page == PH_FORGET || page == PH_ERROR) {
            ph_page(PH_HOME);
            return;
        }
    }
    if (page == PH_LINK || page == PH_FIND) {
        if (page == PH_LINK && (s.phase == HP_VOLUME || s.phase == HP_AUDIO)) ph.linked = 1;
        if (page == PH_LINK && live && age >= 100u) {
            ph_page(PH_LISTEN);
            return;
        }
        if (page == PH_FIND && s.phase == HP_RESULTS && !s.count) {
            ph_fail("NO DEVICES FOUND");
            return;
        }
        if ((age >= 250u && (s.phase == HP_FAILED || s.phase == HP_OFFLINE || s.phase == HP_IDLE)) ||
            (age >= 30000u && s.phase != HP_RESULTS)) {
            unsigned hint = page == PH_LINK ? hp_hint() : HP_HINT_NONE;
            /* A failed CONNECT keeps the radio's automatic retry (HOME: RETRYING); stopping here
             * switched it off while the radio page still read RETRY LAST. A search, or an attempt
             * still running at the time limit, is cancelled. */
            if (page == PH_FIND || (s.phase != HP_FAILED && s.phase != HP_IDLE))
                headphone_radio_stop();
            if (page == PH_LINK && ph.operation == HP_CONNECT && hint != HP_HINT_PAIR)
                headphone_radio_enable();
            ph_fail(page == PH_FIND ? "SCAN FAILED" : hint == HP_HINT_PAIR ? "PAIRING LOST: PAIR AGAIN" :
                    hint == HP_HINT_BUSY ? "BUDS BUSY: CLOSE ON PHONE" :
                    ph.linked ? "AUDIO DID NOT OPEN" : "CONNECTION TIMED OUT");
            if (hint == HP_HINT_PAIR && phone_db.has_last) ph.operation = HP_REPAIR;
            return;
        }
    }
    unsigned base = live ? 5u : phone_db.has_last ? 3u : 1u;   /* (HOME: the headset rows, then BLUETOOTH, AUTOSTART) */
    unsigned n = page == PH_HOME ? base + 2u :
                 page == PH_FIND ? s.count + (s.phase == HP_RESULTS) :
                 page == PH_HELP ? 4u : page == PH_LINK ? 0u : page == PH_PREP ? 1u : 2u;
    if (!n) return;
    if (ph.sel >= n) ph.sel = 0;
    if (move) ph.sel = (uint8_t)row_turn(ph.sel, move, n);
    unsigned k = ph.sel;
    if (live && page == PH_HOME && !k && turn) headphone_radio_volume(turn);
    if (page == PH_HOME && k >= base) {
        if (k == base) {                            /* BLUETOOTH: K1 right ON, left OFF; OCT+ toggles */
            if (turn > 0 || (ok && !btp.on)) wz_start_radio();
            else if (turn < 0 || ok) bt_page_off();
        } else {                                    /* AUTOSTART: saved with the menu, acts at power-on */
            bt_set_t set;
            bt_set_get(&set);
            set.autostart = (uint8_t)(turn > 0 ? 1u : turn < 0 ? 0u : ok ? !set.autostart : set.autostart);
            bt_set_put(&set);
        }
        return;
    }
    if (!ok) return;
    switch (page) {
    case PH_HOME:
        if (live && !k) break;
        if (live && k == 1) ph_restart();
        else if (live && k == 2) ph_page(PH_HELP);
        else if (live && k == 3) { headphone_radio_stop(); ph_page(PH_HOME); }
        else if (!live && phone_db.has_last && !k) ph_begin(HP_CONNECT);
        else if (!live && k == 2) {
            if (!btp.on) wz_start_radio();
            headphone_radio_stop();
            memcpy(ph.confirm, phone_db.last, 6);
            ph_page(PH_FORGET);
        } else { ph.operation = HP_SCAN; ph_page(PH_PREP); }
        break;
    case PH_PREP: ph_begin(ph.operation); break;
    case PH_FIND:
        if (k == s.count) ph_begin(HP_SCAN);
        else if (hp_device(k)) { ph.index = (uint8_t)k; ph_page(PH_DETAILS); }
        break;
    case PH_DETAILS: ph_begin(k ? HP_SCAN : HP_CHOOSE); break;
    case PH_LISTEN: ph_page(k ? PH_HELP : PH_HOME); break;
    case PH_HELP:
        if (!k) ph_restart();
        else if (k == 1) ph_begin(HP_CONNECT);
        else if (k == 2) ph_page(PH_HOME);
        else { ph.operation = HP_REPAIR; ph_page(PH_PREP); }
        break;
    case PH_FORGET:
        if (k && (!phone_db.has_last || memcmp(ph.confirm, phone_db.last, 6) || !hp_forget(ph.confirm))) {
            ph.operation = 0;
            ph_fail("NOT FORGOTTEN");
        } else ph_page(PH_HOME);
        break;
    case PH_ERROR:
        if (k) { ph.operation = HP_SCAN; ph_page(PH_PREP); }
        else if (ph.operation == HP_REPAIR) ph_page(PH_PREP);   /* the headset in pairing mode first */
        else if (ph.operation) ph_begin(ph.operation);
        else ph_page(PH_HOME);
        break;
    }
}

static unsigned ph_autostart(void)
{
    bt_set_t set;
    bt_set_get(&set);
    return set.autostart;
}

static void ph_suffix(char *out, const uint8_t *addr)
{
    *bt_hex2(bt_hex2(out, addr[1]), addr[0]) = 0;
}

static void phones_draw(void)
{
    static const char *const phases[] = {"DISCONNECTED", "STARTING RADIO", "SEARCHING", "CHOOSE DEVICE",
        "CONNECTING", "PAIRING", "OPENING AUDIO", "AUDIO SENDING", "AUDIO PAUSED", "CLOSING LINK",
        "CONNECTION FAILED", "UNAVAILABLE", "CHECKING VOLUME"};
    static const char *const routes[] = {"MUTE WITH BT", "PLAY WITH BT", "DIGITAL ONLY"};
    hp_status_t s = hp_status();
    unsigned live = ph_live(s), age = fm1_ms - ph.since;
    const char *rows[10], *values[10] = {0}, *route = routes[speaker_mode()];
    const char *status = phases[s.phase], *hint = "OCT- BACK     OCT+ SELECT";
    char name[26], vol[12], pending[12], line[26], names[8][26], id[5];
    const hp_device_t *d = ph.page == PH_DETAILS || (ph.page == PH_LINK && ph.operation == HP_CHOOSE) ?
                           hp_device(ph.index) : 0;
    const uint8_t *addr = d ? d->addr : phone_db.last;
    const char *label = d ? d->label : phone_db.has_last && !memcmp(phone_card.peer.addr, addr, 6) ?
                        phone_card.peer.label : "";
    ph_suffix(id, addr);
    bt_name(name, label, sizeof name);
    if (!name[0]) {
        str_cpy(name, "HEADSET ", sizeof name);
        str_append(name, id, sizeof name);
    }
    const char *title = name;
    if (s.volume >= 0) { fmt_int(vol, s.volume); str_append(vol, "/127", sizeof vol); }
    else str_cpy(vol, s.volume == -2 ? "N/A" : "UNKNOWN", sizeof vol);
    unsigned n = 0;
#define PH_ROW(key, value) do { rows[n] = (key); values[n++] = (value); } while (0)
    switch (ph.page) {
    case PH_HOME:
        if (live) {
            PH_ROW("K1 VOLUME", vol);
            PH_ROW("RESTART AUDIO", 0);
            PH_ROW("NO SOUND?", 0);
            PH_ROW("DISCONNECT", 0);
            PH_ROW("PAIR NEW", 0);
            PH_ROW("BLUETOOTH", btp.on ? "ON" : "OFF");
            PH_ROW("AUTOSTART", ph_autostart() ? "ON" : "OFF");
            if (s.pending >= 0) { fmt_int(pending, s.pending); PH_ROW("REQUESTED", pending); }
            PH_ROW("BATTERY", "N/A");
            if (ph.sel == 3) hint = speaker_mode() == SPEAKER_MUTE_WITH_BT ?
                                    "SPEAKER MAY RETURN" : "OFF UNTIL CONNECT / BOOT";
            else if (s.volume == -2) hint = "MASTER SETS LOCAL MIX";
        } else {
            if (phone_db.has_last) PH_ROW("CONNECT", id);
            else title = "HEADPHONES";
            PH_ROW("PAIR NEW", 0);
            if (phone_db.has_last) PH_ROW("FORGET", 0);
            PH_ROW("BLUETOOTH", btp.on ? "ON" : "OFF");
            PH_ROW("AUTOSTART", ph_autostart() ? "ON" : "OFF");
            if (s.retry && phone_db.has_last && (s.phase == HP_IDLE || s.phase == HP_FAILED)) status = "RETRYING";
            if (phone_db.has_last && hp_hint() == HP_HINT_PAIR) status = "PAIRING LOST: PAIR AGAIN";
        }
        break;
    case PH_PREP:
        if (ph.operation != HP_REPAIR) title = "PAIR HEADPHONES";
        status = "USE HEADSET PAIRING MODE";
        PH_ROW(ph.operation == HP_REPAIR ? "PAIR AGAIN" : "SCAN", 0);
        PH_ROW("OUTPUT", route);
        PH_ROW("LOWER MASTER FIRST", 0);
        if (ph.operation == HP_REPAIR) PH_ROW("REPLACES SAVED KEY", id);
        if (speaker_mode() == SPEAKER_MUTE_WITH_BT) PH_ROW("SPEAKER MAY RETURN", 0);
        break;
    case PH_FIND:
        title = "PAIR HEADPHONES";
        if (s.phase == HP_SEARCH) {
            fmt_int(line, age / 1000u);
            str_append(line, "S  FOUND ", sizeof line);
            fmt_int(line + str_len(line), s.count);
            str_append(line, (age / 500u) & 1u ? "  >" : "   >", sizeof line);
            status = line;
        }
        for (unsigned i = 0; i < s.count; i++) {
            const hp_device_t *a = hp_device(i);
            if (!a) break;
            bt_name(names[i], a->label, 19);
            str_append(names[i], " ", sizeof names[i]);
            ph_suffix(names[i] + str_len(names[i]), a->addr);
            PH_ROW(names[i], phone_db.has_last && !memcmp(a->addr, phone_db.last, 6) ? "*" : 0);
        }
        if (s.phase == HP_RESULTS) PH_ROW("SCAN AGAIN", 0);
        if (!n) PH_ROW("LOOKING FOR HEADPHONES", 0);
        hint = "OCT- CANCEL   OCT+ DETAIL";
        break;
    case PH_DETAILS:
        status = str_len(label) > 25 ? label + 25 : "SELECTED HEADSET";
        PH_ROW("CONNECT", id);
        PH_ROW("SCAN AGAIN", 0);
        break;
    case PH_LINK:
        PH_ROW("HEADSET", id);
        if (ph.linked) PH_ROW("DEVICE LINK", "OK");
        PH_ROW("OUTPUT", route);
        hint = "OCT- CANCEL";
        break;
    case PH_LISTEN:
    case PH_HELP:
        status = ph.page == PH_LISTEN ? "CAN YOU HEAR IT?" : "NO SOUND?";
        if (ph.page == PH_LISTEN) {
            PH_ROW("DONE", 0);
            PH_ROW("NO SOUND?", 0);
        } else {
            PH_ROW("RESTART AUDIO", 0);
            PH_ROW("RECONNECT", 0);
            PH_ROW("CHECK VOLUME", vol);
            PH_ROW("PAIR AGAIN", 0);
            hint = "CHECK MASTER + OTHER BT";
        }
        PH_ROW("BT INPUT", s.input == 2 ? "SIGNAL" : s.input ? "QUIET" : "OFF");
        PH_ROW("PACKETS", s.phase == HP_SENDING ? "MOVING" : "PAUSED");
        PH_ROW("OUTPUT", route);
        if (ph.page == PH_LISTEN) PH_ROW("HEADSET VOL", vol);
        break;
    case PH_FORGET:
        status = "REMOVE SAVED PAIRING?";
        PH_ROW("KEEP", 0);
        PH_ROW("FORGET", id);
        break;
    default:
        title = "HEADPHONES";
        status = ph.error;
        PH_ROW(ph.operation == HP_REPAIR ? "PAIR AGAIN" : ph.operation ? "RETRY" : "BACK", 0);
        PH_ROW("PAIR NEW", 0);
        break;
    }
#undef PH_ROW
    unsigned h = bt_hash(2166136261u ^ ph.sel, title, str_len(title));
    h = bt_hash(h, status, str_len(status));
    h = bt_hash(h, hint, str_len(hint));
    for (unsigned i = 0; i < n; i++) {
        h = bt_hash(h, rows[i], str_len(rows[i]));
        if (values[i]) h = bt_hash(h, values[i], str_len(values[i]));
    }
    if (!ui.force && h == ph.signature) return;
    ph.signature = h;
    wz_list(title, status, rows, values, n, ph.sel < n ? ph.sel : 0, hint);
}

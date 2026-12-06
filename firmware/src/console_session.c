/* SPDX-License-Identifier: GPL-3.0-only */
static const char session_help[] = "session info | host | browse | peers | join PEER_ID | close | [solo] play | [solo] stop\r\n";

static void con_peer_id(char id[13], const uint8_t addr[6])
{
    char *end = id;
    for (unsigned i = 6; i--;)
        end = bt_hex2(end, addr[i]);
    *end = 0;
}

/* A saved host can connect before a scan reports it. Include that link
 * once, alongside recent FM-1 advertisements, with its actual address type. */
static void con_session(const char *p)
{
    char id[13];
    bt_st_load();
    if (con_word(&p, "info")) {
        uint32_t code;
        con_peer_id(id, bt_st.r.mac);
        con_puts("id "); con_puts(id); con_puts("\r\n");
        con_kv("radio", ble_ui_state());
        con_kv("advertiser", ble_ui_role_now());
        con_kv("time_sync", bt_time_only());
        con_kv("waiting", !bt_time_only() && !ws.mode && (bt_st.r.rsv[1] || bt_join_wait));
        con_kv("fm_link", ws_live());
        con_kv("clock_ok", bt_fml.off_ok);
        con_kv("step", trk[0].seq_idx);
        con_kv("steps_played", trk[0].seq_cnt);
        con_kv("grid_valid", ws.mode == WS_SHARE ? ws.peer[0].valid : ws.valid);
        con_kv("grid_mask", ws.mode == WS_SHARE ? ws.peer[0].view.mask : ws.view.mask);
        con_puts("radio_error "); con_puts(ble_ui_err(&code)); con_puts("\r\n");
        return;
    }
    if (con_word(&p, "close")) {
        if (*p || bt_session_busy(0)) {
            con_puts("STOP AND CLOSE SESSION FIRST\r\n");
            return;
        }
        bt_session_cancel_wait();
        if (ws.mode) {
            ws_mode(WS_OFF);
            song.seq_mode = 0;
            ui.force = 1;
        }
        bt_st_poll();
        con_puts("OK\r\n");
        return;
    }
    int solo = con_word(&p, "solo");
    int play = con_word(&p, "play");
    if (play || con_word(&p, "stop")) {
        int ready = solo ? ws.mode == WS_OFF && !ws_live() && song.g[G_CLOCK] == 0 :
                    ws.mode == WS_SHARE && (!play || (ws_live() && live.active && fm1_ms-live.heard < 1500u));
        if (*p || !ready || safe_start || (play && (UI_RESTORING() || ui.confirm))) {
            con_puts("NEED READY HOST\r\n");
            return;
        }
        fm1_irq_off();
        if (!play || (!song.playing && !replica.want_start && !bt_fml.pending))
            transport_req = play ? 1 : 2;
        fm1_irq_on();
        con_puts("OK\r\n");
        return;
    }
    if (solo) { con_puts("INVALID ARGUMENT\r\n"); return; }
    int browse = con_word(&p, "browse");
    int host = !browse && con_word(&p, "host");
    int join = !host && !browse && con_word(&p, "join");
    int peers = !join && !host && !browse && con_word(&p, "peers");
    if (!*p && ((host && ws.mode == WS_SHARE) || (browse && ws.mode == WS_EDIT))) {
        con_puts("OK\r\n");
        return;
    }
    if (!peers && !(join && ws.mode == WS_EDIT) && (ws.mode || bt_session_busy(join || browse))) {
        con_puts("STOP AND CLOSE SESSION FIRST\r\n");
        return;
    }
    if (join || peers) {
        ble_ui_dev_t seen;
        ble_ui_slot_t slot;
        int linked = !ble_ui_role_now() && ble_ui_slot(BT_KIND_FM1, &slot) && slot.st == BLE_LS_UP;
        int found = 0;
        for (unsigned i = 0;; i++) {
            if (!i && linked) {
                memcpy(seen.addr, slot.addr, 6);
                seen.type = slot.type;
                str_cpy(seen.name, "Felucca FM-1", sizeof seen.name);
            } else {
                if (!ble_ui_dev(i - linked, &seen)) break;
                if (bt_dev_kind(seen.name) != BT_KIND_FM1 || fm1_ms - seen.seen_ms > BT_AROUND_MS ||
                    (linked && !memcmp(seen.addr, slot.addr, 6)))
                    continue;
            }
            con_peer_id(id, seen.addr);
            if (peers) {
                con_puts(id); con_puts(" "); con_puts(seen.name); con_puts("\r\n");
            } else if (con_word(&p, id)) {
                if (*p) break;
                if (ws.mode == WS_EDIT) {
                    con_puts(!i && linked ? "OK\r\n" : "CLOSE SESSION FIRST\r\n");
                    return;
                }
                bt_dev_t peer = {.kind = BT_KIND_FM1, .type = seen.type};
                str_cpy(peer.name, seen.name, sizeof peer.name);
                memcpy(peer.addr, seen.addr, 6);
                if (i || !linked) bt_devs_add(&peer);
                memcpy(bt_join_addr, seen.addr, 6);
                bt_join_addr[6] = seen.type;
                found = 1;
                break;
            }
        }
        if (peers) return;
        /* Require the exact scan match, including consumption of the whole ID. */
        if (!found) {
            con_puts("USE SESSION BROWSE THEN SESSION JOIN <ID FROM PEERS>\r\n");
            return;
        }
    }
    if (!browse && !host && !join) {
        con_puts(session_help);
        return;
    }
    if (*p) { con_puts("INVALID ARGUMENT\r\n"); return; }
    bt_session_cancel_wait();
    bt_session_role(!host);
    if (host) {
        bt_st.r.rsv[1] = BT_SESSION_HOST_PENDING;
        bt_st_save();
    }
    bt_join_wait = join ? BT_JOIN_SELECTED : BT_JOIN_NONE;
    if (join && bt_offer == BT_OFFER_USED) bt_offer = BT_OFFER;
    bt_auto_done = 0;
    bt_usb_wake = 1;
    bt_st_poll();
    con_puts("OK\r\n");
}

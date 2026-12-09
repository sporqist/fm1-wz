/* SPDX-License-Identifier: GPL-3.0-only */
/* Compiled against the pinned AC79 SDK. All commands below address the
 * Classic emitter. BLE discovery, ATT and FM-Link have their own lifecycle. */
#include "headphone_radio.h"
#include "headphone_audio.h"
#include "btstack/avctp_user.h"
#include "btstack/bluetooth.h"
#include "btstack/btstack_error.h"
#include "event/bt_event.h"
#include <string.h>
#if WZ_WIFI_SESSION
#include "../wifi/wz_wifi.h"
#endif

extern void bredr_bulk_change(u8 receiver);
extern void __set_simple_pair_flag(bool enable);
extern uint32_t core_ms(void);
/* Pinned avctp_user.c, same channel mask as get_emitter_curr_channel_state(). */
extern u16 get_device_curr_channel_state(u8 *addr);
/* Pinned hci_vendor.c and avctp_user.c. Type 1 selects BR/EDR ACL and a
 * missing handle is zero. conn_info starts with the peer's six-byte address. */
struct conn_info;
extern int connection_handler_for_address(const u8 *addr, u8 type);
/* Pinned btctrler.a lmp.c: the controller's own record of a link to addr, or none. connection_handler_for_address
 * reports no handle for a record whose flags (word at +192) have bit 3 set and bit 0 clear: a link being detached
 * (lmp_tx_detch sets bit 3; byte +8 is the detach step, 3 when done). Its handle is the halfword at +228. */
extern void *lmp_conn_for_address(const u8 *addr);
enum { LMP_FLAGS = 192, LMP_DETACH_STEP = 8, LMP_HANDLE = 228 };
/* Pinned lmp.c, more of that record: the detach's reason (byte +3), the ACL-U packets handed to the host (list head
 * at +144) and the baseband link (pointer at +236). A detach ends only in lmp_detach_check(), which the controller runs
 * on its own task's messages (a link event, a host command for the handle), never on a timer of its own: past step 1
 * it frees the record once the link's receive queue is empty, every ACL-U packet the host was given came back freed
 * (unless the reason is 0x08), and the transmit queues drained or 400 ms passed. bredr_link.c link_connection: the
 * supervision timeout in slots at +100 (0: disarmed), the receive queue at +208, the transmit queues at +216, +224.
 * bredr_rx_bulk: flags at +2 (bit 3 freed, 5 handed to the host, 6-7 sink audio), its list entry at +16. */
enum { LMP_REASON = 3, LMP_RX_ACL_U = 144, LMP_LINK = 236 };
enum { LINK_SUPERVISION = 100, LINK_RX = 208, LINK_TX_C = 216, LINK_TX_U = 224 };
struct lmp_list { struct lmp_list *next, *prev; };
/* Pinned lmp_hci.c: what the host sends after each ACL packet. lmp_hci_cmd_to_conn_handler (command 0x0C35) hands the
 * next queued ACL-U packet to the host and runs lmp_detach_check(); the count is not read. */
extern void lmp_hci_host_num_of_completed_packets(u16 handle, u16 count);
/* Pinned btctrler_task.c: a link event to the controller task. Event 3 is bredr_link.c link_conn_super_timeout's
 * (lmp_event_handler: reason 0x08, detach step 3, then lmp_detach_check). From the core it is refused, not retried,
 * when the task's queue is full (nonzero return). */
extern int bredr_link_event(void *link, int argc, ...);
enum { LINK_EVENT_SUPERVISION_TIMEOUT = 3 };
/* Pinned lmp.c: signed radio reading, with -127 when there is no matching link. */
extern int8_t bredr_get_rssi_for_address(const u8 *addr);
extern void hci_disconnect_cmd(u16 handle, u8 reason);
extern u8 b_create_bt_new_conn(u8 *addr, u16 handle);
extern struct conn_info *get_bt_current_conn(u8 type);
extern int start_connection(struct conn_info *conn, u16 uuid);
extern int a2dp_send_cmd(u8 *addr, int cmd);
/* Pinned avctp.c emitter opid (distinct from the user command enum).
 * SetAbsoluteVolume reads its byte synchronously via the registered getter. */
extern int avctp_try_send(const u8 *addr, int opid, int param);
enum { AVCTP_SET_VOLUME = 116 };
enum { ACL_LINK_TYPE = 1, SOURCE_CHANNELS = A2DP_SRC_CH | A2DP_CH, A2DP_PROFILE_CONNECT = 50 };
/* Pinned remote_device_db.c, same targeted call as delete_last_device_from_vm(). */
extern void delete_link_key(u8 (*addr)[6], u8 database);
/* ble_port.c bt_vm_interface: slot n is the SDK's VM item CFG_REMOTE_DN_00 + n. */
extern int core_headphone_db(unsigned slot, void *data, unsigned len, int write);

enum { STARTING, IDLE, INQUIRY, CHOOSING, CONNECTING, OPENING, STREAMING, STOPPING, FAILED, UNAVAILABLE, PAIR_FOUND, PAIR_DRAINING };
enum { RECALL, SCAN, REPAIR };
/* Failures without an HCI status (phones.fail; HCI ones are event << 8 | status). */
enum { FAIL_REFUSED = 0xF001, FAIL_TIMEOUT, FAIL_NO_AUDIO, FAIL_CLOSED, FAIL_DROPPED, FAIL_STALE_ACL };
static struct {
    volatile uint8_t state; /* The audio ISR reads the selected headset's route. */
    uint8_t n, selected, target[6], attempts, last[6], remembered, scan;
    uint8_t reuse_acl, page_retried, restored_media, stopping_inquiry;
    uint16_t hci, retry_ms; /* Zero while the user's manual selection takes precedence. */
    /* The last failed attempt (event << 8 | status, or FAIL_*), failures since the last stream and since boot,
     * the target's last disconnect. no_key: the remembered headset has no usable key (PAIR AGAIN). */
    uint16_t fail, fail_total, disc;
    uint8_t fails, no_key, had_key, key_lost, check_key;
    uint8_t stale_acl; /* the SDK lists an ACL that answered no disconnect: page once instead of reusing it */
#if WZ_WIFI_SESSION
    hp_device_t devices[8];
    uint8_t queued, pairing;
    uint8_t no_restart, recovering;
    uint32_t starts;
    int8_t pending;
    uint32_t requested_at;
#else
    struct { uint8_t addr[6]; char label[16]; } devices[8];
#endif
    uint32_t since, packets;
    uint32_t duplicate_at;
    /* What the controller held for the target at the last "ACL already exists" since boot (dup_view; hp_diag). */
    uint16_t dup_link;
    /* A detach of the target's controller link that does not end (bound_detach): when it was first seen, ms into it
     * for the next step, the step (0 none, 1 seen, 2 re-checked, 3 forced); since boot: stalls ended by a re-check,
     * stalls forced, what the last forced one held (stall_view), the detach reason at the last 0x0b. */
    uint32_t detach_at, detach_next;
    uint8_t detach_step, kick_ends, forced, dup_reason;
    uint16_t stall;
    /* Page scan on (page_scan); the last 0x0b was the headset's own refusal (hold_ms); since boot: links the
     * remembered headset opened to us while the retry wanted it. */
    uint8_t connectable, refused, inbound;
    uint8_t automatic; /* the attempt in progress is the retry's, not the player's (session_busy) */
    uint32_t scan_from; /* page scan's full window starts: boot, the headset gone, the retry switched on (page_scan) */
} phones;

static int8_t remote_volume;
static int volume_current(void)
{
#if WZ_WIFI_SESSION
    if (phones.pending >= 0) return phones.pending;
#endif
    return remote_volume < 0 ? 0 : remote_volume;
}

/* SDK weak callback for EVENT_VOLUME_CHANGED (INTERIM and CHANGED; pinned
 * btstack.a avrcp.c avrcp_handle_event is its only caller). Only one Classic
 * peer. After each CHANGED the SDK re-registers the notification itself:
 * avrcp_handle_event sets pending command bit 13 and the avctp.c dispatcher
 * sends avrcp_register_notification(conn, 13) when more_avctp_cmd_support
 * is 1, which bt_profile_config.c sets for TCFG_BD_NUM 1. The response to
 * SetAbsoluteVolume is not reported, so a sink that answers a command
 * without a CHANGED notification never calls this: see the adoption in
 * headphone_radio_service. */
void emitter_rx_vol_change(u8 value)
{
    if (phones.state >= CONNECTING && phones.state <= STREAMING && value <= 127) {
        remote_volume = (int8_t)value;
#if WZ_WIFI_SESSION
        phones.pending = -1;
#endif
    }
}

int headphone_radio_volume(int direction)
{
    if (phones.state != STREAMING || !(get_device_curr_channel_state(phones.target) & AVCTP_CH))
        return -2;
    if (direction) {
        int next = volume_current() + (direction > 0 ? 4 : -4);
#if WZ_WIFI_SESSION
        int previous = phones.pending;
        phones.pending = next < 0 ? 0 : next > 127 ? 127 : next;
        if (avctp_try_send(phones.target, AVCTP_SET_VOLUME, 0))
            phones.pending = previous;
        else
            phones.requested_at = core_ms();
#else
        int previous = remote_volume;
        remote_volume = next < 0 ? 0 : next > 127 ? 127 : next;
        if (avctp_try_send(phones.target, AVCTP_SET_VOLUME, 0))
            remote_volume = previous;
#endif
    }
#if WZ_WIFI_SESSION
    /* The row shows a request in flight, so each K1 step is visible at once
     * and the next one builds on it (volume_current). */
    if (phones.pending >= 0) return phones.pending;
#endif
    return remote_volume;
}

unsigned headphone_radio_has_media(void)
{
    unsigned state = phones.state;
    return state == OPENING || state == STREAMING;
}

static void transition(unsigned state)
{
    if ((phones.state == OPENING || phones.state == STREAMING) && state != OPENING && state != STREAMING)
        phones.scan_from = core_ms();              /* the headset gone: page scan's full window again */
    phones.state = state;
    phones.since = core_ms();
}

/* The pinned SDK erases a peer's key on any failed authentication (hci_vendor.c 452-459, with
 * lib_btctrler_config.c config_delete_link_key = 1), on a page refused for authentication (656-657) and
 * on a disconnect for authentication failure (816-817). Without a key every later page needs the headset in
 * pairing mode, so retrying in the background cannot succeed. remote_device_db.c record: CRC-16/XMODEM of
 * bytes 2..31 at 0, the address at 10, the key at 16. Slots 0..9 and 10..19 are its two databases. */
static int key_stored(const uint8_t addr[6])
{
    uint8_t r[32];
    for (unsigned slot = 0; slot < 20u; slot++) {
        if (core_headphone_db(slot, r, sizeof r, 0) != (int)sizeof r || memcmp(r + 10, addr, 6))
            continue;
        unsigned crc = 0, key = 0;
        for (unsigned i = 2; i < sizeof r; i++) {
            crc ^= (unsigned)r[i] << 8;
            for (unsigned k = 0; k < 8u; k++)
                crc = crc & 0x8000u ? ((crc << 1) ^ 0x1021u) & 0xFFFFu : (crc << 1) & 0xFFFFu;
            if (i >= 16u)
                key |= r[i];
        }
        if (key && crc == (unsigned)(r[0] | r[1] << 8))
            return 1;
    }
    return 0;
}

static void attempt_failed(unsigned code)
{
    phones.fail = (uint16_t)code;
    phones.fail_total++;
    if (phones.fails < 255u)
        phones.fails++;
    phones.check_key = 1;
}

/* The controller's record of a link to addr, for the diagnostics: bit 8 it holds one, bits 0-7 its flags' low byte
 * (bit 3 detaching), bits 9-10 the detach step, bit 11 a handle. 0: no record at all. */
static uint16_t dup_view(const u8 *addr)
{
    const uint8_t *link = lmp_conn_for_address(addr);
    if (!link)
        return 0;
    unsigned handle = (unsigned)link[LMP_HANDLE] | (unsigned)link[LMP_HANDLE + 1] << 8;
    return (uint16_t)(link[LMP_FLAGS] | 1u << 8 | (link[LMP_DETACH_STEP] & 3u) << 9 | (handle != 0) << 11);
}

static int list_busy(const uint8_t *head)
{
    const struct lmp_list *h = (const struct lmp_list *)head;
    return h->next != h;
}

/* What keeps a detaching record from being freed, for the diagnostics: bits 0-7 the detach reason, 8-9 the detach
 * step, bit 10 supervision disarmed, 11 an ACL-U packet the host was given and never freed, 12 one not yet given,
 * 13 the link's receive queue holds packets, 14 its transmit queues do, 15 set. Read on the core between task runs
 * (ble_os.c: tasks switch only inside their own blocking calls), so only the radio interrupt moves the link queues. */
static uint16_t stall_view(const uint8_t *conn)
{
    unsigned v = conn[LMP_REASON] | (conn[LMP_DETACH_STEP] & 3u) << 8 | 1u << 15, n = 0;
    const struct lmp_list *head = (const struct lmp_list *)(conn + LMP_RX_ACL_U), *e;
    for (e = head->next; e != head && n < 32u; e = e->next, n++) {
        const uint8_t *bulk = (const uint8_t *)e - 16;
        if (!(bulk[2] & (8u | 0xC0u)))
            v |= bulk[2] & 32u ? 1u << 11 : 1u << 12;
    }
    const uint8_t *link;
    memcpy(&link, conn + LMP_LINK, sizeof link);
    if (link) {
        v |= (unsigned)!(link[LINK_SUPERVISION] | link[LINK_SUPERVISION + 1]) << 10 |
             (unsigned)list_busy(link + LINK_RX) << 13 |
             (unsigned)(list_busy(link + LINK_TX_C) || list_busy(link + LINK_TX_U)) << 14;
    }
    return (uint16_t)v;
}

/* A detach of the target's controller link that does not end. The controller moves a detach on only when its task
 * gets a message for it, and a message it cannot queue is dropped (bredr_link_event from an interrupt or the core).
 * A detach takes under a second here (200 ms, then at most 400 ms). From 1 s, once a second: what the host sends
 * after an ACL packet, for the link's handle, re-runs the check. From 3 s: the controller's own supervision timeout
 * for that link, which ends the detach whatever it waits for; the re-checks go on until the record is gone.
 * (Unit A, 2026-12-09, hpfix3: 7 refused pages after a reboot and no detach that lasted 1 s. The link at each 0x0b
 * was the new one, detached because the buds refused it with reason 0x0b: see hold_ms.) */
static void bound_detach(void)
{
    uint8_t *conn = lmp_conn_for_address(phones.target);
    uint32_t now = core_ms(), held = now - phones.detach_at;
    if (!conn || !(conn[LMP_FLAGS] & 8u)) {
        if (phones.detach_step == 2 && phones.kick_ends < 255u)
            phones.kick_ends++;
        phones.detach_step = 0;
        return;
    }
    if (!phones.detach_step) {
        phones.detach_step = 1;
        phones.detach_at = now;
        phones.detach_next = 1000;
        return;
    }
    if (held < phones.detach_next)
        return;
    phones.detach_next = held + 1000u;
    void *link;
    memcpy(&link, conn + LMP_LINK, sizeof link);
    if (phones.detach_step < 3 && held >= 3000u && link) {
        uint16_t view = stall_view(conn);
        if (bredr_link_event(link, 1, LINK_EVENT_SUPERVISION_TIMEOUT))
            return;                                /* its queue is full: again in a second */
        phones.stall = view;
        phones.detach_step = 3;
        if (phones.forced < 255u)
            phones.forced++;
        return;
    }
    if (phones.detach_step < 3)
        phones.detach_step = 2;
    lmp_hci_host_num_of_completed_packets((u16)(conn[LMP_HANDLE] | conn[LMP_HANDLE + 1] << 8), 0);
}

static int connect_peer(const uint8_t addr[6]);
enum { FAIL_DUPLICATE = HCI_EVENT_CONNECTION_COMPLETE << 8 | ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS };

/* The remembered headset, while the automatic retry wants it: its own ACL starts the stream (no page of ours). */
static int wanted_peer(const u8 *addr)
{
    unsigned state = phones.state;
    return addr && (state == IDLE || state == FAILED) && phones.retry_ms && phones.remembered && !phones.no_key &&
           !memcmp(addr, phones.last, 6);
}

/* Page scan (connectable; never discoverable: inquiry scan stays off) while the automatic retry wants the remembered
 * headset: idle or failed with the retry armed, or connecting to it. After a reboot (unit A, 2026-12-09, Pixel Buds
 * Pro: 13 failed attempts with hpfix2, 7 over 3 minutes with hpfix3) each of our pages was refused with reason
 * 0x0b, ACL already exists: the buds still count a link to us. Inference: they are paging us to restore it,
 * which cannot land while page scan is off (off since INIT_OK), and refuse ours meanwhile. With page scan on their
 * link arrives as an inbound ACL, adopted like any listed one (wanted_peer, or the 0x0b wait in the service).
 * Inbound ACLs from anyone else are disconnected. Off again while opening and streaming.
 * Bounded: on throughout SCAN_FULL_MS after boot, after the headset went (OPENING or STREAMING left) and after the
 * retry was switched on, then for SCAN_ON_MS of every SCAN_PERIOD_MS, so a headset left switched off for hours does
 * not keep it on (hpfix4 did). Off while a session pairing exchanges keys (busy 2: session_busy). */
enum { SCAN_FULL_MS = 120000, SCAN_PERIOD_MS = 60000, SCAN_ON_MS = 12000 };
static int scan_window(void)
{
    uint32_t t = core_ms() - phones.scan_from;
    return t < SCAN_FULL_MS || (t - SCAN_FULL_MS) % SCAN_PERIOD_MS < SCAN_ON_MS;
}
static void page_scan(int busy)
{
    unsigned state = phones.state;
    uint8_t want = phones.retry_ms && phones.remembered && !phones.no_key && busy < 2 && scan_window() &&
                   (state == IDLE || state == FAILED || (state == CONNECTING && !memcmp(phones.target, phones.last, 6)));
    if (want != phones.connectable &&
        !user_send_cmd_prepare(want ? USER_CTRL_WRITE_CONN_ENABLE : USER_CTRL_WRITE_CONN_DISABLE, 0, NULL))
        phones.connectable = want;
}

/* How long a 0x0b answer waits before the next page. 2 s while our controller still holds the link (it lists it, or
 * the page goes through once it is gone). 10 s when the headset itself refused (the reason at the 0x0b is 0x0b): a
 * page of ours keeps the radio off page scan for its duration and meets another refusal, so leave the headset two
 * of its 5 s page attempts (inference: the usual page timeout) to reach us. */
static uint32_t hold_ms(void) { return phones.refused ? 10000u : 2000u; }

static void disconnect_peer(const u8 *addr)
{
    int handle = addr ? connection_handler_for_address(addr, ACL_LINK_TYPE) : 0;
    if (handle)
        hci_disconnect_cmd((u16)handle, ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST);
}

static u8 inquiry_result(char *name, u8 len, u8 *addr, u32 dev_class, char rssi)
{
    (void)rssi;
    if (phones.state != INQUIRY || !addr)
        return 0;
    if (phones.scan == REPAIR) {
        if (!phones.n && !memcmp(phones.last, addr, 6)) {
            phones.n = 1;
            user_send_cmd_prepare(USER_CTRL_INQUIRY_CANCEL, 0, NULL);
        }
        /* Returning true also pages the peer in this SDK. Our explicit page
         * follows inquiry completion and removal of this peer's stale key. */
        return 0;
    }
    /* An advertised audio/video class or rendering service; also allow
     * devices that leave their class unspecified. */
    if (dev_class && ((dev_class >> 8) & 31u) != 4u && !(dev_class & (1u << 18)))
        return 0;
    unsigned i = 0;
    while (i < phones.n && memcmp(phones.devices[i].addr, addr, 6))
        i++;
    if (i == sizeof phones.devices / sizeof phones.devices[0])
        return 0;
    char *label = phones.devices[i].label;
    if (i == phones.n) {
#if WZ_WIFI_SESSION
        memset(label, 0, sizeof phones.devices[i].label);
#endif
        static const char hex[] = "0123456789ABCDEF";
        memcpy(phones.devices[i].addr, addr, 6);
        for (unsigned j = 0; j < 6; j++) {
            label[2*j] = hex[addr[5-j] >> 4];
            label[2*j+1] = hex[addr[5-j] & 15u];
        }
        label[12] = 0;
        phones.n++;
    }
    if (name && len) {
        unsigned j = 0;
        for (; j < len && j < sizeof phones.devices[i].label - 1 && name[j]; j++)
            label[j] = name[j] >= 32 && name[j] < 127 ? name[j] : '?';
        label[j] = 0;
    }
    return 0; /* Keep collecting; only the panel may pick a peer. */
}

void headphone_radio_init(void)
{
#if WZ_WIFI_SESSION
    phones.pending = remote_volume = -1;
#endif
    music_vol_change_handle_register(NULL, volume_current);
    __set_simple_pair_flag(1);
    __set_simple_pair_param(3, 0, 2);
    /* avctp_user.h declares a void callback. The pinned SDK stores this
     * pointer as a u8-returning callback and uses its result as "match". */
    inquiry_result_handle_register((void (*)(char *, u8, u8 *, u32, char))inquiry_result);
}

void headphone_radio_event(int from, unsigned event, const uint8_t addr[6], uint32_t value)
{
#if WZ_WIFI_SESSION
    /* No reliable pause opcode is provided by every sink. Treat even
     * ambiguous remote transport controls as a veto for automatic repair. */
    if (from == BT_EVENT_FROM_CON) {
        if (phones.state == STREAMING &&
            (event == BT_STATUS_AVRCP_INCOME_OPID || event == BT_STATUS_A2DP_MEDIA_STOP))
            phones.no_restart = 1;
        if (phones.state == OPENING && phones.recovering && event == BT_STATUS_AVRCP_INCOME_OPID) {
            phones.recovering = 0;
            transition(STREAMING);
            phones.since -= 3000u;
        }
    }
#endif
    if (from == BT_EVENT_FROM_CON && event == BT_STATUS_INIT_OK) {
        bredr_bulk_change(0);
        user_send_cmd_prepare(USER_CTRL_WRITE_SCAN_DISABLE, 0, NULL);
        user_send_cmd_prepare(USER_CTRL_WRITE_CONN_DISABLE, 0, NULL);
        phones.connectable = 0;                    /* page_scan turns it on for the remembered headset */
        phones.scan_from = core_ms();
        __set_emitter_enable_flag(1);
        phones.remembered = core_headphone_last(phones.last, 0);
        phones.no_key = phones.remembered && !key_stored(phones.last);
        transition(a2dp_source_init(NULL, 0, 1) < 0 ? UNAVAILABLE : IDLE);
        return;
    }
    if (from != BT_EVENT_FROM_HCI)
        return;
    if (event == HCI_EVENT_INQUIRY_COMPLETE && (phones.state == INQUIRY ||
            (phones.state == STOPPING && phones.stopping_inquiry))) {
        unsigned next = phones.state == STOPPING ? IDLE : CHOOSING;
        if (next == CHOOSING && phones.scan == REPAIR)
            next = phones.n ? PAIR_FOUND : FAILED;
        transition(next);
        return;
    }
    int match = addr && !memcmp(addr, phones.target, 6);
    int terminal = event == HCI_EVENT_DISCONNECTION_COMPLETE || event == BTSTACK_EVENT_HCI_CONNECTIONS_DELETE;
    int selected = match && phones.state >= CONNECTING && phones.state <= STREAMING;
    int stopping_peer = phones.state == STOPPING && !phones.stopping_inquiry && match;
    if ((selected || stopping_peer) &&
        (terminal || event == HCI_EVENT_CONNECTION_COMPLETE))
        phones.hci = (uint16_t)(event << 8 | (value & 255u));
    if (match && terminal)
        phones.disc = (uint16_t)(event << 8 | (value & 255u));
    if (event == HCI_EVENT_USER_CONFIRMATION_REQUEST || event == HCI_EVENT_PIN_CODE_REQUEST) {
        u8 accept = selected;
#if WZ_WIFI_SESSION
        phones.pairing = selected;
#endif
        user_send_cmd_prepare(USER_CTRL_PAIR, 1, &accept);
    } else if (event == HCI_EVENT_CONNECTION_COMPLETE && !value && !selected) {
        if (wanted_peer(addr)) {
            if (phones.inbound < 255u)
                phones.inbound++;
            connect_peer(addr);                    /* its ACL is listed now: reused, no page of ours */
        } else {
            disconnect_peer(addr);
        }
    } else if (selected && event == HCI_EVENT_CONNECTION_COMPLETE && !value) {
        /* Ours, or (waiting after a 0x0b, no page in flight) the headset's: the service adopts that once listed. */
        if (phones.state == CONNECTING && phones.reuse_acl && phones.inbound < 255u)
            phones.inbound++;
    } else if (selected && event == HCI_EVENT_CONNECTION_COMPLETE &&
               value == ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS) {
        /* btstack_main frees the user connection record on a failed page,
         * including this status, even if the controller still owns the ACL. */
        phones.reuse_acl = 1;
        phones.duplicate_at = core_ms();
        phones.dup_link = (uint16_t)(0x8000u | dup_view(phones.target));
        const uint8_t *link = lmp_conn_for_address(phones.target);
        phones.dup_reason = link ? link[LMP_REASON] : 0;
        phones.refused = phones.dup_reason == ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS;
    } else if ((selected || stopping_peer) && (terminal ||
                         (event == HCI_EVENT_CONNECTION_COMPLETE && value))) {
        a2dp_sbc_encoder_init(NULL);
        if (phones.state == CONNECTING || phones.state == OPENING)
            attempt_failed(event << 8 | (value & 255u));
        transition(phones.state == CONNECTING || phones.state == OPENING ? FAILED : IDLE);
    }
}

static void stop_link(void)
{
    unsigned state = phones.state;
    if (state == STARTING || state == STOPPING || state == UNAVAILABLE)
        return;
    if (state == OPENING || state == STREAMING) {
        __emitter_send_media_toggle(phones.target, 0);
        a2dp_sbc_encoder_init(NULL);
    }
    phones.stopping_inquiry = state == INQUIRY;
    if (state == INQUIRY)
        user_send_cmd_prepare(USER_CTRL_INQUIRY_CANCEL, 0, NULL);
    else if (state >= CONNECTING && state <= STREAMING) {
        if (state == CONNECTING && !connection_handler_for_address(phones.target, ACL_LINK_TYPE))
            user_send_cmd_prepare(USER_CTRL_PAGE_CANCEL, 0, NULL);
        disconnect_peer(phones.target);
    }
    transition(state == INQUIRY || state == PAIR_DRAINING || (state >= CONNECTING && state <= STREAMING) ? STOPPING : IDLE);
}

void headphone_radio_stop(void)
{
#if WZ_WIFI_SESSION
    phones.queued = 0;
#endif
    phones.retry_ms = 0;
    stop_link();
}

void headphone_radio_enable(void)
{
    phones.scan_from = core_ms();
    phones.retry_ms = 2000;
    phones.scan = RECALL;
    if (phones.state == IDLE || phones.state == FAILED)
        transition(phones.state);
}

static int connect_peer(const uint8_t addr[6])
{
#if WZ_WIFI_SESSION
    phones.no_restart = phones.recovering = 0;
    phones.pending = -1;
    phones.pairing = 0;
#endif
    remote_volume = -1;
    memcpy(phones.target, addr, 6);
    phones.hci = 0;
    phones.page_retried = phones.restored_media = 0;
    phones.reuse_acl = !phones.stale_acl && connection_handler_for_address(phones.target, ACL_LINK_TYPE) != 0;
    phones.stale_acl = phones.refused = phones.automatic = 0;
    phones.duplicate_at = core_ms();
    phones.had_key = (uint8_t)key_stored(phones.target);
    transition(CONNECTING);
    if (!phones.reuse_acl && user_send_cmd_prepare(USER_CTRL_START_CONNEC_VIA_ADDR, 6, phones.target)) {
        transition(FAILED);
        attempt_failed(FAIL_REFUSED);
    }
    return phones.state == CONNECTING;
}

static void wait_for_controls(void)
{
    phones.attempts = 0;
    transition(OPENING);
}

int headphone_radio_reconnect(void)
{
    if (phones.state == STREAMING) {
#if WZ_WIFI_SESSION
        phones.no_restart = 1;
        phones.recovering = 0;
#endif
        /* Suspend only media. Keep the ACL, headset volume and speaker guard. */
        __emitter_send_media_toggle(phones.target, 0);
        wait_for_controls();
        return 1;
    }
    if (!phones.remembered || (phones.state != IDLE && phones.state != FAILED))
        return 0;
    headphone_radio_enable();
    return connect_peer(phones.last);
}

unsigned headphone_radio_hci(void) { return phones.hci; }

void hp_diag(uint32_t w[HP_DIAG_N])
{
    unsigned state = phones.state;
    uint32_t elapsed = core_ms() - phones.since;
    int armed = (state == IDLE || state == FAILED) && phones.retry_ms && phones.remembered && !phones.no_key;
    w[0] = phones.fail | (uint32_t)phones.dup_link << 16;
    w[1] = phones.fails | (uint32_t)phones.forced << 8 | (uint32_t)phones.fail_total << 16;
    w[2] = phones.disc | (uint32_t)phones.stall << 16;
    w[3] = phones.remembered | (uint32_t)(phones.remembered && key_stored(phones.last)) << 1 |
           (uint32_t)phones.no_key << 2 | (uint32_t)phones.connectable << 3 |
           (uint32_t)(phones.inbound < 15u ? phones.inbound : 15u) << 4 |
           (uint32_t)phones.key_lost << 8 | (uint32_t)phones.dup_reason << 16 |
           (uint32_t)phones.kick_ends << 24;
    w[4] = phones.retry_ms;
    w[5] = !armed ? 0xFFFFFFFFu : elapsed >= phones.retry_ms ? 0 : phones.retry_ms - elapsed;
    w[6] = state | (uint32_t)phones.scan << 8;
#if WZ_WIFI_SESSION
    w[6] |= (uint32_t)phones.queued << 16 | (uint32_t)phones.pairing << 24;
#endif
    w[7] = elapsed;
}

int headphone_radio_rssi(void)
{
    unsigned state = phones.state;
    if (state < CONNECTING || state > STREAMING || !connection_handler_for_address(phones.target, ACL_LINK_TYPE))
        return HEADPHONE_RSSI_UNAVAILABLE;
    return bredr_get_rssi_for_address(phones.target);
}

static int begin_scan(void)
{
    u8 duration = 5; /* 1.28 s units */
    phones.retry_ms = 0;
    phones.hci = 0;
    phones.n = phones.selected = 0;
    transition(INQUIRY);
    if (user_send_cmd_prepare(USER_CTRL_SEARCH_DEVICE, 1, &duration))
        transition(FAILED);
    return phones.state == INQUIRY;
}

int headphone_radio_pair_last(void)
{
    if (!phones.remembered || (phones.state != IDLE && phones.state != FAILED))
        return 0;
    phones.scan = REPAIR;
    return begin_scan();
}

#if WZ_WIFI_SESSION
static int hp_valid(const uint8_t addr[6])
{
    static const uint8_t zero[6], ones[6] = {255, 255, 255, 255, 255, 255};
    return addr && memcmp(addr, zero, 6) && memcmp(addr, ones, 6);
}

unsigned hp_starts(void) { return phones.starts; }

const hp_device_t *hp_device(unsigned index)
{
    return phones.scan == SCAN && index < phones.n ? &phones.devices[index] : NULL;
}

unsigned hp_hint(void)
{
    if (phones.state != IDLE && phones.state != FAILED)
        return HP_HINT_NONE;
    if (phones.remembered && phones.no_key)
        return HP_HINT_PAIR;
    return phones.fail == (HCI_EVENT_CONNECTION_COMPLETE << 8 | ERROR_CODE_CONNECTION_REJECTED_DUE_TO_LIMITED_RESOURCES) ?
           HP_HINT_BUSY : HP_HINT_NONE;
}

hp_status_t hp_status(void)
{
    static const uint8_t phase[] = {HP_BOOT, HP_IDLE, HP_SEARCH, HP_RESULTS, HP_PAGE, HP_AUDIO,
        HP_SENDING, HP_CLOSING, HP_FAILED, HP_OFFLINE, HP_PAIRING, HP_PAIRING};
    hp_status_t s = {phase[phones.state], phones.scan == SCAN ? phones.n : 0, !!phones.retry_ms,
                     headphone_radio_volume(0), phones.pending, hp_audio_input()};
    if (s.phase == HP_PAGE && phones.pairing) s.phase = HP_PAIRING;
    if (s.phase == HP_AUDIO && !phones.attempts && remote_volume < 0) s.phase = HP_VOLUME;
    if (s.phase == HP_SENDING && core_ms() - phones.since >= 3000u) s.phase = HP_PAUSED;
    return s;
}

/* Only an explicit panel choice may interrupt another attempt. Wait for
 * the SDK to release inquiry or the previous ACL before issuing a page. */
int hp_request(unsigned action, unsigned index)
{
    const hp_device_t *d = hp_device(index);
    if (!action || action > HP_REPAIR || phones.state == UNAVAILABLE ||
        (action == HP_CHOOSE && (!d || !hp_valid(d->addr) ||
         (phones.state != INQUIRY && phones.state != CHOOSING && phones.state != FAILED &&
          phones.state != IDLE)))) return 0;
    headphone_radio_stop();
    phones.selected = (uint8_t)index;
    phones.queued = (uint8_t)action;
    return 1;
}

int hp_forget(const uint8_t addr[6])
{
    if (!hp_valid(addr) || !phones.remembered || memcmp(addr, phones.last, 6) ||
        (phones.state != IDLE && phones.state != FAILED) || phones.queued ||
        connection_handler_for_address(addr, ACL_LINK_TYPE))
        return 0;
    uint8_t db = get_remote_dev_info_index();
    if (db > 1 || !core_headphone_last(phones.last, -1)) return 0;
    phones.retry_ms = phones.remembered = 0;
    delete_link_key(&phones.last, db);
    memset(phones.last, 0, 6);
    return 1;
}
#endif

void headphone_radio_select(int direction, int press)
{
    if ((phones.state == IDLE || phones.state == FAILED) && phones.remembered && direction) {
        phones.retry_ms = 0;
        phones.scan = (phones.scan + (direction > 0 ? 1u : 2u)) % 3u;
    }
    if (phones.state == CHOOSING && direction) {
        unsigned options = phones.n + 1u; /* last entry starts a fresh search */
        phones.selected = (phones.selected + (direction > 0 ? 1u : options - 1)) % options;
    }
    if (!press)
        return;
    int recall = (phones.state == IDLE || phones.state == FAILED) && phones.remembered && !phones.scan;
    if (recall) {
        headphone_radio_reconnect();
    } else if (phones.state == CHOOSING && phones.selected < phones.n) {
        connect_peer(phones.devices[phones.selected].addr);
    } else if (phones.state == IDLE || phones.state == CHOOSING || phones.state == FAILED) {
        begin_scan();
    } else if (phones.state != STOPPING) {
        headphone_radio_stop();
    }
}

static int resume_profile(unsigned state, u16 handle)
{
    if (!b_create_bt_new_conn(phones.target, handle))
        return 0;
    unsigned channels = get_device_curr_channel_state(phones.target) & SOURCE_CHANNELS;
    if (channels == SOURCE_CHANNELS)
        return 1;
    if (state != CONNECTING) {
        /* A duplicate page erased the SDK's profile bits. The previously
         * opened stream may still be delivering packets on the same ACL. */
        phones.restored_media = 1;
        return 1;
    }
    if (channels & A2DP_SRC_CH)
        return a2dp_send_cmd(phones.target, A2DP_PROFILE_CONNECT) == 0;
    /* The normal outbound flow discovers Audio Sink via SDP and sets the
     * source role before creating AVDTP. Verify the SDK's chosen slot. */
    struct conn_info *conn = get_bt_current_conn(0);
    if (!conn || memcmp(conn, phones.target, 6))
        conn = get_bt_current_conn(1);
    return conn && !memcmp(conn, phones.target, 6) && !start_connection(conn, 0);
}

#if WZ_WIFI_SESSION
/* The Wi-Fi session shares the one 2.4 GHz radio with our pages, and a page to an absent headset holds it for about
 * 8 s (then a page timeout). Hardware, 2026-12-09, hpfix4, both remembered headsets switched off:
 * - pair test: a page overlapped the key exchange in 3 of 6 pairings, on the host or on the guest. The keys went
 *   through only as that page ended (after 4.0 s, after 7.7 s against the 8 s limit) or not at all (TIMED OUT on
 *   both). The 3 without a page, page scan on, took 0.3 to 0.6 s.
 * - 15-minute linked soak: on each unit the received frames fell from about 40/s to 3-6/s for one 5 s sample every
 *   40.0 s (the retry's 32 s plus the page), 97-99 % of all failed transmissions fell in those bursts (none between
 *   them, page scan on), and so did every one of the guest's 25 stops (a follower stops after 2 s without its host).
 * So while the session needs the air (wz_wifi_busy: pairing with a partner, linked, relinking) the automatic retry
 * holds its pages: one in flight is cancelled (stop_link; not counted as a failure, no key check) and none starts.
 * Page scan, which cost nothing measurable in the soak, keeps its windows in a linked session (page_scan; off only
 * while keys are exchanged), so a headset that reconnects by itself is adopted as before (wanted_peer); a CONNECT or
 * a new headset the player chose pages anyway. The held retry pages once the session is left or its partner stays
 * gone. */
static int session_busy(void)
{
    int busy = wz_wifi_busy();
    if (busy && phones.state == CONNECTING && phones.automatic && !phones.reuse_acl &&
        !connection_handler_for_address(phones.target, ACL_LINK_TYPE))
        stop_link();
    return busy;
}
#endif

void headphone_radio_service(void)
{
    bound_detach();
#if WZ_WIFI_SESSION
    int busy = session_busy();
#else
    enum { busy = 0 };
#endif
    page_scan(busy);
    unsigned state = phones.state;
#if WZ_WIFI_SESSION
    if (phones.pending >= 0 && core_ms() - phones.requested_at >= 1800u) {
        /* Unanswered: the sink accepted SetAbsoluteVolume without a CHANGED
         * notification (many do). Adopt the request; a later notification
         * still replaces it. Reverting showed the stale level and made the
         * next K1 step start from it again. */
        remote_volume = phones.pending;
        phones.pending = -1;
    }
    if (phones.queued && (state == IDLE || state == FAILED)) {
        unsigned op = phones.queued;
        phones.queued = 0;
        phones.retry_ms = 0;
        if (op == HP_SCAN) {
            phones.scan = SCAN;
            begin_scan();
        } else if (op == HP_CHOOSE) {
            const hp_device_t *d = hp_device(phones.selected);
            if (d) connect_peer(d->addr);
            else transition(FAILED);
        } else if (!phones.remembered || !hp_valid(phones.last)) {
            transition(FAILED);
        } else if (op == HP_CONNECT) {
            /* A deliberate connection resumes the automatic retry, as RECONNECT does: a failed
             * CONNECT on the HEADPHONES page left it off with the label still RETRY LAST. */
            phones.scan = RECALL;
            phones.retry_ms = 2000;
            connect_peer(phones.last);
        } else {
            headphone_radio_pair_last();
        }
        return;
    }
#endif
    if (phones.reuse_acl && state >= CONNECTING && state <= STREAMING) {
        int handle = connection_handler_for_address(phones.target, ACL_LINK_TYPE);
        if (handle) {
            phones.reuse_acl = 0;
            if (!resume_profile(state, (u16)handle)) {
                stop_link();
                return;
            }
        } else if (state == CONNECTING && !(busy && phones.automatic) && core_ms() - phones.duplicate_at >= hold_ms()) {
            /* "ACL already exists" with no link listed to adopt. After a reboot (2026-12-09, unit A, Pixel Buds Pro)
             * that held for 4 minutes: 13 attempts failed this way (one page again, then FAILED), each doubling the
             * wait to 32 s. Each page answers at once while the controller holds the link, so page again every 2 s
             * for the attempt's 20 s: the first one after the link is listed (adopted above) or gone (paged) wins.
             * Every 10 s instead when the headset refused (hold_ms): page scan is on meanwhile (page_scan). */
            phones.reuse_acl = 0;
            phones.page_retried = 1;
            if (user_send_cmd_prepare(USER_CTRL_START_CONNEC_VIA_ADDR, 6, phones.target)) {
                transition(FAILED);
                attempt_failed(FAIL_REFUSED);
            }
            return;
        }
    }
    /* A2DP_SRC_CH opens at AVDTP signalling connection. A2DP_CH is set by
     * the later media L2CAP open that emits BT_STATUS_CONN_A2DP_CH. Starting
     * before then leaves the SDK's source marked SENDING_START without a request. */
    unsigned ready = state >= CONNECTING && state <= STREAMING &&
                     (get_device_curr_channel_state(phones.target) & SOURCE_CHANNELS) == SOURCE_CHANNELS;
    if (ready)
        phones.restored_media = 0;
    else if (phones.restored_media && (state == OPENING || state == STREAMING))
        ready = connection_handler_for_address(phones.target, ACL_LINK_TYPE) != 0;
    if (phones.check_key && (state == IDLE || state == FAILED)) {
        /* After a failed attempt at the remembered headset: did the SDK erase its key, or did the
         * headset refuse authentication? Then stop retrying and ask for PAIR AGAIN. */
        unsigned status = phones.fail < 0xF000u ? phones.fail & 255u : 0;
        phones.check_key = 0;
        if (phones.remembered && !memcmp(phones.target, phones.last, 6)) {
            int key = key_stored(phones.last);
            if (!key && phones.had_key && phones.key_lost < 255u)
                phones.key_lost++;
            phones.no_key = !key || status == ERROR_CODE_AUTHENTICATION_FAILURE ||
                            status == ERROR_CODE_PIN_OR_KEY_MISSING || status == ERROR_CODE_PAIRING_NOT_ALLOWED;
        }
    }
    uint32_t elapsed = core_ms() - phones.since;
    if ((state == IDLE || state == FAILED) && phones.retry_ms && phones.remembered && !phones.no_key &&
        elapsed >= phones.retry_ms && !busy) {
        if (phones.fail == FAIL_DUPLICATE)
            phones.retry_ms = 2000u;  /* the headset is there, the link is not cleared yet: no backoff */
        else if (phones.retry_ms < 32000u)
            phones.retry_ms *= 2u;
        connect_peer(phones.last);
        phones.automatic = 1;
    } else if (state == PAIR_FOUND || state == PAIR_DRAINING) {
        int handle = connection_handler_for_address(phones.last, ACL_LINK_TYPE);
        if (!handle) {
            delete_link_key(&phones.last, get_remote_dev_info_index());
            connect_peer(phones.last);
        } else if (state == PAIR_FOUND) {
            /* A new bond requires a fresh ACL. Never erase the key beneath
             * an authenticated connection or start a second page to it. */
            memcpy(phones.target, phones.last, 6);
            transition(PAIR_DRAINING);
            hci_disconnect_cmd((u16)handle, ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST);
        } else if (elapsed >= 8000u) {
            transition(FAILED);
        }
    } else if (state == CONNECTING && ready) {
        wait_for_controls();
    } else if ((state == OPENING || state == STREAMING) && !ready) {
        if (state == OPENING)
            attempt_failed(FAIL_CLOSED);
        stop_link();
    } else if (state == OPENING && !phones.attempts) {
        /* AVRCP may arrive after AVDTP. Bound the wait for audio-only sinks. */
        if (elapsed < 700u || (remote_volume < 0 && elapsed < 1500u))
            return;
        phones.packets = headphone_audio_packets();
#if WZ_WIFI_SESSION
        phones.starts++;
#endif
        __emitter_send_media_toggle(phones.target, 1);
        phones.attempts = 1;
        transition(OPENING);
    } else if (state == OPENING || state == STREAMING) {
        unsigned packets = headphone_audio_packets();
        /* For our single peer, the SDK only pulls another payload after
         * L2CAP accepts the previous one. Encoder setup alone is insufficient. */
        if (packets >= 2 && packets != phones.packets) {
            if (state == OPENING) {
                memcpy(phones.last, phones.target, 6);
                phones.remembered = core_headphone_last(phones.last, 1);
#if WZ_WIFI_SESSION
                const hp_device_t *d = hp_device(phones.selected);
                if (d && !memcmp(d->addr, phones.last, 6)) core_headphone_name(d);
#endif
                phones.retry_ms = 2000;
                phones.scan = RECALL;
                phones.fails = phones.no_key = 0;
            }
            phones.packets = packets;
#if WZ_WIFI_SESSION
            phones.recovering = 0;
#endif
            transition(STREAMING);
#if WZ_WIFI_SESSION
        } else if (state == STREAMING && !phones.no_restart && elapsed >= 4000u &&
                   hp_audio_stuck()) {
            /* One media-only attempt per connection. Never escalate a
             * telemetry-triggered restart to a page, unpair or volume write. */
            headphone_radio_reconnect();
            phones.recovering = 1;
        } else if (state == OPENING && phones.recovering) {
            if (elapsed >= 8000u) {
                phones.recovering = 0;
                transition(STREAMING);
                phones.since -= 3000u; /* PAUSED, user can retry or stop */
            }
#endif
        } else if (state == OPENING && elapsed >= 2000u * phones.attempts &&
                   phones.attempts < 3 && !headphone_audio_active()) {
            /* Another toggle ignores a pending start. Requeue the targeted
             * SDK command that the first toggle issued. */
            user_emitter_cmd_prepare(USER_CTRL_A2DP_CMD_START, 6, phones.target);
#if WZ_WIFI_SESSION
            phones.starts++;
#endif
            phones.attempts++;
        } else if (state == OPENING && elapsed >= 8000u) {
            attempt_failed(FAIL_NO_AUDIO);
            stop_link();
        }
    } else if ((state == CONNECTING || state == INQUIRY) && elapsed > 20000u) {
        if (state == CONNECTING)
            attempt_failed(phones.page_retried ? FAIL_DUPLICATE : FAIL_TIMEOUT);
        if (state == CONNECTING && phones.reuse_acl) {
            phones.reuse_acl = 0;  /* the last page was answered 0x0b: none in flight, no link to drop */
            transition(FAILED);
        } else {
            stop_link();
        }
    } else if (state == STOPPING && elapsed > 8000u) {
        /* Our disconnect went unanswered yet the SDK still lists the link (buds put away without a
         * teardown): the next attempt pages instead of reusing it. A failed page frees the SDK's record. */
        phones.stale_acl = !phones.stopping_inquiry && connection_handler_for_address(phones.target, ACL_LINK_TYPE);
        if (phones.stale_acl)
            phones.fail = FAIL_STALE_ACL;
#if WZ_WIFI_SESSION
        if (phones.queued)
            phones.fail = FAIL_DROPPED;
        phones.queued = 0; /* a timed-out cancellation cannot safely start another page */
#endif
        transition(FAILED);
    }
}

const char *headphone_radio_label(void)
{
    if (phones.scan == REPAIR && (phones.state == IDLE || phones.state == FAILED))
        return "RE-PAIR LAST";
    switch (phones.state) {
    case STARTING: return "WAIT";
    case IDLE: return !phones.remembered || phones.scan ? "SCAN" : phones.no_key ? "PAIR AGAIN" : "RECONNECT";
    case FAILED:
        if (!phones.remembered || phones.scan) return "RETRY SCAN";
        if (phones.no_key) return "PAIR AGAIN";
        if (phones.fail == (HCI_EVENT_CONNECTION_COMPLETE << 8 | ERROR_CODE_CONNECTION_REJECTED_DUE_TO_LIMITED_RESOURCES))
            return "BUDS BUSY";
        return phones.retry_ms ? "AUTO RETRY" : "RETRY LAST";
    case UNAVAILABLE: return "UNAVAILABLE";
    case INQUIRY: case PAIR_FOUND: case PAIR_DRAINING: return "SCANNING";
    case CHOOSING: return phones.selected < phones.n ? phones.devices[phones.selected].label : "SCAN AGAIN";
#if WZ_WIFI_SESSION
    case CONNECTING: return phones.pairing ? "PAIRING" : "CONNECTING";
#else
    case CONNECTING: return "PAIRING";
#endif
    case OPENING: return "START AUDIO";
    case STREAMING: return core_ms() - phones.since >= 3000u ? "AUDIO PAUSED" : "STREAMING";
    case STOPPING: return "STOPPING";
    default: return "RETRY";
    }
}

/* SPDX-License-Identifier: GPL-3.0-only */
/* Use the actual SDK commands and event enums. Its 32-bit CPU header spells
 * uint64_t differently from LP64 libc; all radio fields here are <=32 bits. */
#include <stdint.h>
#include <stdarg.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define uint64_t jl_uint64_t
#include "../firmware/src/ble/headphone_radio.c"
#include "btstack/btstack_error.h"
#undef uint64_t

enum { PEER_A_HANDLE = 0x40, PEER_B_HANDLE = 0x41, TEST_A2DP_CONNECT_CMD = 50 };
static u8 a[6] = {1,2,3,4,5,6}, b[6] = {2,3,4,5,6,7};
static u32 now, channel_a, channel, media, ncmd, closes, packets, encoder, retries;
static u16 acl_a, acl_b, disconnected_handle;
static unsigned sdk_conn_b, pages, discoveries, media_connects, disconnects;
static int8_t rssi_b = -62;
static USER_CMD_TYPE last;
static u8 arg[6];
static u8 last_addr[6], have_last;
static unsigned cleared;
static int (*current_volume)(void);
static int sent_volume, sends, send_error;
void music_vol_change_handle_register(void (*changed)(int), int (*current)(void))
{
    assert(!changed && current);
    current_volume = current;
}
int avctp_try_send(const u8 *addr, int opid, int param)
{
    assert(!memcmp(addr, b, 6) && opid == 116 && !param);
    sent_volume = current_volume();
    sends++;
    return send_error;
}
u8 get_remote_dev_info_index(void) { return 1; }
void delete_link_key(u8 (*addr)[6], u8 database)
{
    assert(addr && !memcmp(*addr, last_addr, 6) && database == 1);
    cleared++;
}
int core_headphone_last(u8 addr[6], int save)
{
    if (save) { memcpy(last_addr, addr, 6); have_last = 1; }
    else if (have_last) memcpy(addr, last_addr, 6);
    return have_last;
}
/* The SDK's key database as ble_port.c serves it: the remembered headset's record in slot 3 (remote_device_db.c
 * layout: CRC-16/XMODEM of bytes 2..31 at 0, the address at 10, the key at 16), erased (all 0xFF) once the
 * SDK deleted it (key_missing). */
static unsigned key_missing;
int core_headphone_db(unsigned slot, void *data, unsigned len, int write)
{
    u8 *r = data;
    assert(slot < 21 && len == 32 && !write);
    memset(r, 0xFF, 32);
    if (slot != 3 || !have_last || key_missing)
        return 32;
    memset(r, 0x5A, 32);
    memcpy(r + 10, last_addr, 6);
    unsigned crc = 0;
    for (unsigned i = 2; i < 32; i++) {
        crc ^= (unsigned)r[i] << 8;
        for (unsigned k = 0; k < 8; k++)
            crc = crc & 0x8000u ? ((crc << 1) ^ 0x1021u) & 0xFFFFu : (crc << 1) & 0xFFFFu;
    }
    r[0] = (u8)crc;
    r[1] = (u8)(crc >> 8);
    return 32;
}
typedef u8 (*inquiry_cb)(char *, u8, u8 *, u32, char);
static inquiry_cb report;
uint32_t core_ms(void) { return now; }
void __set_simple_pair_flag(bool en) { assert(en); }
void __set_simple_pair_param(u8 io, u8 oob, u8 auth) { assert(io == 3 && !oob && auth == 2); }
void inquiry_result_handle_register(void (*cb)(char *, u8, u8 *, u32, char)) { report = (inquiry_cb)cb; }
void bredr_bulk_change(u8 receiver) { assert(!receiver); }
void __set_emitter_enable_flag(u8 en) { assert(en); }
int a2dp_source_init(void *buf, u16 len, int flag) { assert(!buf && !len && flag); return 0; }
int a2dp_sbc_encoder_init(void *cfg) { assert(!cfg); encoder = packets = 0; closes++; return 0; }
unsigned headphone_audio_packets(void) { return packets; }
unsigned headphone_audio_active(void) { return encoder; }
u16 get_device_curr_channel_state(u8 *addr)
{
    if (!memcmp(addr, a, 6))
        return (u16)channel_a;
    assert(!memcmp(addr, b, 6));
    return sdk_conn_b ? (u16)channel : 0;
}
int connection_handler_for_address(const u8 *addr, u8 type)
{
    assert(type == 1); /* SDK link type for BR/EDR ACL. */
    if (!memcmp(addr, a, 6))
        return acl_a;
    assert(!memcmp(addr, b, 6));
    return acl_b;
}
/* The controller's link record for b (btctrler lmp.c): reason at +3, detach step at +8, ACL-U list at +144, flags at
 * +192, handle at +228, link at +236; its link (bredr_link.c): supervision at +100, queues at +208, +216, +224. Only
 * the lists' next pointers are read, so the host's 8-byte pointers fit the same offsets. */
static _Alignas(16) u8 lmp_b[296], link_b[240], bulk_b[64];
static int lmp_b_present;
void *lmp_conn_for_address(const u8 *addr)
{
    return lmp_b_present && !memcmp(addr, b, 6) ? lmp_b : NULL;
}
static unsigned kicks, kick_frees, link_events, link_event_refusals;
static void *event_link;
static int event_id;
void lmp_hci_host_num_of_completed_packets(u16 handle, u16 count)
{
    assert(lmp_b_present && !count && handle == (lmp_b[228] | lmp_b[229] << 8));
    kicks++;
    if (kick_frees)
        lmp_b_present = 0;
}
int bredr_link_event(void *link, int argc, ...)
{
    va_list ap;
    va_start(ap, argc);
    assert(argc == 1);
    event_id = va_arg(ap, int);
    va_end(ap);
    if (link_event_refusals) {
        link_event_refusals--;
        return 21;                                 /* OS_Q_FULL */
    }
    event_link = link;
    link_events++;
    return 0;
}
static void self_list(u8 *head) { ((struct lmp_list *)head)->next = (struct lmp_list *)head; }
/* b's record detaching at step, for reason, its link listed (supervision armed, queues empty), no ACL-U packets. */
static void detaching_b(unsigned step, unsigned reason)
{
    u8 *link = link_b;
    memset(lmp_b, 0, sizeof lmp_b);
    memset(link_b, 0, sizeof link_b);
    lmp_b[3] = (u8)reason;
    lmp_b[8] = (u8)step;
    lmp_b[192] = 0x08;
    lmp_b[228] = 0x30;
    self_list(lmp_b + 144);
    memcpy(lmp_b + 236, &link, sizeof link);
    link_b[100] = 0x00;
    link_b[101] = 0x32;                            /* 12800 slots, the stack's 8 s */
    self_list(link_b + 208);
    self_list(link_b + 216);
    self_list(link_b + 224);
    lmp_b_present = 1;
}
int8_t bredr_get_rssi_for_address(const u8 *addr)
{
    assert(!memcmp(addr, b, 6) && acl_b);
    return rssi_b;
}
u8 b_create_bt_new_conn(u8 *addr, u16 handle)
{
    assert(!memcmp(addr, b, 6) && handle && handle == acl_b);
    sdk_conn_b = 1;
    return 1;
}
struct conn_info { u8 addr[6]; };
static struct conn_info sdk_slot_b;
struct conn_info *get_bt_current_conn(u8 kind)
{
    assert(kind <= 1);
    if (!sdk_conn_b || kind)
        return NULL;
    memcpy(sdk_slot_b.addr, b, sizeof sdk_slot_b.addr);
    return &sdk_slot_b;
}
int start_connection(struct conn_info *conn, u16 uuid)
{
    assert(conn == &sdk_slot_b && sdk_conn_b && acl_b && !uuid);
    discoveries++;
    return 0;
}
int a2dp_send_cmd(u8 *addr, int cmd)
{
    /* The SDK USER_CTRL_CONN_A2DP dispatches command 50 to its resolved peer. */
    assert(cmd == TEST_A2DP_CONNECT_CMD && !memcmp(addr, b, 6) && acl_b && sdk_conn_b);
    assert(channel == A2DP_SRC_CH);
    media_connects++;
    return 0;
}
void hci_disconnect_cmd(u16 handle, u8 reason)
{
    assert(handle && (handle == acl_a || handle == acl_b));
    assert(reason == ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST);
    disconnected_handle = handle;
    disconnects++;
}
u32 user_emitter_cmd_prepare(USER_CMD_TYPE cmd, u16 len, u8 *p)
{
    assert(cmd == USER_CTRL_A2DP_CMD_START && len == 6 && !memcmp(p, phones.target, 6));
    retries++;
    return 0;
}
void __emitter_send_media_toggle(u8 *addr, u8 play) { assert(!memcmp(addr, phones.target, 6)); media = play; }
/* Page scan (connectable) and inquiry scan (discoverable) as the controller has them; refuse_conn: the next
 * connectable write fails. Kept apart from the last command: page_scan writes on any service call. */
static int connectable, discoverable, refuse_conn;
static unsigned conn_writes;
u32 user_send_cmd_prepare(USER_CMD_TYPE cmd, u16 len, u8 *p)
{
    assert(len <= sizeof arg);
    if (cmd == USER_CTRL_WRITE_CONN_ENABLE || cmd == USER_CTRL_WRITE_CONN_DISABLE) {
        assert(!len);
        if (refuse_conn) {
            refuse_conn = 0;
            return 1;
        }
        conn_writes++;
        connectable = cmd == USER_CTRL_WRITE_CONN_ENABLE;
        return 0;
    }
    if (cmd == USER_CTRL_WRITE_SCAN_ENABLE || cmd == USER_CTRL_WRITE_SCAN_DISABLE)
        discoverable = cmd == USER_CTRL_WRITE_SCAN_ENABLE;
    if (len) memcpy(arg, p, len);
    if (cmd == USER_CTRL_START_CONNEC_VIA_ADDR)
        pages++;
    last = cmd;
    ncmd++;
    return 0;
}

static void wait_media(void)
{
    assert(!media && headphone_radio_has_media());
    now += 1499;
    headphone_radio_service();
    assert(!media);
    now++;
    headphone_radio_service();
    assert(media);
}

static void test_existing_acl(unsigned channels)
{
    unsigned sent = ncmd, sdp = discoveries, media_requests = media_connects;
    acl_b = PEER_B_HANDLE;
    sdk_conn_b = 1;
    channel = channels;
    assert(headphone_radio_reconnect());
    headphone_radio_service();
    if (!(channels & A2DP_CH)) {
        assert(!media && media_connects == media_requests + 1);
        assert(!strcmp(headphone_radio_label(), "PAIRING"));
        channel |= A2DP_CH;
        headphone_radio_service();
    } else {
        assert(media_connects == media_requests);
    }
    wait_media();
    assert(!strcmp(headphone_radio_label(), "START AUDIO") && media);
    assert(ncmd == sent && discoveries == sdp);

    acl_b = 0;
    sdk_conn_b = 0;
    channel = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b,
                          ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION);
    media = 0;
}

static void boot_radio(const u8 *saved, int enable);
static void expect_scheduled_page(const u8 *addr, u32 delay);
static void connect_b_media(void);
static void finish_media(void);

/* One 0x0b answer to a page, then the next page 2 s later. */
static void duplicate_then_page(unsigned *expected_pages)
{
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b,
                          ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    now += 1999;
    headphone_radio_service();
    assert(pages == *expected_pages && !strcmp(headphone_radio_label(), "PAIRING"));
    now++;
    headphone_radio_service();
    assert(pages == ++*expected_pages && last == USER_CTRL_START_CONNEC_VIA_ADDR && !memcmp(arg, b, 6));
}

/* "ACL already exists" with no link listed (2026-12-09, unit A: 13 attempts over 4 minutes after a reboot, each
 * one page again then FAILED, the wait doubling to 32 s): the attempt pages again every 2 s, adopts the link as soon
 * as it is listed, and a 0x0b failure retries after 2 s with no backoff. */
static void test_duplicate_without_acl(void)
{
    uint32_t w[HP_DIAG_N];
    assert(headphone_radio_reconnect());
    unsigned expected = pages, sent = discoveries;
    /* The controller still detaching the old link: flags bit 3, detach step 1, a handle. */
    memset(lmp_b, 0, sizeof lmp_b);
    lmp_b[192] = 0x08;
    lmp_b[8] = 1;
    lmp_b[228] = 0x30;
    lmp_b_present = 1;
    for (unsigned i = 0; i < 3; i++)
        duplicate_then_page(&expected);
    hp_diag(w);
    assert(w[0] >> 16 == (0x8000u | 0x100u | 0x08u | 1u << 9 | 0x800u));
    lmp_b_present = 0;
    /* The link is listed now: the next duplicate is adopted without another page. */
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b,
                          ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    hp_diag(w);
    assert(w[0] >> 16 == 0x8000u);                 /* no controller record at this one */
    acl_b = PEER_B_HANDLE;
    channel = A2DP_SRC_CH | A2DP_CH;
    headphone_radio_service();
    assert(pages == expected && sdk_conn_b && discoveries == sent);
    wait_media();
    assert(!strcmp(headphone_radio_label(), "START AUDIO") && media);
    acl_b = 0;
    sdk_conn_b = 0;
    channel = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b,
                          ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION);
    media = 0;

    /* Never listed: 0x0b until the attempt's 20 s are up, then a retry 2 s later, and again 2 s after the next. */
    headphone_radio_service();
    assert(headphone_radio_reconnect());
    expected = pages;
    u32 start = now;
    while (now - start < 20000u)
        duplicate_then_page(&expected);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b,
                          ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    now += 1;
    headphone_radio_service();
    assert(pages == expected);
    hp_diag(w);
    assert((w[0] & 0xFFFF) == (HCI_EVENT_CONNECTION_COMPLETE << 8 | ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS));
    for (unsigned round = 0; round < 2; round++) {
        assert(!strcmp(headphone_radio_label(), "AUTO RETRY"));
        expect_scheduled_page(b, 2000);
        hp_diag(w);
        assert(w[4] == 2000);
        expected = pages;
        start = now;
        while (now - start < 20000u)
            duplicate_then_page(&expected);
        headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b,
                              ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
        now += 1;
        headphone_radio_service();
    }
    headphone_radio_stop();
    assert(!strcmp(headphone_radio_label(), "RECONNECT"));
    expected = pages;
    now += 60000;
    headphone_radio_service();
    assert(pages == expected && !media);
}

/* The remembered headset connects to us while the retry waits (its own page, or a page of ours the stack reported
 * as failed): its ACL starts the stream instead of being disconnected. Another device's still is. */
static void test_inbound_adopt(void)
{
    boot_radio(b, 1);
    unsigned initial_pages = pages, stops = disconnects;
    now += 500;
    headphone_radio_service();
    acl_b = PEER_B_HANDLE;
    channel = A2DP_SRC_CH | A2DP_CH;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, 0);
    headphone_radio_service();
    assert(pages == initial_pages && disconnects == stops && sdk_conn_b);
    wait_media();
    assert(!strcmp(headphone_radio_label(), "START AUDIO") && media);
    acl_a = PEER_A_HANDLE;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, a, 0);
    assert(disconnects == stops + 1 && disconnected_handle == PEER_A_HANDLE);
    acl_a = acl_b = 0;
    sdk_conn_b = 0;
    channel = 0;
    media = 0;
}

/* A detach of b's controller link that does not end (suspected after a reboot, 2026-12-09, unit A: each page answered
 * 0x0b with the link at detach step 1; hpfix3 showed those detaches end). A detach that ends within a second is left
 * alone. One still there after 1 s gets the
 * host's after-a-packet command once a second (it re-runs the controller's check); one still there after 3 s gets the
 * controller's supervision timeout, retried while the controller's queue is full, then re-checks until it is gone. */
static void test_stuck_detach(void)
{
    uint32_t w[HP_DIAG_N];
    boot_radio(b, 1);
    expect_scheduled_page(b, 2000);
    unsigned k = kicks, e = link_events;

    detaching_b(1, ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST);   /* an ordinary detach */
    headphone_radio_service();
    now += 600;
    headphone_radio_service();
    lmp_b_present = 0;
    now += 600;
    headphone_radio_service();
    assert(kicks == k && link_events == e);

    detaching_b(1, ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST);   /* ended by the re-check */
    headphone_radio_service();
    now += 999;
    headphone_radio_service();
    assert(kicks == k);
    kick_frees = 1;
    now++;
    headphone_radio_service();
    assert(kicks == k + 1 && !lmp_b_present);
    kick_frees = 0;
    headphone_radio_service();
    hp_diag(w);
    assert(w[3] >> 24 == 1 && (w[1] >> 8 & 255) == 0 && w[2] >> 16 == 0 && link_events == e);

    /* The boot case: the page answers 0x0b while the controller detaches the link the buds refused (reason 0x0b) and
     * one ACL-U packet the host was given has not come back. Re-checks change nothing. */
    detaching_b(1, ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    struct lmp_list *head = (struct lmp_list *)(lmp_b + 144), *entry = (struct lmp_list *)(bulk_b + 16);
    memset(bulk_b, 0, sizeof bulk_b);
    bulk_b[2] = 0x20;                              /* handed to the host, not freed */
    head->next = entry;
    entry->next = head;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    hp_diag(w);
    assert(w[0] >> 16 == (0x8000u | 0x100u | 0x08u | 1u << 9 | 0x800u));
    assert((w[3] >> 16 & 255) == ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    unsigned pages_before = pages;
    headphone_radio_service();                     /* first seen */
    for (unsigned s = 1; s <= 2; s++) {
        now += 1000;
        headphone_radio_service();
        assert(kicks == k + 1 + s && link_events == e);
    }
    assert(pages == pages_before);                 /* the buds refused (reason 0x0b): no page for 10 s */
    link_event_refusals = 1;
    now += 1000;
    headphone_radio_service();                     /* 3 s: the supervision timeout, refused (queue full) */
    assert(link_events == e && kicks == k + 3);
    hp_diag(w);
    assert((w[1] >> 8 & 255) == 0);
    now += 999;
    headphone_radio_service();
    assert(link_events == e);
    now++;
    headphone_radio_service();                     /* 4 s: taken */
    assert(link_events == e + 1 && event_link == link_b && event_id == 3 && kicks == k + 3);
    hp_diag(w);
    assert((w[1] >> 8 & 255) == 1);
    assert(w[2] >> 16 == (0x8000u | ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS | 1u << 8 | 1u << 11));
    now += 1000;
    headphone_radio_service();                     /* still listed: re-checked, not forced again */
    assert(link_events == e + 1 && kicks == k + 4);
    lmp_b_present = 0;                             /* the controller freed it */
    headphone_radio_service();
    now += 3000;
    headphone_radio_service();
    assert(link_events == e + 1 && kicks == k + 4);
    hp_diag(w);
    assert(w[3] >> 24 == 1 && (w[1] >> 8 & 255) == 1);

    /* The buds' own page lands (page scan is on): their link is adopted, the stream starts. */
    assert(connectable && pages == pages_before);
    connect_b_media();
    assert(pages == pages_before && !connectable);
    hp_diag(w);
    assert((w[3] >> 4 & 15) == 1 && !(w[3] & 8));
    acl_b = sdk_conn_b = channel = media = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b, ERROR_CODE_CONNECTION_TIMEOUT);

    /* What the view reports: supervision disarmed, a packet never handed over, busy queues. */
    detaching_b(1, ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION);
    bulk_b[2] = 0x00;
    head->next = entry;
    entry->next = head;
    link_b[101] = 0;
    ((struct lmp_list *)(link_b + 208))->next = entry;
    ((struct lmp_list *)(link_b + 224))->next = entry;
    assert(stall_view(lmp_b) == (0x8000u | ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION | 1u << 8 | 1u << 10 |
                                 1u << 12 | 1u << 13 | 1u << 14));
    bulk_b[2] = 0x28;                              /* given and freed: waits for nothing */
    self_list(link_b + 208);
    self_list(link_b + 224);
    assert(stall_view(lmp_b) == (0x8000u | ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION | 1u << 8 | 1u << 10));
    lmp_b_present = 0;
    headphone_radio_stop();
}

/* Page scan while the retry wants the remembered headset (idle, failed, connecting to it), never inquiry scan; off
 * while opening, streaming, stopped, scanning, or with nothing remembered. After a 0x0b the buds gave themselves
 * (unit A, 2026-12-09, hpfix3: reason 0x0b at each of 7 refused pages) the attempt holds its next page for 10 s, so
 * their page reaches us, and adopts their link; a 0x0b of our controller's own still pages again after 2 s. */
static void test_page_scan(void)
{
    uint32_t w[HP_DIAG_N];
    boot_radio(NULL, 1);
    headphone_radio_service();
    assert(!connectable);
    boot_radio(b, 0);
    headphone_radio_service();
    assert(!connectable);
    boot_radio(b, 1);
    assert(!connectable);
    unsigned writes = conn_writes;
    refuse_conn = 1;
    headphone_radio_service();                     /* refused: tried again on the next call */
    assert(!connectable && conn_writes == writes);
    headphone_radio_service();
    assert(connectable && conn_writes == writes + 1 && !discoverable);
    headphone_radio_service();
    assert(conn_writes == writes + 1);
    hp_diag(w);
    assert(w[3] & 8);
    expect_scheduled_page(b, 2000);
    assert(connectable && !strcmp(headphone_radio_label(), "PAIRING"));

    /* Refused by the buds: no page for 10 s, page scan on throughout. */
    unsigned expected = pages;
    detaching_b(1, ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    headphone_radio_service();
    lmp_b_present = 0;                             /* the controller's detach of the refused link ends */
    for (unsigned t = 0; t < 9; t++) {
        now += 1000;
        headphone_radio_service();
        assert(pages == expected && connectable);
    }
    now += 999;
    headphone_radio_service();
    assert(pages == expected);
    now++;
    headphone_radio_service();
    assert(pages == ++expected && last == USER_CTRL_START_CONNEC_VIA_ADDR && !memcmp(arg, b, 6));

    /* A 0x0b of our controller's own (another reason): the next page after 2 s, as before. */
    detaching_b(1, ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    lmp_b_present = 0;
    now += 1999;
    headphone_radio_service();
    assert(pages == expected);
    now++;
    headphone_radio_service();
    assert(pages == ++expected);

    /* Refused again; 3 s later the buds' link arrives: adopted, no page, no disconnect, page scan off once open. */
    detaching_b(1, ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    lmp_b_present = 0;
    now += 3000;
    headphone_radio_service();
    unsigned stops = disconnects, before = phones.inbound;
    connect_b_media();
    assert(pages == expected && disconnects == stops && phones.inbound == before + 1 && !connectable);
    hp_diag(w);
    assert(!(w[3] & 8));

    /* The link drops: the retry wants the buds again, page scan with it; a deliberate stop ends both. */
    acl_b = sdk_conn_b = channel = media = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b, ERROR_CODE_CONNECTION_TIMEOUT);
    headphone_radio_service();
    assert(connectable && !strcmp(headphone_radio_label(), "RECONNECT"));
    headphone_radio_stop();
    headphone_radio_service();
    assert(!connectable && !discoverable);

    /* Waiting in the idle state: the buds' page lands there too. */
    headphone_radio_enable();
    headphone_radio_service();
    assert(connectable);
    acl_b = PEER_B_HANDLE;
    channel = A2DP_SRC_CH | A2DP_CH;
    expected = pages;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, 0);
    finish_media();
    assert(pages == expected && phones.inbound == before + 2 && !connectable);
    acl_b = sdk_conn_b = channel = media = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b, ERROR_CODE_CONNECTION_TIMEOUT);
    headphone_radio_stop();
    headphone_radio_service();
}

static void test_repair_with_existing_acl(int cancel)
{
    unsigned keys = cleared, initial_pages = pages, stops = disconnects;
    acl_b = PEER_B_HANDLE;
    sdk_conn_b = 1;
    assert(headphone_radio_pair_last());
    assert(!report("Buds", 4, b, 0x0400, -30) && last == USER_CTRL_INQUIRY_CANCEL);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, NULL, 0);
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "SCANNING"));
    assert(disconnects == stops + 1 && disconnected_handle == PEER_B_HANDLE);
    assert(cleared == keys && pages == initial_pages);
    if (cancel) {
        headphone_radio_stop();
        assert(!strcmp(headphone_radio_label(), "STOPPING"));
    }

    acl_b = 0;
    sdk_conn_b = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b,
                          ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST);
    headphone_radio_event(BT_EVENT_FROM_HCI, BTSTACK_EVENT_HCI_CONNECTIONS_DELETE, b,
                          ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST);
    headphone_radio_service();
    assert(disconnects == stops + 1);
    if (cancel) {
        assert(!strcmp(headphone_radio_label(), "RE-PAIR LAST"));
        assert(cleared == keys && pages == initial_pages);
    } else {
        assert(cleared == keys + 1 && pages == initial_pages + 1 && !memcmp(arg, b, 6));
        assert(!strcmp(headphone_radio_label(), "PAIRING"));
        headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_PAGE_TIMEOUT);
    }
}

static void boot_radio(const u8 *saved, int enable)
{
    memset(&phones, 0, sizeof phones);
    have_last = saved != NULL;
    if (saved)
        memcpy(last_addr, saved, 6);
    headphone_radio_init();
    headphone_radio_enable();
    if (!enable)
        headphone_radio_stop();
    headphone_radio_event(BT_EVENT_FROM_CON, BT_STATUS_INIT_OK, NULL, 0);
}

static void expect_scheduled_page(const u8 *addr, u32 delay)
{
    unsigned initial_pages = pages;
    now += delay - 1;
    headphone_radio_service();
    assert(pages == initial_pages);
    now++;
    headphone_radio_service();
    assert(pages == initial_pages + 1 && last == USER_CTRL_START_CONNEC_VIA_ADDR && !memcmp(arg, addr, 6));
    headphone_radio_service();
    assert(pages == initial_pages + 1 && !headphone_radio_reconnect());
}

static void finish_media(void)
{
    headphone_radio_service();
    wait_media();
    assert(media && !strcmp(headphone_radio_label(), "START AUDIO"));
    encoder = 1;
    packets = 2;
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "STREAMING"));
}

static void connect_b_media(void)
{
    acl_b = PEER_B_HANDLE;
    sdk_conn_b = 1;
    channel = A2DP_SRC_CH | A2DP_CH;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, 0);
    finish_media();
}

static void test_autoreconnect(void)
{
    unsigned initial_pages = pages, keys = cleared;
    boot_radio(NULL, 1);
    now += 40000;
    headphone_radio_service();
    assert(pages == initial_pages && !strcmp(headphone_radio_label(), "SCAN"));
    boot_radio(b, 0);
    now += 40000;
    headphone_radio_service();
    assert(pages == initial_pages && !memcmp(last_addr, b, 6));

    boot_radio(b, 1);
    expect_scheduled_page(b, 2000);
    connect_b_media();
    acl_b = sdk_conn_b = channel = media = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b, ERROR_CODE_CONNECTION_TIMEOUT);
    expect_scheduled_page(b, 2000);
    unsigned pending_page = pages;
    now += 20001;
    headphone_radio_service();
    assert(pages == pending_page && last == USER_CTRL_PAGE_CANCEL);
    assert(!strcmp(headphone_radio_label(), "STOPPING"));
    now += 7999;
    headphone_radio_service();
    assert(pages == pending_page && !headphone_radio_reconnect());
    unsigned delays[] = {4000, 8000, 16000, 32000, 32000};
    for (unsigned i = 0; i < sizeof delays / sizeof delays[0]; i++) {
        headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_PAGE_TIMEOUT);
        expect_scheduled_page(b, delays[i]);
    }

    connect_b_media();
    acl_b = sdk_conn_b = channel = media = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b, ERROR_CODE_CONNECTION_TIMEOUT);
    expect_scheduled_page(b, 2000);

    connect_b_media();
    headphone_radio_stop();
    acl_b = sdk_conn_b = channel = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b,
                          ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST);
    initial_pages = pages;
    now += 60000;
    headphone_radio_service();
    assert(pages == initial_pages && cleared == keys && !media && !memcmp(last_addr, b, 6));
}

/* Buds back from the case: the page reaches them, authentication fails and the SDK erases the key
 * (hci_vendor.c 452-459). Without a key no background page can succeed: PAIR AGAIN, no more retries,
 * a deliberate RECONNECT still pages (it pairs if the buds are in pairing mode). */
static void test_key_erased(void)
{
    uint32_t w[HP_DIAG_N];
    boot_radio(b, 1);
    hp_diag(w);
    assert(w[3] == 3 && w[4] == 2000 && w[5] == 2000);
    expect_scheduled_page(b, 2000);
    acl_b = PEER_B_HANDLE;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, 0);
    key_missing = 1;
    acl_b = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b,
                          ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST);
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "PAIR AGAIN") && connectable);
    headphone_radio_service();                     /* no key: page scan off on the next call */
    assert(!connectable);
    hp_diag(w);
    assert(w[0] == (HCI_EVENT_DISCONNECTION_COMPLETE << 8 | ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST));
    assert(w[1] == (1u | 1u << 16) && w[2] == w[0] && w[3] == (1u | 4u | 1u << 8) && w[5] == 0xFFFFFFFFu);
    unsigned initial_pages = pages;
    now += 120000;
    headphone_radio_service();
    assert(pages == initial_pages && !strcmp(headphone_radio_label(), "PAIR AGAIN"));
    /* After a reboot without the key it says so at once and does not page by itself. */
    boot_radio(b, 1);
    now += 60000;
    headphone_radio_service();
    assert(pages == initial_pages && !strcmp(headphone_radio_label(), "PAIR AGAIN"));
    assert(headphone_radio_reconnect() && pages == initial_pages + 1);
    key_missing = 0;                      /* paired again in pairing mode: a new key */
    connect_b_media();
    hp_diag(w);
    assert(w[3] == 3 && (w[1] & 0xFFFF) == 0 && w[4] == 2000);
    acl_b = sdk_conn_b = channel = media = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b, ERROR_CODE_CONNECTION_TIMEOUT);
    assert(!strcmp(headphone_radio_label(), "RECONNECT"));
    hp_diag(w);
    assert(w[2] == (HCI_EVENT_DISCONNECTION_COMPLETE << 8 | ERROR_CODE_CONNECTION_TIMEOUT));
    /* Refused for limited resources (multipoint buds holding two links): it says so and keeps retrying. */
    expect_scheduled_page(b, 2000);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b,
                          ERROR_CODE_CONNECTION_REJECTED_DUE_TO_LIMITED_RESOURCES);
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "BUDS BUSY"));
    expect_scheduled_page(b, 4000);
    /* An authentication refusal with the key still stored also asks for PAIR AGAIN. */
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_AUTHENTICATION_FAILURE);
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "PAIR AGAIN"));
    headphone_radio_service();                     /* page scan off */
    hp_diag(w);
    assert(w[3] == (1u | 2u | 4u) && w[5] == 0xFFFFFFFFu);
    headphone_radio_stop();

    /* Buds put away without a teardown: the SDK still lists the ACL, the profiles never return and our
     * disconnect is not answered. The next attempt pages instead of reusing the dead link. */
    boot_radio(b, 1);
    acl_b = PEER_B_HANDLE;
    sdk_conn_b = 1;
    channel = A2DP_SRC_CH;
    now += 2000;
    initial_pages = pages;
    headphone_radio_service();                 /* reuses the listed ACL: no page */
    assert(pages == initial_pages && !strcmp(headphone_radio_label(), "PAIRING"));
    channel = 0;
    sdk_conn_b = 0;
    now += 20001;
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "STOPPING") && disconnected_handle == PEER_B_HANDLE);
    now += 8001;
    headphone_radio_service();
    hp_diag(w);
    assert(w[0] == 0xF006 && !strcmp(headphone_radio_label(), "AUTO RETRY"));
    now += 4000;
    headphone_radio_service();
    assert(pages == initial_pages + 1 && !memcmp(arg, b, 6));
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, ERROR_CODE_PAGE_TIMEOUT);
    acl_b = sdk_conn_b = channel = 0;
    headphone_radio_stop();
}

static void test_explicit_headset_selection(void)
{
    unsigned initial_pages = pages, keys = cleared;
    boot_radio(b, 1);
    now += 1999;
    headphone_radio_select(1, 0);
    now++;
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "SCAN") && pages == initial_pages);
    for (unsigned attempt = 0; attempt < 2; attempt++) {
        headphone_radio_select(0, 1);
        assert(last == USER_CTRL_SEARCH_DEVICE);
        report("Phones A", 8, a, 0x0400, -30);
        report("Old Phones", 10, b, 0x0400, -30);
        headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, NULL, 0);
        assert(!strcmp(headphone_radio_label(), "Phones A"));
        headphone_radio_select(0, 1);
        assert(pages == initial_pages + attempt + 1 && !memcmp(arg, a, 6));
        assert(!memcmp(last_addr, b, 6));
        if (!attempt) {
            headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, a, ERROR_CODE_PAGE_TIMEOUT);
            now += 40000;
            headphone_radio_service();
            assert(pages == initial_pages + 1 && !memcmp(last_addr, b, 6));
        }
    }
    acl_a = PEER_A_HANDLE;
    channel_a = A2DP_SRC_CH | A2DP_CH;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, a, 0);
    finish_media();
    assert(!memcmp(last_addr, a, 6) && cleared == keys);
    acl_a = channel_a = media = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, a, ERROR_CODE_CONNECTION_TIMEOUT);
    expect_scheduled_page(a, 2000);
}

int main(void)
{
    headphone_radio_init();
    assert(report && !ncmd);
    headphone_radio_event(BT_EVENT_FROM_CON, BT_STATUS_INIT_OK, NULL, 0);
    assert(!strcmp(headphone_radio_label(), "SCAN"));
    assert(headphone_radio_rssi() == HEADPHONE_RSSI_UNAVAILABLE);
    assert(!headphone_radio_reconnect() && last == USER_CTRL_WRITE_SCAN_DISABLE && !connectable && conn_writes == 1);
    assert(!headphone_radio_pair_last() && !headphone_radio_hci());
    headphone_radio_select(0, 1);
    assert(last == USER_CTRL_SEARCH_DEVICE);
    report("Computer", 8, a, 0x0100, -30);
    assert(!phones.n);
    report(NULL, 0, a, 0x0400, -65);
    report("Phones A", 8, a, 0x0400, -60);
    assert(report("Phones B", 8, b, 0, -40) == 0);
    assert(phones.n == 2 && last == USER_CTRL_SEARCH_DEVICE);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, NULL, 0);
    assert(!strcmp(headphone_radio_label(), "Phones A"));
    headphone_radio_select(1, 0);
    assert(!strcmp(headphone_radio_label(), "Phones B"));
    headphone_radio_select(0, 1);
    assert(last == USER_CTRL_START_CONNEC_VIA_ADDR && !memcmp(arg, b, 6));
    acl_a = PEER_A_HANDLE;
    assert(headphone_radio_rssi() == HEADPHONE_RSSI_UNAVAILABLE);
    acl_a = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_USER_CONFIRMATION_REQUEST, a, 0);
    assert(last == USER_CTRL_PAIR && !arg[0]);
    /* A page can lose the race to an incoming ACL from the selected peer.
     * The SDK reports 0x0b for the redundant page while the ACL stays live. */
    acl_b = PEER_B_HANDLE;
    assert(headphone_radio_rssi() == -62);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_USER_CONFIRMATION_REQUEST, b, 0);
    assert(arg[0]);
    unsigned commands = ncmd;
    unsigned closed = closes;
    /* The SDK clears its address record before forwarding a failed page. */
    sdk_conn_b = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b,
                          ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    headphone_radio_service();
    assert(headphone_radio_hci() == (HCI_EVENT_CONNECTION_COMPLETE << 8 |
                                     ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS));
    assert(!strcmp(headphone_radio_label(), "PAIRING") && !media);
    assert(sdk_conn_b && discoveries == 1 && !media_connects && closes == closed && ncmd == commands);
    assert(!disconnects);
    channel = A2DP_SRC_CH;
    headphone_radio_service();
    assert(!media && discoveries == 1 && !strcmp(headphone_radio_label(), "PAIRING"));
    channel |= A2DP_CH;
    headphone_radio_service();
    wait_media();
    assert(media && !strcmp(headphone_radio_label(), "START AUDIO"));
    assert(!headphone_radio_reconnect());
    now += 2000;
    headphone_radio_service();
    assert(retries == 1);
    encoder = 1;
    now += 2100;
    packets = 1;
    headphone_radio_service();
    assert(retries == 1 && !strcmp(headphone_radio_label(), "START AUDIO"));
    packets++;
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "STREAMING"));
    assert(headphone_radio_volume(1) == -2 && !sends);
    channel |= AVCTP_CH;
    assert(headphone_radio_volume(0) == -1 && !sends);
    assert(headphone_radio_volume(1) == 4 && sent_volume == 4 && sends == 1);
    emitter_rx_vol_change(126);
    assert(headphone_radio_volume(0) == 126 && sends == 1);
    assert(headphone_radio_volume(1) == 127 && sent_volume == 127);
    emitter_rx_vol_change(2);
    assert(headphone_radio_volume(-1) == 0 && sent_volume == 0);
    send_error = -1000;
    assert(headphone_radio_volume(1) == 0);
    send_error = 0;
    unsigned old_sends = sends;
    emitter_rx_vol_change(51);
    assert(headphone_radio_reconnect());
    assert(!media && headphone_radio_has_media() && !headphone_radio_reconnect());
    now += 699;
    headphone_radio_service();
    assert(!media);
    now++;
    headphone_radio_service();
    headphone_radio_service();
    assert(media && !strcmp(headphone_radio_label(), "START AUDIO"));
    packets++;
    headphone_radio_service();
    assert(headphone_radio_volume(0) == 51 && sends == old_sends && !disconnects);
    channel &= ~AVCTP_CH;
    /* A late duplicate clears the address record's channel mask even though
     * the live ACL and SDK media queue can still deliver packets. */
    sdk_conn_b = 0;
    channel = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b,
                          ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS);
    packets++;
    headphone_radio_service();
    assert(sdk_conn_b && !strcmp(headphone_radio_label(), "STREAMING") && closes == closed && media);
    assert(discoveries == 1 && !media_connects);
    acl_a = PEER_A_HANDLE;
    assert(headphone_radio_rssi() == -62);
    rssi_b = HEADPHONE_RSSI_UNAVAILABLE;
    assert(headphone_radio_rssi() == HEADPHONE_RSSI_UNAVAILABLE);
    rssi_b = -62;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, a, 0);
    assert(disconnects == 1 && disconnected_handle == PEER_A_HANDLE && ncmd == commands);
    acl_a = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, a,
                          ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST);
    assert(!strcmp(headphone_radio_label(), "STREAMING") && media && closes == closed);
    headphone_radio_select(0, 1);
    assert(!media && closes == closed + 1 && disconnects == 2 && disconnected_handle == PEER_B_HANDLE);
    assert(headphone_radio_rssi() == HEADPHONE_RSSI_UNAVAILABLE);
    acl_b = 0;
    sdk_conn_b = 0;
    channel = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b, 0);
    assert(!strcmp(headphone_radio_label(), "RECONNECT"));
    assert(headphone_radio_reconnect());
    assert(last == USER_CTRL_START_CONNEC_VIA_ADDR && !memcmp(arg, b, 6));
    acl_b = PEER_B_HANDLE;
    sdk_conn_b = 1;
    channel = A2DP_SRC_CH | A2DP_CH;
    headphone_radio_service();
    wait_media();
    for (unsigned i = 0; i < 4; i++) {
        now += 2000;
        headphone_radio_service();
    }
    assert(retries == 3 && !media && disconnects == 3 && disconnected_handle == PEER_B_HANDLE);
    assert(!strcmp(headphone_radio_label(), "STOPPING") && !headphone_radio_reconnect());
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, NULL, 0);
    assert(!strcmp(headphone_radio_label(), "STOPPING"));
    acl_b = 0;
    sdk_conn_b = 0;
    channel = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b, 0);
    assert(headphone_radio_reconnect());
    acl_b = PEER_B_HANDLE;
    sdk_conn_b = 1;
    channel = A2DP_SRC_CH | A2DP_CH;
    headphone_radio_service();
    wait_media();
    encoder = 1;
    packets = 2;
    headphone_radio_service();
    now += 2500;
    packets++;
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "STREAMING"));
    now += 3001;
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "AUDIO PAUSED") && media && encoder && disconnects == 3);
    now += 10000;
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "AUDIO PAUSED") && media && encoder && disconnects == 3);
    assert(headphone_radio_has_media());
    packets++;
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "STREAMING") && media && disconnects == 3);
    assert(retries == 3);
    acl_b = 0;
    sdk_conn_b = 0;
    channel = 0;
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b,
                          ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION);
    assert(headphone_radio_hci() == (HCI_EVENT_DISCONNECTION_COMPLETE << 8 |
                                     ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION));
    assert(!headphone_radio_has_media());
    media = 0; /* The SDK ends transport when the remote closes the ACL. */
    assert(headphone_radio_reconnect());
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, 4);
    assert(headphone_radio_hci() == (HCI_EVENT_CONNECTION_COMPLETE << 8 | 4));
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, a, 19);
    assert(headphone_radio_hci() == (HCI_EVENT_CONNECTION_COMPLETE << 8 | 4));
    headphone_radio_select(1, 0);
    assert(!strcmp(headphone_radio_label(), "RETRY SCAN"));
    headphone_radio_select(0, 1);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, NULL, 0);
    assert(!strcmp(headphone_radio_label(), "SCAN AGAIN"));
    headphone_radio_select(0, 1);
    now += 21000;
    headphone_radio_service();
    assert(last == USER_CTRL_INQUIRY_CANCEL);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, NULL, 0);
    assert(!strcmp(headphone_radio_label(), "SCAN"));
    headphone_radio_select(1, 1); /* SCAN -> RE-PAIR LAST */
    assert(last == USER_CTRL_SEARCH_DEVICE && !headphone_radio_hci());
    commands = ncmd;
    assert(!report("Other", 5, a, 0x0400, -30) && commands == ncmd);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, NULL, 0);
    headphone_radio_service();
    assert(!strcmp(headphone_radio_label(), "RE-PAIR LAST") && !cleared);
    assert(headphone_radio_pair_last());
    report("Buds", 4, b, 0x0400, -30);
    headphone_radio_stop(); /* cancelling an inquiry also preserves the key */
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, NULL, 0);
    assert(!cleared && headphone_radio_pair_last());
    commands = ncmd;
    assert(!report("Other", 5, a, 0x0400, -30) && commands == ncmd);
    assert(!report(NULL, 0, b, 0, -60) && ncmd == commands + 1 && last == USER_CTRL_INQUIRY_CANCEL);
    assert(!report("Buds", 4, b, 0x0400, -30) && ncmd == commands + 1);
    headphone_radio_service();
    assert(!cleared && ncmd == commands + 1);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, NULL, 0);
    headphone_radio_service();
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, NULL, 0);
    headphone_radio_service();
    assert(ncmd == commands + 2);
    assert(cleared == 1 && last == USER_CTRL_START_CONNEC_VIA_ADDR && !memcmp(b, arg, 6));
    assert(!headphone_radio_pair_last());
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, b, 0);
    assert(headphone_radio_hci() == HCI_EVENT_CONNECTION_COMPLETE << 8);
    headphone_radio_event(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, b, 19);
    assert(headphone_radio_hci() == (HCI_EVENT_DISCONNECTION_COMPLETE << 8 | 19));
    test_repair_with_existing_acl(1);
    test_repair_with_existing_acl(0);
    test_existing_acl(A2DP_SRC_CH);
    test_existing_acl(A2DP_SRC_CH | A2DP_CH);
    test_duplicate_without_acl();
    test_autoreconnect();
    test_key_erased();
    test_explicit_headset_selection();
    test_inbound_adopt();
    test_stuck_detach();
    test_page_scan();
    puts("Headphone pairing, ACL recovery, media pause and automatic reconnect passed");
    return 0;
}

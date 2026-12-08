/* SPDX-License-Identifier: GPL-3.0-only
 * One WPA2 peer. Panel pairing supplies a per-session credential.
 * The AP and station handshake records have mutually exclusive lifetimes.
 */
#include "wz_wifi.h"
#ifdef WZ_WIFI_TEST
#include "fake_mac.h"
uint32_t core_ms(void);
uint32_t fm1_ticks(void);
void core_ble_mac(uint8_t mac[6]);
void core_fml_rx(const uint8_t *, uint32_t, uint32_t);
#else
#include "ble/ble_core.h"
#include "fm1_wifi.h"
#include "fm1_random.h"
#endif
int core_wifi_code(uint8_t out[8]);
void core_wifi_paired(void);
#include "fm1_wifi_wlc.h"
#include "wifi_crypto.c"
#include "wifi_sta.c"
#include "wifi_ap.c"
#include "wifi_ip.c"

enum { OFF, JOIN, HOST };
enum { CHANNEL = 6, PORT = 41726, PLAIN = 8, KEYED = 1 };
#define HOST_IP 0xc0a80401u
#define JOIN_IP 0xc0a80402u
static uint8_t current_code[8], ssid[32] = "WZ2-", ssid_len;
static union {
    struct wifi_ap ap;
    struct wifi_sta sta;
} handshake;
static struct wifi_ip net;
static uint8_t mac[6], peer[6], role, connected;
static uint32_t last_rx, beacon_at, retry_at, started, hello_at;
/* Guided pairing runs a public link that never reaches FM-Link (wz_sas.c). */
static uint8_t pairing, sas_reset;
static void sas_rx(const uint8_t *p, unsigned n);
int wz_wifi_ready(void) { return connected && !pairing; }
/* Map-checked against the MAC DMA ceiling. */
uint32_t wz_wifi_tx_dma[(FM1_WIFI_TX_HDR + 576) / 4];
uint32_t wz_wifi_rx_dma[(1024 + 8) / 4 + 1];

static int due(uint32_t now, uint32_t deadline) { return (int32_t)(now - deadline) >= 0; }
static uint8_t *frame(void) { return (uint8_t *)wz_wifi_tx_dma + FM1_WIFI_TX_HDR; }
static int transmit(unsigned len, unsigned slot, int ack)
{
    if (!len || len > 576) return 0;
    fm1_wifi_tx_prepare(wz_wifi_tx_dma, len, slot, ack);
    return fm1_wifi_tx(wz_wifi_tx_dma) == 0;
}
#ifndef WZ_WIFI_TEST
static void random_bytes(uint8_t *p, uint8_t n)
{
    while (n) {
        uint32_t r = fm1_random_word();
        for (unsigned i = 0; i < 4 && n; ++i, --n, r >>= 8) *p++ = r;
    }
}
#else
extern void random_bytes(uint8_t *, uint8_t);
#endif

static uint32_t peer_ip(void) { return role == HOST ? JOIN_IP : HOST_IP; }
static void receive_udp(void *ctx, int64_t at, uint32_t src, uint16_t sport, uint32_t dst,
                        uint16_t dport, const uint8_t *p, uint32_t n)
{
    (void)ctx; (void)at;
    if (src != peer_ip() || dst != net.ip || sport != PORT || dport != PORT || !n) return;
    if (p[0] == 0 && n == 1) last_rx = core_ms();
    /* A pairing link carries only pairing messages, never FM-Link. */
    if (pairing) {
        if (p[0] == 4) { last_rx = core_ms(); sas_rx(p + 1, n - 1); }
        return;
    }
    if ((p[0] == 1 && n > 1 && n <= 21) ||
        (p[0] == 3 && n > 9 && n <= 9 + WZ_FILE_BYTES &&
         (p[1] == WZ_FILE_REPLY || (p[1] == 0xbd && (p[2] & WZ_BULK)) ||
          (p[1] == WZ_REPLICA_REPLY && (p[2] & WZ_BULK))))) {
        last_rx = core_ms();
        core_fml_rx(p + 1, n - 1, fm1_ticks());
    }
}
static void link_up(void)
{
    if (role == HOST) wifi_ip_ap_init(&net, mac, HOST_IP, random_bytes);
    else {
        wifi_ip_init(&net, mac, peer, random_bytes);
        net.ip = JOIN_IP;
        net.netmask = 0xffffff00u;
        net.gw = HOST_IP;
    }
    wifi_ip_arp_learn(&net, peer_ip(), peer);
    net.udp_rx = receive_udp;
    net.protect = 1;
    wifi_ip_bind(&net, PORT);
    if (!pairing) core_wifi_paired();
    connected = 1;
    last_rx = hello_at = core_ms();
}
static int send_udp(const uint8_t *p, unsigned n)
{
    return transmit(wifi_ip_send_udp(&net, PORT, peer_ip(), PORT, p, n, frame()), KEYED, 1);
}
#include "wz_sas.c"
int wz_wifi_send(const uint8_t *p, uint32_t n)
{
    uint8_t packet[21] = {1};
    if (!wz_wifi_ready() || !p || !n || n > 20) return 0;
    memcpy(packet + 1, p, n);
    return send_udp(packet, n + 1);
}
int wz_wifi_file_send(const uint8_t header[8], const uint8_t *data, unsigned size)
{
    if (!wz_wifi_ready() || !size || size > WZ_FILE_BYTES) return 0;
    unsigned payload = 9 + size;
    unsigned len = wifi_ip_send_udp(&net, PORT, peer_ip(), PORT, 0, payload, frame());
    if (len < payload || len > 576) return 0;
    uint8_t *out = frame() + len - payload;
    out[0] = 3;
    memcpy(out + 1, header, 8);
    memcpy(out + 9, data, size);
    return transmit(len, KEYED, 1);
}
int wz_wifi_peer(uint8_t id[7])
{
    if (!wz_wifi_ready()) return 0;
    memcpy(id, peer, 6);
    id[6] = 1;
    return 1;
}
static void change_role(int next, uint32_t now)
{
    if (role || next) wifi_sta_clear_hw_keys();
    memset(&handshake, 0, sizeof handshake);
    memset(&net, 0, sizeof net);
    memset(peer, 0, sizeof peer);
    connected = 0;
    role = next;
    started = retry_at = beacon_at = now;
    if (!next) return;
    uint8_t pmk[32], tag[4];
    static const char digits[] = "0123456789ABCDEF";
    if (pairing) {
        /* Public framing only. wz_sas.c authenticates the partner. */
        wc_prf((const uint8_t *)"WZ2P", 4, "FM1 pairing PMK v1", ssid, 0, pmk, sizeof pmk);
        memcpy(ssid, sas.host[0].ssid, ssid_len = sas.host[0].n);
    } else {
        wc_prf(current_code, 8, "FM1 session PMK v2", current_code, 8, pmk, sizeof pmk);
        wc_prf(current_code, 8, "FM1 discovery v2", current_code, 8, tag, sizeof tag);
        memcpy(ssid, "WZ2-", 4);
        for (unsigned i = 0; i < sizeof tag; i++) {
            ssid[4 + 2*i] = digits[tag[i] >> 4];
            ssid[5 + 2*i] = digits[tag[i] & 15];
        }
        ssid_len = 12;
    }
    core_ble_mac(mac);
    mac[0] = (mac[0] & 0xfc) | 2;
    if (pairing && role == JOIN && sas.target) memcpy(peer, sas.host[0].id, 6);
    wifi_sta_set_mac_regs(mac, role == HOST ? mac : peer, CHANNEL);
    if (role == HOST) {
        wifi_ap_init(&handshake.ap, mac, pmk, random_bytes);
        wifi_ap_set_net(&handshake.ap, ssid, ssid_len, CHANNEL);
    } else {
        wifi_sta_init(&handshake.sta, mac, random_bytes);
        wifi_sta_set_pmk(&handshake.sta, pmk, ssid, ssid_len);
        if (pairing && sas.target) {
            wifi_sta_set_ap(&handshake.sta, peer);
            handshake.sta.state = WIFI_STA_STATE_AUTH;
        }
    }
}
static const uint8_t *beacon_ssid(const uint8_t *p, unsigned n, unsigned *len)
{
    if (p[0] != 0x80 || n < 36 || memcmp(p+10,p+16,6)) return 0;
    for (unsigned i=36; i+2 <= n;) {
        unsigned tag=p[i++];
        *len=p[i++];
        if (*len > n-i) break;
        if (!tag) return p+i;
        i+=*len;
    }
    return 0;
}
static void host_rx(const uint8_t *p, unsigned n, uint32_t now)
{
    struct wifi_ap *ap = &handshake.ap;
    unsigned len=0;
    if (memcmp(p+4,mac,6) || memcmp(p+16,mac,6)) return;
    if ((p[0]&0x0c)==0) {
        if (ap->clients[0].state && memcmp(ap->clients[0].mac,p+10,6)) return;
        int was_active = connected;
        if (wifi_ap_rx_mgmt(ap,p,n,(uint64_t)now*1000u,frame(),&len)==1) {
            int accepted = p[0]==0 && len>=28 && !frame()[26] && !frame()[27];
            transmit(len,PLAIN,1);
            if (accepted) {
                connected=0;
                wifi_sta_clear_hw_keys();
                memcpy(peer,p+10,6);
                wifi_ap_start_client(ap,peer);
                started=now;
                retry_at=now+50;
            }
        }
        if (was_active && !ap->clients[0].state) change_role(HOST,now);
        return;
    }
    if (memcmp(peer,p+10,6) || connected) return;
    const uint8_t *e=wifi_ap_unwrap_eapol(ap,p,n,&len);
    if (!e) return;
    if (ap->state==WIFI_AP_STATE_WAIT_M2 && !wifi_ap_rx_m2(ap,e,len)) retry_at=now;
    else if (ap->state==WIFI_AP_STATE_WAIT_M4 && !wifi_ap_rx_m4(ap,e,len)) {
        fm1_wifi_addr_wr(FM1_WIFI_WCID_ADDR(KEYED),peer,0);
        fm1_wifi_key_wr(FM1_WIFI_PKEY(KEYED),ap->ptk.tk);
        fm1_wifi_mac_wr(FM1_WIFI_WCID_ATTR(KEYED),FM1_WIFI_CIPHER_CCMP<<1|1);
        fm1_wifi_mac_wr(FM1_WIFI_IVEIV(KEYED),0x20000001u);
        fm1_wifi_mac_wr(FM1_WIFI_IVEIV(KEYED)+4,0);
        link_up();
    }
}
static void station_rx(const uint8_t *p, unsigned n, uint32_t now)
{
    struct wifi_sta *sta=&handshake.sta;
    unsigned seen=0;
    const uint8_t *name=sta->state==WIFI_STA_STATE_IDLE ? beacon_ssid(p,n,&seen) : 0;
    if (name && pairing) { sas_seen(p+10,name,seen); return; }
    if (name && seen==ssid_len && !memcmp(name,ssid,seen)) {
        memcpy(peer,p+10,6);
        wifi_sta_set_mac_regs(mac,peer,CHANNEL);
        wifi_sta_set_ap(sta,peer);
        sta->state=WIFI_STA_STATE_AUTH;
        started=retry_at=now;
        return;
    }
    if (connected || memcmp(p+4,mac,6) || memcmp(p+10,peer,6)) return;
    unsigned len=0;
    int previous=sta->state;
    if (wifi_sta_rx_frame(sta,p,n,frame(),&len)==1) transmit(len,PLAIN,1);
    if (sta->state!=previous) retry_at=now;
    if (sta->state==WIFI_STA_STATE_CONNECTED) link_up();
}
void wz_wifi_service(int enabled, int host)
{
    static int radio_up;
    uint32_t now=core_ms();
    int next=enabled?(host?HOST:JOIN):OFF;
    uint8_t code[8];
    if (sas_reset) {
        sas_reset = 0;
        if (role) change_role(OFF, now);
    }
    if (next && !pairing && !core_wifi_code(code)) next = OFF;
    if (next && !pairing && memcmp(code, current_code, sizeof code)) {
        if (role) change_role(OFF, now);
        memcpy(current_code, code, sizeof code);
    }
    if (next && !radio_up) {
        fm1_wifi_up(fm1_wlc_hi,fm1_wlc_c,FM1_WLC_N);
        radio_up=1;
    }
    if (next!=role) change_role(next,now);
    if (!role) return;
    int n=fm1_wifi_rx(wz_wifi_rx_dma,1024);
    if (n >= (int)FM1_WIFI_RXWI && n <= 1024) {
        const uint8_t *hdr=(const uint8_t *)wz_wifi_rx_dma+4, *p=hdr+FM1_WIFI_RXWI;
        unsigned len=fm1_wifi_rx_mpdu_len(hdr);
        if (len>=24 && len+FM1_WIFI_RXWI<=(unsigned)n) {
            if (connected && (p[0]&0x0c)==8 && (p[1]&0x43)==(role==HOST?0x41:0x42)
                && !memcmp(p+4,mac,6) && !memcmp(p+10,peer,6)) {
                unsigned unused=0;
                wifi_ip_rx_frame(&net,p,len,now*1000ULL,0,&unused);
            } else if (role==HOST) host_rx(p,len,now);
            else station_rx(p,len,now);
        }
    }
    if (pairing) sas_service(now);
    if (role==HOST && due(now,beacon_at)) {
        transmit(wifi_ap_build_beacon(&handshake.ap,(uint64_t)now*1000u,frame()),PLAIN,0);
        beacon_at=now+102;
    }
    if (connected) {
        if (now-last_rx>=3500) change_role(role,now);
        else if (due(now,hello_at)) {
            const uint8_t ping=0;
            send_udp(&ping,1);
            hello_at=now+400;
        }
    } else if (due(now,retry_at)) {
        if (now-started>=5000) { change_role(role,now); return; }
        if (role==HOST && handshake.ap.clients[0].state==WIFI_AP_CL_ASSOC) {
            uint8_t e[WIFI_AP_FRAME_MAX];
            unsigned len=handshake.ap.state==WIFI_AP_STATE_PTK || handshake.ap.state==WIFI_AP_STATE_WAIT_M4
                ? wifi_ap_build_m3(&handshake.ap,e) : wifi_ap_build_m1(&handshake.ap,e);
            transmit(wifi_ap_encap_eapol(&handshake.ap,peer,e,len,frame()),PLAIN,1);
        } else if (role==JOIN && handshake.sta.state==WIFI_STA_STATE_AUTH)
            transmit(wifi_sta_build_auth(&handshake.sta,frame()),PLAIN,1);
        else if (role==JOIN && handshake.sta.state==WIFI_STA_STATE_ASSOC)
            transmit(wifi_sta_build_assoc_req(&handshake.sta,frame()),PLAIN,1);
        retry_at=now+400;
    }
}

/* SPDX-License-Identifier: GPL-3.0-only
 * The raw session link: 802.11 data frames between two addresses on the
 * session channel, with no association, IP or UDP. Included by wz_wifi.c.
 *
 * Every frame is a data frame with To DS and From DS clear, our address in
 * Address 2 and the wildcard BSSID in Address 3, as for data sent outside the
 * context of a BSS (IEEE 802.11-2020). The first body byte is the frame type:
 *
 *   0, 4     pairing ping and wz_sas.c message, clear, partner only
 *   5        pairing announcement "WZ2P-<name>", broadcast by the host
 *   6 HELLO1 broadcast: tag(4) Nj(16) claim(1)
 *   7 HELLO2 host to guest: Nh(16) host confirmation(8)
 *   8 HELLO3 guest to host: guest confirmation(8)
 *   9 SEALED PN(4, little endian), then the type byte and body, MIC(8)
 *
 * Keys come from HKDF-SHA-256 (RFC 5869) with salt Nj || Nh, the 8-byte bond
 * as input and info "WZRL1" || host address || guest address. The 64 bytes are
 * the host-to-guest key, the guest-to-host key and both confirmations. Each
 * direction seals with AES-CCM (RFC 3610, M = 8, L = 2, the parameters of
 * CCMP) under its own key, a CCMP-style nonce of the sender's address and PN,
 * and the three addresses as associated data. Each receiver keeps a 32-frame
 * replay window. The hello confirmations are HMAC outputs, so a hello needs no
 * AES. See docs/experiments/raw-link.md.
 *
 * Relinking a bonded pair: each unit claims the role its panel chose (JOIN AT BOOT and RECONNECT restore the role
 * saved with the session), and the two saved roles can disagree: both HOST or both JOIN (hardware, 2026-12-08: both
 * units waited as HOST, and a HOST sent nothing until a guest's HELLO1 came, so neither ever transmitted). So while
 * not linked every unit broadcasts HELLO1 with its claim (role, and CLAIM_FIRM when it is the role saved with the
 * session rather than a default), and exactly one of the two answers it (answers()): the HOST of a JOIN; of two equal
 * claims the firm one keeps its claim, and of two as firm the lower address hosts. The unit that answered hosts the
 * link; wz_wifi_link_role() tells the panel, which takes that role (bt_page.c bt_session_adopt). A firm JOIN sends the
 * 21-byte HELLO1 of the firmware before this, which a host of either reads as one.
 *
 * WZ_LINK_HW_CCMP=1 instead lets the MAC seal: the host-to-guest key goes into
 * WCID 1 for both directions, the frame carries the Protected bit and the MAC
 * adds the CCMP header and MIC. The MAC removes both again on receipt, so the
 * inner PN still drives the replay window. Unconfirmed on hardware.
 */
#ifndef WZ_LINK_HW_CCMP
#define WZ_LINK_HW_CCMP 0
#endif
#if !WZ_LINK_HW_CCMP
#define WIFI_SWCCMP 1   /* AES-128 encryption; the linker drops the rest */
#include "wifi_crypto.c"
#endif

enum { ANNOUNCE = 5, HELLO1, HELLO2, HELLO3, SEALED, HDR = 24, SEAL_HDR = HDR + 5,
       MIC = WZ_LINK_HW_CCMP ? 0 : 8, HELLO_MS = 102, CLAIM_FIRM = 4, HELLO_FAST_FOR = 10000, HELLO_SLOW_MS = 1020 };
static const uint8_t any[6] = {255, 255, 255, 255, 255, 255};
/* The hellos in progress: hs the one this unit answers (it hosts), hi its own (it joins); each the partner, both
 * nonces and the derived keys. hs.step 1 once okm is derived (the host's answer), 2 once installed. */
static struct {
    uint8_t mac[6], nj[16], nh[16], okm[64], step;
} hs, hi;
static struct {
    uint8_t tx[16], rx[16];
    uint32_t tx_pn, rx_pn, rx_win;
} sess;
static uint8_t tag[4], keyed;
/* Since when this role has waited for a link: HELLO1 goes every HELLO_MS for HELLO_FAST_FOR, then every HELLO_SLOW_MS,
 * so a unit left waiting (JOIN AT BOOT with the partner off) does not keep the air and the coexistence controller busy
 * ten times a second next to a headphone stream. The partner answers a HELLO1 at once, so a relink then takes at most
 * HELLO_SLOW_MS; a link lost, a new role or a new bond helloes fast again. */
static uint32_t waiting_since, answered_at;
static uint16_t seq;
/* Frames taken from the RX DMA per service pass. The STA filter keeps every
 * network's beacons and group frames on the channel, and a main-loop pass
 * comes only every few milliseconds: one frame a pass lets the MAC's receive
 * FIFO fill and drop frames, the partner's among them. Draining stops at the
 * first empty or failed read. */
enum { RX_BURST = 8 };
#ifndef WZ_LINK_DIAG
#define WZ_LINK_DIAG 0
#endif
#if WZ_LINK_DIAG
#include "wz_link_diag.c"
#else
#define send_frame transmit
#define DIAG(i) ((void)0)
#endif

static int differ(const uint8_t *a, const uint8_t *b, unsigned n)
{
    uint8_t d = 0;
    while (n--) d |= *a++ ^ *b++;
    return d;
}
static uint8_t *header(const uint8_t *to)
{
    uint8_t *f = frame();
    memset(f, 0, HDR);
    f[0] = 0x08;                                    /* data, To DS 0, From DS 0 */
    if (to[0] != 255) f[2] = 0x3a, f[3] = 0x01;     /* duration: SIFS and an ACK at 1 Mb/s */
    memcpy(f + 4, to, 6);
    memcpy(f + 10, mac, 6);
    memcpy(f + 16, any, 6);
    f[22] = (uint8_t)(seq << 4);
    f[23] = (uint8_t)(seq >> 4);
    seq = (seq + 1) & 0xfff;
    return f + HDR;
}
static int send_clear(const uint8_t *to, unsigned type, const uint8_t *a, unsigned an,
                      const uint8_t *b, unsigned bn)
{
    uint8_t *p = header(to);
    p[0] = (uint8_t)type;
    if (an) memcpy(p + 1, a, an);
    if (bn) memcpy(p + 1 + an, b, bn);
    return send_frame(HDR + 1 + an + bn, PLAIN, to[0] != 255);
}

#if !WZ_LINK_HW_CCMP
static void aes(const uint8_t *key, uint8_t b[16]) { wc_aes128_encrypt(key, b, b); }
/* RFC 3610 CCM, M = 8, L = 2. Seals or opens p[0..n) in place and leaves
 * the encrypted MIC in mic. aad is 1..255 bytes. */
static void ccm(const uint8_t *key, const uint8_t nonce[13], const uint8_t *aad, unsigned an,
                uint8_t *p, unsigned n, int seal, uint8_t mic[8])
{
    uint8_t x[16] = {0x59}, a[16] = {1}, s[16];
    unsigned i, j = 2;
    memcpy(x + 1, nonce, 13);
    memcpy(a + 1, nonce, 13);
    x[14] = (uint8_t)(n >> 8);
    x[15] = (uint8_t)n;
    aes(key, x);
    x[1] ^= (uint8_t)an;
    for (i = 0; i < an; ++i) {
        x[j++] ^= aad[i];
        if (j == 16) { aes(key, x); j = 0; }
    }
    if (j) aes(key, x);
    for (i = 0; i < n; i += 16) {
        unsigned k, block = n - i < 16 ? n - i : 16, c = i / 16 + 1;
        memcpy(s, a, 16);
        s[14] = (uint8_t)(c >> 8);
        s[15] = (uint8_t)c;
        aes(key, s);
        for (k = 0; k < block; ++k) {
            if (seal) x[k] ^= p[i + k];
            p[i + k] ^= s[k];
            if (!seal) x[k] ^= p[i + k];
        }
        aes(key, x);
    }
    aes(key, a);
    for (i = 0; i < 8; ++i) mic[i] = x[i] ^ a[i];
}
/* CCMP's nonce layout: priority 0, the sender's address, a 48-bit PN. */
static void nonce(uint8_t out[13], const uint8_t *sender, uint32_t pn)
{
    memset(out, 0, 13);
    memcpy(out + 1, sender, 6);
    for (unsigned i = 0; i < 4; ++i) out[12 - i] = (uint8_t)(pn >> 8 * i);
}
#else
static void clear_hw_keys(void)
{
    fm1_wifi_mac_wr(FM1_WIFI_WCID_ATTR(KEYED), 0);
    fm1_wifi_mac_wr(FM1_WIFI_IVEIV(KEYED), 0);
    fm1_wifi_mac_wr(FM1_WIFI_IVEIV(KEYED) + 4, 0);
    fm1_wifi_key_wr(FM1_WIFI_PKEY(KEYED), 0);
}
#endif

/* The type byte and body are at frame() + SEAL_HDR. Returns the MPDU length. */
static unsigned seal(unsigned n)
{
    uint8_t *f = frame();
    uint32_t pn;
    if (sess.tx_pn == 0xffffffffu) return 0;    /* never reuse a PN: the link times out and rekeys */
    pn = ++sess.tx_pn;
    f[HDR] = SEALED;
    for (unsigned i = 0; i < 4; ++i) f[HDR + 1 + i] = (uint8_t)(pn >> 8 * i);
#if WZ_LINK_HW_CCMP
    f[1] = 0x40;                                    /* Protected: the MAC seals with WCID KEYED's key */
#else
    uint8_t iv[13];
    nonce(iv, mac, pn);
    ccm(sess.tx, iv, f + 4, 18, f + SEAL_HDR, n, 1, f + SEAL_HDR + n);
#endif
    return SEAL_HDR + n + MIC;
}
/* 1 if pn is new to the window. mark records it. */
static int fresh(uint32_t pn, int mark)
{
    uint32_t d;
    if (!pn) return 0;
    if (pn > sess.rx_pn) {
        if (mark) {
            d = pn - sess.rx_pn;
            sess.rx_win = d >= 32 ? 1 : sess.rx_win << d | 1;
            sess.rx_pn = pn;
        }
        return 1;
    }
    d = sess.rx_pn - pn;
    if (d >= 32 || (sess.rx_win >> d & 1)) return 0;
    if (mark) sess.rx_win |= 1u << d;
    return 1;
}
/* Opens a sealed frame in place. Returns the type-and-body length, 0 if refused. */
static unsigned unseal(uint8_t *p, unsigned len)
{
    uint32_t pn = 0;
    unsigned n;
    if (!keyed || len < SEAL_HDR + 1 + MIC || memcmp(p + 10, peer, 6)) return 0;
    for (unsigned i = 0; i < 4; ++i) pn |= (uint32_t)p[HDR + 1 + i] << 8 * i;
    if (!fresh(pn, 0)) return 0;
    n = len - SEAL_HDR - MIC;
#if WZ_LINK_HW_CCMP
    if (!(p[1] & 0x40)) return 0;                   /* the MAC opened it (unconfirmed: see the doc) */
#else
    uint8_t iv[13], mic[8];
    if (p[1] & 0x40) return 0;
    nonce(iv, peer, pn);
    ccm(sess.rx, iv, p + 4, 18, p + SEAL_HDR, n, 0, mic);
    if (differ(mic, p + SEAL_HDR + n, 8)) return 0;
#endif
    fresh(pn, 1);
    return n;
}
static int link_send(unsigned type, const uint8_t *a, unsigned an, const uint8_t *b, unsigned bn)
{
    if (!connected) return 0;
    if (pairing) return send_clear(peer, type, a, an, b, bn);
    uint8_t *p = header(peer) + 5;
    p[0] = (uint8_t)type;
    if (an) memcpy(p + 1, a, an);
    if (bn) memcpy(p + 1 + an, b, bn);
    return send_frame(seal(1 + an + bn), WZ_LINK_HW_CCMP ? KEYED : PLAIN, 1);
}

/* HKDF-SHA-256: extract with salt Nj || Nh and the bond, then expand 64 bytes. */
static void derive(uint8_t okm[64], const uint8_t *host, const uint8_t *guest, const uint8_t *nj, const uint8_t *nh)
{
    uint8_t m[50], prk[32];
    memcpy(m, nj, 16);
    memcpy(m + 16, nh, 16);
    hmacCompute(&sha256HashAlgo, m, 32, current_code, 8, prk);
    memcpy(m + 32, "WZRL1", 5);
    memcpy(m + 37, host, 6);
    memcpy(m + 43, guest, 6);
    m[49] = 1;
    hmacCompute(&sha256HashAlgo, prk, 32, m + 32, 18, okm);
    memcpy(m, okm, 32);
    m[49] = 2;
    hmacCompute(&sha256HashAlgo, prk, 32, m, 50, okm + 32);
    memset(prk, 0, sizeof prk);
}
static void install(int host_side)
{
    const uint8_t *okm = host_side ? hs.okm : hi.okm;
    memcpy(peer, host_side ? hs.mac : hi.mac, 6);
    memcpy(sess.tx, okm + (host_side ? 0 : 16), 16);
    memcpy(sess.rx, okm + (host_side ? 16 : 0), 16);
    sess.tx_pn = sess.rx_pn = sess.rx_win = 0;
    keyed = 1;
#if WZ_LINK_HW_CCMP
    fm1_wifi_addr_wr(FM1_WIFI_WCID_ADDR(KEYED), peer, 0);
    fm1_wifi_key_wr(FM1_WIFI_PKEY(KEYED), okm);
    fm1_wifi_mac_wr(FM1_WIFI_WCID_ATTR(KEYED), FM1_WIFI_CIPHER_CCMP << 1 | 1);
    fm1_wifi_mac_wr(FM1_WIFI_IVEIV(KEYED), 0x20000001u);
    fm1_wifi_mac_wr(FM1_WIFI_IVEIV(KEYED) + 4, 0);
#endif
}
/* host_side: this unit answered the hello. A bonded link may settle the other role than the panel claimed. */
static void link_up(int host_side)
{
    if (!pairing) {
        core_wifi_paired();
        if (role != (host_side ? HOST : JOIN)) role = host_side ? HOST : JOIN, settled = 1;
    }
    connected = 1;
    last_rx = hello_at = core_ms();
}
static void change_role(int next, uint32_t now)
{
#if WZ_LINK_HW_CCMP
    if (role || next) clear_hw_keys();
#endif
    memset(&hs, 0, sizeof hs);
    memset(&hi, 0, sizeof hi);
    memset(&sess, 0, sizeof sess);
    memset(peer, 0, sizeof peer);
    if (next != role || connected) waiting_since = now;
    connected = keyed = settled = 0;
    role = next;
    started = retry_at = beacon_at = now;
    if (!next) return;
    core_ble_mac(mac);
    mac[0] = (mac[0] & 0xfc) | 2;
    fm1_wifi_addr_wr(FM1_WIFI_ADDR_OWN, mac, 0x00FF0000u);
    fm1_wifi_addr_wr(FM1_WIFI_ADDR_BSSID, any, 0);
    fm1_wifi_set_channel(CHANNEL);
    fm1_wifi_mac_wr(FM1_WIFI_RX_FILTER, FM1_WIFI_RX_FILTER_STA);
#if WZ_LINK_DIAG
    if (dg.filter) fm1_wifi_mac_wr(FM1_WIFI_RX_FILTER, dg.filter);
    dg.pass_ms = 0;
#endif
    if (pairing) {
        if (role == JOIN && sas.target) memcpy(peer, sas.host[0].id, 6);
        return;
    }
    uint8_t d[32];
    hmacCompute(&sha256HashAlgo, current_code, 8, "WZRL tag", 8, d);
    memcpy(tag, d, sizeof tag);
    random_bytes(hi.nj, 16);                        /* both roles hello (see the top) */
}

/* 1 if this unit answers a bonded HELLO1 carrying the partner's claim, and so hosts the link. Both units decide
 * alike from the two claims, so exactly one answers. */
static int answers(const uint8_t *from, unsigned claim)
{
    unsigned firm = claim_firm ? CLAIM_FIRM : 0;
    if ((claim & 3u) != role) return role == HOST;
    if ((claim & CLAIM_FIRM) != firm) return role == HOST ? firm != 0 : !firm;
    return memcmp(mac, from, 6) < 0;
}

static void hello(const uint8_t *from, const uint8_t *b, unsigned n)
{
    uint8_t okm[64];
    if (b[0] == HELLO1 && (n == 21 || n == 22) && !differ(b + 1, tag, 4) &&
        answers(from, n == 22 ? b[21] : JOIN | CLAIM_FIRM)) {
        /* A repeat of the current hello gets the same answer. Nothing here
         * touches an established link until HELLO3 proves the bond. */
        if (memcmp(hs.mac, from, 6) || memcmp(hs.nj, b + 5, 16)) {
            memcpy(hs.mac, from, 6);
            memcpy(hs.nj, b + 5, 16);
            random_bytes(hs.nh, 16);
            derive(hs.okm, mac, from, hs.nj, hs.nh);
            hs.step = 1;
        }
        send_clear(from, HELLO2, hs.nh, 16, hs.okm + 32, 8);
        answered_at = core_ms();
    } else if (b[0] == HELLO3 && n == 9 && hs.step && !memcmp(hs.mac, from, 6)
               && !differ(b + 1, hs.okm + 40, 8)) {
        if (hs.step == 1) {
            install(1);
            hs.step = 2;
            link_up(1);
        }
        link_send(0, 0, 0, 0, 0);
        hello_at = core_ms() + 400;
    } else if (b[0] == HELLO2 && n == 25 && !connected && hs.step != 2) {
        if (keyed && !memcmp(hi.mac, from, 6) && !memcmp(hi.nh, b + 1, 16)) {
            send_clear(from, HELLO3, hi.okm + 40, 8, 0, 0);
            return;
        }
        derive(okm, from, mac, hi.nj, b + 1);
        if (differ(okm + 32, b + 17, 8)) return;
        memcpy(hi.mac, from, 6);
        memcpy(hi.nh, b + 1, 16);
        memcpy(hi.okm, okm, sizeof okm);
        install(0);
        send_clear(from, HELLO3, hi.okm + 40, 8, 0, 0);
        retry_at = core_ms() + HELLO_MS;
    }
}
static void receive(uint8_t *p, unsigned len)
{
    uint8_t *b = p + HDR;
    unsigned n = len - HDR, to_us = !memcmp(p + 4, mac, 6);
    /* Data, no DS bits; Retry and Protected may be set. Unicast senders only. */
    if (p[0] != 0x08 || (p[1] & ~0x48u) || memcmp(p + 16, any, 6) || (p[10] & 1) ||
        !memcmp(p + 10, mac, 6) || (!to_us && memcmp(p + 4, any, 6)))
        return;
    if (pairing) {
        if (b[0] == ANNOUNCE && !to_us && role == JOIN) sas_seen(p + 10, b + 1, n - 1);
        else if ((b[0] == 0 || b[0] == 4) && to_us && (role == HOST || sas.target)) {
            if (!connected && role == HOST) memcpy(peer, p + 10, 6);
            if (memcmp(peer, p + 10, 6)) return;
            if (!connected) link_up(role == HOST);
            payload_rx(b, n);
        }
        return;
    }
    if (b[0] == SEALED && to_us) {
        unsigned m = unseal(p, len);
        if (!m) { DIAG(DG_UNSEAL); return; }
        if (!connected) link_up(0);                 /* the guest's first frame under the new keys */
        payload_rx(b + 5, m);
    } else if (b[0] >= HELLO1 && b[0] <= HELLO3 && (to_us || b[0] == HELLO1))
        hello(p + 10, b, n);
}
/* Each received frame can cost milliseconds (unsealing, a session message through core_fml_rx), and a burst is up to
 * RX_BURST of them: let the headphone encoder (ble.c) catch up between frames, so its 46 ms PCM ring does not overflow
 * while the burst runs. A no-op unless 5 ms passed since its last service. */
#if FELUCCA_HEADPHONE_AUDIO && !defined(WZ_WIFI_TEST)
void ble_headphone_encode_yield(void);
#define HP_ENCODE_YIELD() ble_headphone_encode_yield()
#else
#define HP_ENCODE_YIELD() ((void)0)
#endif
void wz_wifi_service(int enabled, int host)
{
    uint32_t now = core_ms();
    unsigned k = 0;
    DIAG(DG_PASS);
    if (!prepare(enabled, host, now)) return;
    while (k < RX_BURST) {
        int n = fm1_wifi_rx(wz_wifi_rx_dma, RX_MAX);
        if (n <= 0) {
#if WZ_LINK_DIAG
            if (n) { DIAG(DG_RX_ERR); dg.bad_word = wz_wifi_rx_dma[0]; }
#endif
            break;
        }
        ++k;
        DIAG(DG_RX);
        uint8_t *hdr = (uint8_t *)wz_wifi_rx_dma + 4, *p = hdr + FM1_WIFI_RXWI;
        unsigned len = n >= (int)FM1_WIFI_RXWI ? fm1_wifi_rx_mpdu_len(hdr) : 0;
        if (len > HDR && len + FM1_WIFI_RXWI <= (unsigned)n) {
#if WZ_LINK_DIAG
            diag_rx(hdr, p, len);
#endif
            receive(p, len);
        } else DIAG(DG_RX_SHORT);
        HP_ENCODE_YIELD();
    }
#if WZ_LINK_DIAG
    diag_pass(k);
#endif
    /* Receiving can take milliseconds (key agreement, HMACs) and stamps times
     * with core_ms(): read the clock again, so no elapsed time below is negative. */
    now = core_ms();
    if (pairing) sas_service(now);
    if (pairing && role == HOST && due(now, beacon_at)) {
        send_clear(any, ANNOUNCE, sas.host[0].ssid, sas.host[0].n, 0, 0);
        beacon_at = now + 102;
    }
    if (connected) {
        if (now - last_rx >= 3500) change_role(role, now);
        else if (due(now, hello_at)) {
            link_send(0, 0, 0, 0, 0);
            hello_at = now + 400;
        }
    } else if (due(now, retry_at)) {
        /* Start over every 5 s (a fresh nonce), but never under a hello just answered: its HELLO3 is due. */
        if (now - started >= 5000 && !(hs.step && now - answered_at < 1000)) { change_role(role, now); return; }
        if (role == JOIN && pairing) {
            if (sas.target) send_clear(peer, 0, 0, 0, 0, 0);
        } else if (!pairing && keyed) send_clear(peer, HELLO3, hi.okm + 40, 8, 0, 0);
        else if (!pairing) {
            uint8_t h[17];
            memcpy(h, hi.nj, 16);
            h[16] = (uint8_t)(role | (claim_firm ? CLAIM_FIRM : 0));
            send_clear(any, HELLO1, tag, 4, h, h[16] == (JOIN | CLAIM_FIRM) ? 16 : 17);   /* (as before: a firm JOIN) */
        }
        retry_at = now + (pairing ? 400 : keyed || now - waiting_since < HELLO_FAST_FOR ? HELLO_MS : HELLO_SLOW_MS);
    }
}

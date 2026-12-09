/* SPDX-License-Identifier: GPL-3.0-only
 * Guided pairing: the numeric comparison of Bluetooth Secure Simple Pairing
 * (Core 5.4 Vol 2 Part H 7.2.1) carried over a public link: clear raw frames,
 * or with WZ_WIFI_IP=1 a WPA2 link whose key is public.
 * Fresh P-192 keys, a commitment to the host nonce before the guest reveals
 * its own, then six digits from SHA-256 of the transcript. Each panel must
 * approve. The bond is the first 8 bytes of HMAC-SHA-256(DHKey, transcript)
 * and replaces the typed code, so remembered partners keep their format.
 * The vendor Classic library already links these primitives for SSP.
 * Included by wz_wifi.c. See docs/experiments/guided-pairing.md. */
#include <stddef.h>
typedef const struct uECC_Curve_t *uECC_Curve;     /* SDK utils/crypto_toolbox/micro-ecc/uECC_new.h */
uECC_Curve uECC_secp192r1(void);
int uECC_compute_public_key(const uint8_t *private_key, uint8_t *public_key, uECC_Curve curve);
int uECC_shared_secret(const uint8_t *public_key, const uint8_t *private_key, uint8_t *secret, uECC_Curve curve);
int uECC_valid_public_key(const uint8_t *public_key, uECC_Curve curve);
struct HashAlgo;                                   /* SDK utils/crypto_toolbox/{sha256,hmac}.h */
extern const struct HashAlgo sha256HashAlgo;
int sha256Compute(const void *data, int length, uint8_t *digest);
int hmacCompute(const struct HashAlgo *hash, const void *key, int key_length,
                const void *data, int length, uint8_t *digest);

enum { SAS_KEY_A = 1, SAS_KEY_B, SAS_NONCE_A, SAS_NONCE_B, SAS_OK, SAS_ABORT };
enum { SAS_PK = 48, SAS_N = 16, SAS_NAME = 16, SAS_HOSTS = 6, SAS_LINK_MS = 8000, SAS_CHECK_MS = 60000,
       SAS_SEEN_MS = 3000, SAS_RETRY_MS = 300 };
/* The guest is A and the host B. Each message is one contiguous field run,
 * and the whole run is the transcript. KEY_A carries pka and name_a, KEY_B
 * pkb, the commitment and name_b. */
static struct wz_sas {
    uint8_t pka[SAS_PK], name_a[SAS_NAME], pkb[SAS_PK], commit[16], name_b[SAS_NAME], na[SAS_N], nb[SAS_N];
    uint8_t priv[24], key[32];
    const uint8_t *rep;
    uint8_t rep_kind, rep_n, state, reason, local, remote, have_pk, linked, target, hosts;
    uint32_t code, at, resend;
    char name[SAS_NAME];
    /* host[0] holds the host's own network name, then the guest's choice. */
    struct { uint8_t id[6], n, ssid[5 + SAS_NAME]; uint32_t seen; } host[SAS_HOSTS];
} sas __attribute__((section(".pool")));
enum { SAS_KEYS_A = SAS_PK + SAS_NAME, SAS_KEYS_B = SAS_PK + 16 + SAS_NAME,
       SAS_SCRIPT = offsetof(struct wz_sas, nb) + SAS_N };

static void sas_emit(unsigned kind, const uint8_t *a, unsigned n)
{
    uint8_t k = (uint8_t)kind;
    if (connected) link_send(4, &k, 1, a, n);
}
static void sas_repeat(unsigned kind, const uint8_t *a, unsigned n)
{
    sas.rep_kind = (uint8_t)kind;
    sas.rep = a;
    sas.rep_n = (uint8_t)n;
    sas.resend = core_ms();
}
static void sas_fail(unsigned reason)
{
    uint8_t why = (uint8_t)reason;
    if (sas.state >= WZ_SAS_LINK && sas.state <= WZ_SAS_WAIT) sas_emit(SAS_ABORT, &why, 1);
    memset(sas.priv, 0, sizeof sas.priv + sizeof sas.key);
    sas.state = WZ_SAS_FAIL;
    sas.reason = why;
    sas.rep_kind = sas.target = 0;
    sas_reset = 1;
}
static void sas_done(void)
{
    sas.state = WZ_SAS_DONE;
    sas.rep_kind = 0;
}
static int sas_keys(uint8_t *pub)
{
    for (unsigned i = 0; i < 4; ++i) {
        random_bytes(sas.priv, sizeof sas.priv);
        if (uECC_compute_public_key(sas.priv, pub, uECC_secp192r1())) return 1;
    }
    return 0;
}
/* f1 of SSP: HMAC keyed with the host nonce over both public keys. */
static void sas_commit(uint8_t out[32])
{
    hmacCompute(&sha256HashAlgo, sas.nb, SAS_N, sas.pka, SAS_KEYS_A + SAS_PK, out);
}
static void sas_derive(void)
{
    uint8_t dh[24], t[32];
    const uint8_t *pk = role == HOST ? sas.pka : sas.pkb;
    /* uECC_shared_secret does not check the point (uECC_new.h). */
    if (!uECC_valid_public_key(pk, uECC_secp192r1()) || !uECC_shared_secret(pk, sas.priv, dh, uECC_secp192r1())) {
        sas_fail(WZ_SAS_MISMATCH);
        return;
    }
    /* g of SSP over the whole transcript, names included. */
    sha256Compute(sas.pka, SAS_SCRIPT, t);
    sas.code = ((uint32_t)t[28] << 24 | (uint32_t)t[29] << 16 | (uint32_t)t[30] << 8 | t[31]) % 1000000u;
    hmacCompute(&sha256HashAlgo, dh, sizeof dh, t, sizeof t, sas.key);
    memset(dh, 0, sizeof dh);
    memset(sas.priv, 0, sizeof sas.priv);
    sas.state = WZ_SAS_CHECK;
    sas.at = core_ms();
}
static void sas_rx(const uint8_t *p, unsigned n)
{
    uint8_t mac[32];
    unsigned kind = n ? p[0] : 0;
    if (sas.state < WZ_SAS_LINK || sas.state > WZ_SAS_WAIT) return;
    if (kind == SAS_ABORT) {
        sas.state = WZ_SAS_FAIL; /* No abort in reply. */
        /* Pass on a failed check or a timeout. Anything else reads as a no. */
        unsigned why = n == 2 ? p[1] : 0;
        sas_fail(why == WZ_SAS_MISMATCH || why == WZ_SAS_TIMEOUT ? why : role == HOST ? WZ_SAS_CANCELLED : WZ_SAS_DECLINED);
    } else if (kind == SAS_OK && n == 9 && sas.state >= WZ_SAS_CHECK) {
        /* Key confirmation: the partner's half of the derived key. */
        if (memcmp(p + 1, sas.key + (role == HOST ? 8 : 16), 8)) sas_fail(WZ_SAS_MISMATCH);
        else if (sas.local) {
            sas_emit(SAS_OK, sas.rep, 8);
            sas_done();
        } else sas.remote = 1;
    } else if (role == HOST && kind == SAS_KEY_A && n == 1 + SAS_KEYS_A && sas.state == WZ_SAS_LINK) {
        if (!sas.have_pk) {
            if (!sas_keys(sas.pkb)) return;
            memcpy(sas.pka, p + 1, SAS_KEYS_A);
            memcpy(sas.name_b, sas.name, SAS_NAME);
            random_bytes(sas.nb, SAS_N);
            sas_commit(mac);
            memcpy(sas.commit, mac, sizeof sas.commit);
            sas.have_pk = 1;
        }
        if (!memcmp(p + 1, sas.pka, SAS_PK)) sas_emit(SAS_KEY_B, sas.pkb, SAS_KEYS_B);
    } else if (role == HOST && kind == SAS_NONCE_A && n == 1 + SAS_N && sas.have_pk) {
        if (sas.state == WZ_SAS_LINK) {
            memcpy(sas.na, p + 1, SAS_N);
            sas_derive();
        }
        if (sas.state != WZ_SAS_FAIL && !memcmp(p + 1, sas.na, SAS_N)) sas_emit(SAS_NONCE_B, sas.nb, SAS_N);
    } else if (role != HOST && sas.state == WZ_SAS_LINK && sas.rep_kind) {
        if (kind == SAS_KEY_B && n == 1 + SAS_KEYS_B && !sas.have_pk) {
            memcpy(sas.pkb, p + 1, SAS_KEYS_B);
            random_bytes(sas.na, SAS_N);
            sas.have_pk = 1;
            sas_repeat(SAS_NONCE_A, sas.na, SAS_N);
        } else if (kind == SAS_NONCE_B && n == 1 + SAS_N && sas.have_pk) {
            memcpy(sas.nb, p + 1, SAS_N);
            sas_commit(mac);
            sas.rep_kind = 0;
            if (memcmp(mac, sas.commit, sizeof sas.commit)) sas_fail(WZ_SAS_MISMATCH);
            else sas_derive();
        }
    }
}
/* A guest lists hosts announcing "WZ2P-<name>" (a raw announcement or, with
 * WZ_WIFI_IP=1, a beacon SSID). */
static void sas_seen(const uint8_t id[6], const uint8_t *ssid, unsigned n)
{
    unsigned i = 0;
    if (sas.state != WZ_SAS_SEARCH || n < 6 || n > 5 + SAS_NAME || memcmp(ssid, "WZ2P-", 5)) return;
    while (i < sas.hosts && memcmp(sas.host[i].id, id, 6)) i++;
    if (i == SAS_HOSTS) return;
    if (i == sas.hosts) sas.hosts++;
    memcpy(sas.host[i].id, id, 6);
    memcpy(sas.host[i].ssid, ssid, n);
    sas.host[i].n = (uint8_t)n;
    sas.host[i].seen = core_ms();
}
/* Time since t, 0 if t is later than now (stamped after now was read). */
static uint32_t sas_since(uint32_t now, uint32_t t) { return (int32_t)(now - t) < 0 ? 0u : now - t; }
static void sas_service(uint32_t now)
{
    unsigned st = sas.state;
    if (st == WZ_SAS_SEARCH && role == HOST && connected) {
        sas.state = WZ_SAS_LINK;
        sas.at = now;
    }
    for (unsigned i = 0; st == WZ_SAS_SEARCH && i < sas.hosts;) {
        if (sas_since(now, sas.host[i].seen) > SAS_SEEN_MS) sas.host[i] = sas.host[--sas.hosts];
        else i++;
    }
    if (st < WZ_SAS_LINK || st > WZ_SAS_WAIT) return;
    if (connected) sas.linked = 1;
    else if (sas.linked) {
        /* After a local approval only a partner holding the same key can
         * complete the session hello with the bond. Anything else fails closed. */
        if (sas.local) sas_done();
        else sas_fail(WZ_SAS_LOST);
        return;
    }
    if (sas_since(now, sas.at) > (st == WZ_SAS_LINK ? SAS_LINK_MS : SAS_CHECK_MS)) {
        sas_fail(WZ_SAS_TIMEOUT);
        return;
    }
    if (role != HOST && connected && !sas.rep_kind && !sas.have_pk) {
        if (!sas_keys(sas.pka)) { sas_fail(WZ_SAS_MISMATCH); return; }
        memcpy(sas.name_a, sas.name, SAS_NAME);
        sas_repeat(SAS_KEY_A, sas.pka, SAS_KEYS_A);
    }
    if (sas.rep_kind && due(now, sas.resend)) {
        sas_emit(sas.rep_kind, sas.rep, sas.rep_n);
        sas.resend = now + SAS_RETRY_MS;
    }
}

void wz_sas_open(const char *name)
{
    unsigned i = 0;
    if (pairing) sas_fail(WZ_SAS_CANCELLED);
    memset(&sas, 0, sizeof sas);
    memcpy(sas.host[0].ssid, "WZ2P-", 5);
    for (; i < SAS_NAME && name[i]; ++i) sas.host[0].ssid[5 + i] = (uint8_t)(sas.name[i] = name[i]);
    sas.host[0].n = (uint8_t)(5 + i);
    sas.state = WZ_SAS_SEARCH;
    pairing = sas_reset = 1;
}
/* When an approved exchange handed over its bond (wz_sas_close): its first link is under way (wz_wifi_busy). */
static uint32_t sas_bonded_at;
void wz_sas_close(void)
{
    if (!pairing) return;
    sas_bonded_at = sas.state == WZ_SAS_DONE ? core_ms() | 1u : 0;
    sas_fail(WZ_SAS_CANCELLED);
    memset(&sas, 0, sizeof sas);
    /* The public link must never look ready to FM-Link, even until the
     * next service pass tears it down. */
    pairing = connected = 0;
}
unsigned wz_sas_hosts(unsigned i, uint8_t id[6], char name[17])
{
    if (role == HOST || sas.state != WZ_SAS_SEARCH) return 0;
    if (i < sas.hosts) {
        memcpy(id, sas.host[i].id, 6);
        memcpy(name, sas.host[i].ssid + 5, sas.host[i].n - 5u);
        name[sas.host[i].n - 5u] = 0;
    }
    return sas.hosts;
}
/* Pick by identity, never by list position. An expired entry is refused. */
int wz_sas_pick(const uint8_t id[6])
{
    unsigned i = 0;
    if (role == HOST || sas.state != WZ_SAS_SEARCH) return 0;
    while (i < sas.hosts && memcmp(sas.host[i].id, id, 6)) i++;
    if (i == sas.hosts || core_ms() - sas.host[i].seen > SAS_SEEN_MS) return 0;
    sas.host[0] = sas.host[i];
    memcpy(sas.name_b, sas.host[0].ssid + 5, sas.host[0].n - 5u);
    sas.hosts = sas.target = 1;
    sas.state = WZ_SAS_LINK;
    sas.at = core_ms();
    sas_reset = 1;
    return 1;
}
void wz_sas_decide(int approve)
{
    if (sas.state != WZ_SAS_CHECK) return;
    if (!approve) { sas_fail(WZ_SAS_CANCELLED); return; }
    sas.local = 1;
    sas_repeat(SAS_OK, sas.key + (role == HOST ? 16 : 8), 8);
    sas.state = WZ_SAS_WAIT;
    if (sas.remote) {
        sas_emit(SAS_OK, sas.rep, 8);
        sas_done();
    }
}
void wz_sas_view(wz_sas_view_t *v)
{
    v->state = sas.state;
    v->reason = sas.reason;
    v->local = sas.local;
    v->code = sas.code;
    memcpy(v->name, role == HOST ? sas.name_a : sas.name_b, SAS_NAME);
    v->name[SAS_NAME] = 0;
}
int wz_sas_bond(uint8_t code[8])
{
    if (sas.state != WZ_SAS_DONE) return 0;
    memcpy(code, sas.key, 8);
    return 1;
}

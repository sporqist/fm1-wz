/* SPDX-License-Identifier: GPL-3.0-only
 * V4 (docs/experiments/vendor-libs.md): guided pairing's SHA-256 and HMAC (wz_sas.c calls the SDK crypto_toolbox API)
 * on fm1-base's bt_sha256.c, so crypto_toolbox_Osize.a leaves the link. P-192 already resolves to fm1-base's micro-ecc
 * (bt_safer.c) when the own Bluetooth stack is linked. Included by wz_own_radio.c and by tests/wz_open_crypto.py. */
struct HashAlgo { uint8_t unused; };
const struct HashAlgo sha256HashAlgo;
int sha256Compute(const void *data, int length, uint8_t *digest)
{
    struct bt_sha256 c;
    bt_sha256_init(&c);
    bt_sha256_add(&c, data, (uint32_t)length);
    bt_sha256_done(&c, digest);
    return 0;
}
int hmacCompute(const struct HashAlgo *hash, const void *key, int key_length, const void *data, int length,
                uint8_t *digest)
{
    uint8_t short_key[32];
    const uint8_t *parts[1] = {data};
    uint32_t sizes[1] = {(uint32_t)length};
    (void)hash;
    if (key_length > 64) {                        /* RFC 2104: a long key is hashed first */
        sha256Compute(key, key_length, short_key);
        key = short_key;
        key_length = 32;
    }
    bt_hmac_sha256(key, (uint32_t)key_length, parts, sizes, 1, digest);
    return 0;
}

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""V4 host check: guided pairing's primitives on fm1-base's open code give the standard results.

wz_sas.c calls P-192 ECDH (uECC_*), SHA-256 and HMAC-SHA256 through the AC79 SDK's crypto_toolbox API. With
experiments/own-radio/wz_own_crypto.c those resolve to fm1-base's micro-ecc and bt_sha256.c. This compiles the same
files for the host and checks them against Python's hashlib and hmac and an independent P-192 implementation.
Needs the pinned fm1-base checkout (python3 tools/wz_radio.py --fetch --only suites) and a C compiler (CC).
"""
import hashlib
import hmac
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BR = ROOT / "build/radio0/fm1-base/bt/br"
P = 2**192 - 2**64 - 1
A = P - 3
N = 0xFFFFFFFFFFFFFFFFFFFFFFFF99DEF836146BC9B1B4D22831
G = (0x188DA80EB03090F67CBF20EB43A18800F4FF0AFD82FF1012, 0x07192B95FFC8DA78631011ED6B24CDD573F977A11E794811)
HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "bt_sha256.c"
#define uECC_PLATFORM 0
#define uECC_WORD_SIZE 4
#define uECC_SUPPORTS_secp160r1 0
#define uECC_SUPPORTS_secp192r1 1
#define uECC_SUPPORTS_secp224r1 0
#define uECC_SUPPORTS_secp256r1 0
#define uECC_SUPPORTS_secp256k1 0
#define uECC_SUPPORT_COMPRESSED_POINT 0
#include "uECC.h"
#include "uECC.c"
#include "wz_own_crypto.c"
static void hex(const uint8_t *p, int n) { while (n--) printf("%02x", *p++); printf("\n"); }
int main(void)
{
    uint8_t a[24], b[24], pa[48], pb[48], s1[24], s2[24], d[32], msg[200], key[100];
    int i;
    for (i = 0; i < 24; i++) { a[i] = (uint8_t)(0x11 + 7 * i); b[i] = (uint8_t)(0xA5 ^ (13 * i)); }
    for (i = 0; i < 200; i++) msg[i] = (uint8_t)(i * 31 + 5);
    for (i = 0; i < 100; i++) key[i] = (uint8_t)(i * 17 + 3);
    if (!uECC_compute_public_key(a, pa, uECC_secp192r1()) || !uECC_compute_public_key(b, pb, uECC_secp192r1()))
        return 2;
    hex(pa, 48); hex(pb, 48);
    printf("%d\n", uECC_valid_public_key(pa, uECC_secp192r1()));
    pa[47] ^= 1;
    printf("%d\n", uECC_valid_public_key(pa, uECC_secp192r1()));
    pa[47] ^= 1;
    if (!uECC_shared_secret(pb, a, s1, uECC_secp192r1()) || !uECC_shared_secret(pa, b, s2, uECC_secp192r1()))
        return 3;
    hex(s1, 24); hex(s2, 24);
    for (i = 0; i <= 200; i += 50) { sha256Compute(msg, i, d); hex(d, 32); }
    for (i = 0; i <= 100; i += 25) { hmacCompute(&sha256HashAlgo, key, i, msg, 77, d); hex(d, 32); }
    return 0;
}
"""


def add(p, q):
    if p is None:
        return q
    if q is None:
        return p
    if p[0] == q[0] and (p[1] + q[1]) % P == 0:
        return None
    if p == q:
        k = (3 * p[0] * p[0] + A) * pow(2 * p[1], -1, P) % P
    else:
        k = (q[1] - p[1]) * pow(q[0] - p[0], -1, P) % P
    x = (k * k - p[0] - q[0]) % P
    return x, (k * (p[0] - x) - p[1]) % P


def mul(k, point):
    out = None
    while k:
        if k & 1:
            out = add(out, point)
        point = add(point, point)
        k >>= 1
    return out


def main():
    if not (BR / "uECC.c").exists():
        sys.exit("missing fm1-base: run python3 tools/wz_radio.py --fetch --only suites")
    with tempfile.TemporaryDirectory() as folder:
        src, exe = Path(folder) / "h.c", Path(folder) / "h"
        src.write_text(HARNESS)
        subprocess.run([os.environ.get("CC", "cc"), "-O1", "-w", f"-I{BR}", f"-I{ROOT / 'experiments/own-radio'}",
                        src, "-o", exe], check=True)
        lines = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.split()
    a = bytes((0x11 + 7 * i) & 0xFF for i in range(24))
    b = bytes(0xA5 ^ ((13 * i) & 0xFF) for i in range(24))
    msg = bytes((i * 31 + 5) & 0xFF for i in range(200))
    key = bytes((i * 17 + 3) & 0xFF for i in range(100))
    pub = [mul(int.from_bytes(k, "big") % N, G) for k in (a, b)]
    expect = [f"{x:048x}{y:048x}" for x, y in pub] + ["1", "0"]
    shared = mul(int.from_bytes(a, "big"), pub[1])[0]
    expect += [f"{shared:048x}"] * 2
    expect += [hashlib.sha256(msg[:i]).hexdigest() for i in range(0, 201, 50)]
    expect += [hmac.new(key[:i], msg[:77], hashlib.sha256).hexdigest() for i in range(0, 101, 25)]
    failures = [i for i, (got, want) in enumerate(zip(lines, expect)) if got != want]
    if failures or len(lines) != len(expect):
        sys.exit(f"open crypto differs from the reference at lines {failures} ({len(lines)} of {len(expect)})")
    print(f"open P-192, SHA-256 and HMAC-SHA256 matched {len(expect)} reference values, "
          "including keys over 64 bytes and a rejected off-curve point")


if __name__ == "__main__":
    main()

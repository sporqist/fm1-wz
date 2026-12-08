"""Reference P-192, SHA-256 and HMAC-SHA-256 for simulated guided pairing.

The target calls the vendor micro-ecc and crypto toolbox objects that the
Classic Bluetooth controller already links for Secure Simple Pairing.
Public keys are X || Y and secrets X, each big-endian, as in micro-ecc.
"""
import ctypes as C
import hashlib
import hmac

P = 2**192 - 2**64 - 1
A = P - 3
B = 0x64210519E59C80E70FA7E9AB72243049FEB8DEECC146B9B1
N = 0xFFFFFFFFFFFFFFFFFFFFFFFF99DEF836146BC9B1B4D22831
G = (0x188DA80EB03090F67CBF20EB43A18800F4FF0AFD82FF1012,
     0x07192B95FFC8DA78631011ED6B24CDD573F977A11E794811)


def add(p, q):
    if p is None:
        return q
    if q is None:
        return p
    if p[0] == q[0] and (p[1] + q[1]) % P == 0:
        return None
    if p == q:
        k = (3 * p[0] * p[0] + A) * pow(2 * p[1], P - 2, P) % P
    else:
        k = (q[1] - p[1]) * pow(q[0] - p[0], P - 2, P) % P
    x = (k * k - p[0] - q[0]) % P
    return x, (k * (p[0] - x) - p[1]) % P


def mul(k, point):
    result = None
    while k:
        if k & 1:
            result = add(result, point)
        point = add(point, point)
        k >>= 1
    return result


def on_curve(pt):
    return pt is not None and (pt[1] ** 2 - pt[0] ** 3 - A * pt[0] - B) % P == 0


def self_test():
    assert on_curve(G) and mul(N, G) is None
    a, b = 0x1234567 << 100, 0x7654321 << 90
    assert mul(a, mul(b, G)) == mul(b, mul(a, G))
    try:  # Cross-check against OpenSSL when the optional package exists.
        from cryptography.hazmat.primitives.asymmetric import ec
    except ImportError:
        return "P-192 self-checked"
    nums = ec.derive_private_key(a, ec.SECP192R1()).public_key().public_numbers()
    assert (nums.x, nums.y) == mul(a, G)
    return "P-192 checked against OpenSSL"


class Crypto:
    """ctypes callbacks. Keep the object alive as long as the library."""

    PUB = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_void_p)
    DH = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_void_p, C.c_void_p)
    MAC = C.CFUNCTYPE(None, C.c_void_p, C.c_int, C.c_void_p, C.c_int, C.c_void_p)

    def __init__(self):
        self.ops = 0
        self.pub = self.PUB(self._pub)
        self.dh = self.DH(self._dh)
        self.mac = self.MAC(self._mac)

    def install(self, lib):
        lib.endpoint_crypto(self.pub, self.dh, self.mac)

    def _pub(self, priv, out):
        k = int.from_bytes(C.string_at(priv, 24), "big")
        if not 0 < k < N:
            return 0
        self.ops += 1
        x, y = mul(k, G)
        C.memmove(out, x.to_bytes(24, "big") + y.to_bytes(24, "big"), 48)
        return 1

    def _dh(self, pub, priv, out):
        raw = C.string_at(pub, 48)
        point = int.from_bytes(raw[:24], "big"), int.from_bytes(raw[24:], "big")
        if not priv:
            return int(on_curve(point))  # uECC_valid_public_key
        # Like micro-ecc, the shared secret itself does not check the point.
        k = int.from_bytes(C.string_at(priv, 24), "big")
        if not 0 < k < N:
            return 0
        shared = mul(k, point)
        if shared is None:
            return 0
        self.ops += 1
        C.memmove(out, shared[0].to_bytes(24, "big"), 24)
        return 1

    @staticmethod
    def _mac(key, key_n, data, n, out):
        message = C.string_at(data, n)
        digest = (hashlib.sha256(message) if key_n < 0 else
                  hmac.new(C.string_at(key, key_n), message, hashlib.sha256)).digest()
        C.memmove(out, digest, 32)

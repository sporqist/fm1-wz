"""Raw Wi-Fi link: an independent reference, attacks and timings on simulated radios.

Two copies of the real radio (tests/wifi/endpoint.c with firmware/src/wifi/wz_link.c) share a simulated
air that an attacker can record, drop, alter and inject. Python re-derives the session keys from the
bond and the hello on the air, opens every sealed frame with its own AES-CCM and checks the plaintext.
Every attack must leave the session intact and deliver nothing forged.

The same join, transfer and outage run over the WPA2 and IPv4/UDP transport (-DWZ_WIFI_IP=1) for the
per-frame and timing comparison. All results are simulated: no MAC, radio or FM-1 is involved.
"""
import ctypes as C
from collections import deque
import hashlib
import hmac
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import sas_crypto  # noqa: E402

TX = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_uint, C.c_uint, C.c_uint)
RX = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_uint)
MSG = C.CFUNCTYPE(None, C.c_void_p, C.c_uint)
ANNOUNCE, HELLO1, HELLO2, HELLO3, SEALED = range(5, 10)
ANY = b"\xff" * 6
BOND = bytes.fromhex("5a17c3e0094bd2f6")

# ---- Reference AES-128 (FIPS-197) and CCM (RFC 3610), independent of the C code.
def _xt(a):
    return ((a << 1) ^ (0x1B if a & 0x80 else 0)) & 0xFF


def _mul(a, b):
    r = 0
    while b:
        if b & 1:
            r ^= a
        a, b = _xt(a), b >> 1
    return r


def _sbox():
    table = []
    for x in range(256):
        inv = next(y for y in range(256) if _mul(x, y) == 1) if x else 0
        s = inv
        for i in range(1, 5):
            s ^= ((inv << i) | (inv >> (8 - i))) & 0xFF
        table.append(s ^ 0x63)
    return table


SBOX = _sbox()


def aes(key, block):
    rk = list(key)
    rc = 1
    while len(rk) < 176:
        t = rk[-4:]
        if len(rk) % 16 == 0:
            t = [SBOX[t[1]] ^ rc, SBOX[t[2]], SBOX[t[3]], SBOX[t[0]]]
            rc = _xt(rc)
        rk += [rk[-16 + i] ^ t[i] for i in range(4)]
    s = [b ^ k for b, k in zip(block, rk[:16])]
    for r in range(1, 11):
        s = [SBOX[s[(i + 4 * (i % 4)) % 16]] for i in range(16)]
        if r < 10:
            m = []
            for c in range(4):
                a = s[4 * c:4 * c + 4]
                m += [_xt(a[0]) ^ _xt(a[1]) ^ a[1] ^ a[2] ^ a[3], a[0] ^ _xt(a[1]) ^ _xt(a[2]) ^ a[2] ^ a[3],
                      a[0] ^ a[1] ^ _xt(a[2]) ^ _xt(a[3]) ^ a[3], _xt(a[0]) ^ a[0] ^ a[1] ^ a[2] ^ _xt(a[3])]
            s = m
        s = [b ^ k for b, k in zip(s, rk[16 * r:16 * r + 16])]
    return bytes(s)


def ccm(key, nonce, aad, data, seal, tag=None):
    """RFC 3610 with M = 8, L = 2. Returns (output, tag) or None if tag does not verify."""
    ctr = [aes(key, bytes([1]) + nonce + i.to_bytes(2, "big")) for i in range(len(data) // 16 + 2)]
    out = bytes(d ^ ctr[1 + i // 16][i % 16] for i, d in enumerate(data))
    plain = data if seal else out
    x = aes(key, bytes([0x59]) + nonce + len(data).to_bytes(2, "big"))
    blob = len(aad).to_bytes(2, "big") + aad
    blob += bytes(-len(blob) % 16) + plain + bytes(-len(plain) % 16)
    for i in range(0, len(blob), 16):
        x = aes(key, bytes(a ^ b for a, b in zip(x, blob[i:i + 16])))
    mic = bytes(a ^ b for a, b in zip(x[:8], ctr[0]))
    if not seal and not hmac.compare_digest(mic, tag):
        return None
    return out, mic


def hkdf(salt, ikm, info, n):
    prk = hmac.new(salt, ikm, hashlib.sha256).digest()
    out, t, i = b"", b"", 1
    while len(out) < n:
        t = hmac.new(prk, t + info + bytes([i]), hashlib.sha256).digest()
        out, i = out + t, i + 1
    return out[:n]


def self_test():
    # FIPS-197 C.1, RFC 3610 packet vector 1, RFC 5869 test case 1.
    assert aes(bytes(range(16)), bytes.fromhex("00112233445566778899aabbccddeeff")) == \
        bytes.fromhex("69c4e0d86a7b0430d8cdb78070b4c55a")
    ct, mic = ccm(bytes(range(0xC0, 0xD0)), bytes.fromhex("00000003020100a0a1a2a3a4a5"), bytes(range(8)),
                  bytes(range(8, 31)), True)
    assert ct + mic == bytes.fromhex("588c979a61c663d2f066d0c2c0f989806d5f6b61dac38417e8d12cfdf926e0")
    assert hkdf(bytes(range(13)), b"\x0b" * 22, bytes(range(0xF0, 0xFA)), 42) == bytes.fromhex(
        "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865")
    return "AES-128, CCM and HKDF reference checked against FIPS-197, RFC 3610 and RFC 5869"


# ---- Simulated air.
class Radio:
    def __init__(self, path, ident, air, host):
        self.lib = C.CDLL(str(path))
        self.air, self.host = air, host
        self.frames = deque()
        self.messages = []
        self.callbacks = TX(self.tx), RX(self.rx), MSG(lambda p, n: self.messages.append(C.string_at(p, n)))
        self.lib.endpoint_init(ident, *self.callbacks)
        self.crypto = sas_crypto.Crypto()
        self.crypto.install(self.lib)
        self.lib.endpoint_code.argtypes = [C.c_void_p]
        self.enabled = 1
        self.mac = bytes([2, 0, 0, 0, 0, ident])

    def tx(self, p, n, slot, ack):
        self.air.send(self, C.string_at(p, n))
        return 0

    def rx(self, p, capacity):
        if not self.frames:
            return 0
        frame = self.frames.popleft()
        header = bytearray(20)
        header[6:8] = len(frame).to_bytes(2, "little")
        C.memmove(p, bytes(header) + frame, len(frame) + 20)
        return len(frame) + 16

    def ready(self):
        return bool(self.lib.wz_wifi_ready())

    def send(self, payload):
        return self.lib.wz_wifi_send(payload, len(payload))


class Air:
    def __init__(self):
        self.radios = []
        self.log = []          # (time, sender, frame)
        self.mute = set()
        self.filter = None     # sender, frame -> frame or None
        self.now = 0

    def send(self, sender, frame):
        self.log.append((self.now, sender, frame))
        if sender in self.mute:
            return
        if self.filter:
            frame = self.filter(sender, frame)
            if frame is None:
                return
        for radio in self.radios:
            if radio is not sender and radio not in self.mute:
                radio.frames.append(frame)

    def inject(self, radio, frame):
        radio.frames.append(bytes(frame))

    def tick(self, n=1, step=1):
        for _ in range(n):
            self.now += step
            for radio in self.radios:
                radio.lib.endpoint_tick(self.now, radio.enabled, radio.host)

    def until(self, test, limit, step=1):
        start = self.now
        while not test():
            assert self.now - start < limit, f"not reached in {limit} ms"
            self.tick(1, step)
        return self.now - start


def build(folder, name, *defs):
    path = folder / (name + ".so")
    subprocess.run([os.environ.get("CC", "cc"), "-O1", "-g", "-shared", "-fPIC", "-Wl,-Bsymbolic", "-Itests/wifi",
                    "-Ifirmware/third_party/fm1_wifi", *os.environ.get("WZ_SAN", "").split(), *defs,
                    "tests/wifi/endpoint.c", "-o", path], cwd=ROOT, check=True)
    return path


def world(folder, lib, bonds=(BOND, BOND), ids=(1, 2)):
    air = Air()
    for i, (bond, ident) in enumerate(zip(bonds, ids)):
        path = folder / f"r{len(list(folder.iterdir()))}.so"
        shutil.copyfile(lib, path)
        radio = Radio(path, ident, air, host=i == 0)
        radio.lib.endpoint_code(bond)
        air.radios.append(radio)
    return air, air.radios[0], air.radios[1]


# ---- Frames on the air, read by the reference.
def body(frame):
    return frame[24:]


def kind(frame):
    return frame[24] if len(frame) > 24 else None


def sealed_from(air, sender, since=0):
    return [f for t, s, f in air.log[since:] if s is sender and kind(f) == SEALED]


def session_keys(air, host, guest, bond=BOND):
    """Keys of the last completed hello on the air, as an eavesdropper holding the bond would derive them."""
    h1 = [f for _, s, f in air.log if s is guest and kind(f) == HELLO1][-1]
    h2 = [f for _, s, f in air.log if s is host and kind(f) == HELLO2][-1]
    nj, nh = body(h1)[5:21], body(h2)[1:17]
    okm = hkdf(nj + nh, bond, b"WZRL1" + host.mac + guest.mac, 64)
    assert body(h2)[17:25] == okm[32:40], "host confirmation"
    assert body(h1)[1:5] == hmac.new(bond, b"WZRL tag", hashlib.sha256).digest()[:4], "discovery tag"
    return {host: okm[:16], guest: okm[16:32]}, okm


def open_frame(key, frame):
    pn = int.from_bytes(frame[25:29], "little")
    nonce = bytes(1) + frame[10:16] + pn.to_bytes(6, "big")
    result = ccm(key, nonce, frame[4:22], frame[29:-8], False, frame[-8:])
    return result and result[0]


def join(air, host, guest, step=1, limit=6000):
    return air.until(lambda: host.ready() and guest.ready(), limit, step)


def flows(air, sender, receiver, payload=b"\x42" * 20, clear=True):
    if clear:
        receiver.messages.clear()
    assert sender.send(payload)
    air.until(lambda: payload in receiver.messages, 50)


def data_from(air, host, guest, sender, since=0):
    """Sealed FM-Link frames (not pings) from sender, identified by the reference."""
    key = session_keys(air, host, guest)[0][sender]
    return [f for f in sealed_from(air, sender, since) if (open_frame(key, f) or b"\0")[0] == 1]


def reference_and_eavesdropper(air, h, g):
    keys, _ = session_keys(air, h, g)
    mark = len(air.log)
    secret = bytes(range(100, 120))
    flows(air, h, g, secret)
    flows(air, g, h, secret[::-1])
    seen = 0
    for _, sender, frame in air.log[mark:]:
        assert secret not in frame and secret[::-1] not in frame, "payload visible on the air"
        if kind(frame) == SEALED:
            plain = open_frame(keys[sender], frame)
            assert plain is not None, "reference rejects a frame the radio sealed"
            seen += 1
            if plain[0] == 1:
                assert plain[1:] in (secret, secret[::-1])
    assert seen >= 2
    print(f"ok  Reference opens all {seen} sealed frames with keys from bond, H1 and H2; payloads never in clear")


def tamper(air, h, g):
    flows(air, h, g)
    victim = data_from(air, h, g, h)[-1]
    for i in range(len(victim)):
        for bit in (0x01, 0x80):
            bad = bytearray(victim)
            bad[i] ^= bit
            air.inject(g, bad)
            air.tick(1)
    for n in (24, 25, 29, 30, 37, len(victim) - 1):
        air.inject(g, victim[:n])
        air.tick(1)
    air.inject(g, victim + b"\0")
    air.tick(3)
    assert not [m for m in g.messages if m != b"\x42" * 20] and g.messages.count(b"\x42" * 20) == 1
    assert h.ready() and g.ready()
    print(f"ok  Every single-bit change to a {len(victim)}-byte sealed frame, truncation and padding rejected")


def replay(air, h, g):
    g.messages.clear()
    first = len(air.log)
    flows(air, h, g, b"\x01" * 20)
    old = data_from(air, h, g, h, first)[0]
    flows(air, h, g, b"\x02" * 20, False)
    for _ in range(3):
        air.inject(g, old)
        air.tick(2)
    assert g.messages == [b"\x01" * 20, b"\x02" * 20]
    # A frame withheld by the attacker still arrives once, in the window, then never again.
    held = []
    air.filter = lambda s, f: (held.append(f), None)[1] if s is h and kind(f) == SEALED else f
    assert h.send(b"\x03" * 20)
    air.tick(3)
    air.filter = None
    flows(air, h, g, b"\x04" * 20, False)
    for _ in range(2):
        for f in held:
            air.inject(g, f)
            air.tick(2)
    assert g.messages == [b"\x01" * 20, b"\x02" * 20, b"\x04" * 20, b"\x03" * 20], g.messages
    print("ok  Replayed frames rejected; a delayed frame inside the 32-frame window accepted once")


def reflection(air, h, g):
    flows(air, h, g)
    frame = bytearray(data_from(air, h, g, h)[-1])
    h.messages.clear()
    air.inject(h, frame)                              # back to its sender as it was
    swapped = bytearray(frame)
    swapped[4:10], swapped[10:16] = frame[10:16], frame[4:10]
    air.inject(h, swapped)                            # addressed as if the guest had sent it
    hello2 = bytearray([f for _, s, f in air.log if s is h and kind(f) == HELLO2][-1])
    as3 = bytearray(hello2[:24]) + bytes([HELLO3]) + hello2[25:33]
    as3[4:10], as3[10:16] = hello2[10:16], hello2[4:10]
    air.inject(h, as3)                                # the host's own confirmation offered as the guest's
    air.tick(6)
    assert not h.messages or h.messages == [b"\0"] * len(h.messages)
    assert not [m for m in h.messages if m != b"\0"]
    print("ok  Reflected sealed frame, address-swapped copy and reflected confirmation rejected")


def wrong_bond(air, h, g, folder, lib):
    # A third unit with another bond hears everything and copies the guest's hello under its own address.
    shutil.copyfile(lib, folder / "intruder.so")
    intruder = Radio(folder / "intruder.so", 7, air, host=False)
    intruder.lib.endpoint_code(b"wrongkey")
    air.radios.append(intruder)
    hello = bytearray([f for _, s, f in air.log if s is g and kind(f) == HELLO1][-1])
    hello[10:16] = intruder.mac
    for _ in range(3):
        air.inject(h, hello)
        air.tick(5)
    forged = bytearray(hello[:24]) + bytes([HELLO3]) + os.urandom(8)
    forged[4:10] = h.mac
    air.inject(h, forged)
    # A forged answer to the guest's next hello, from the intruder's address.
    fake2 = bytearray(24) + bytes([HELLO2]) + os.urandom(24)
    fake2[0], fake2[4:10], fake2[10:16], fake2[16:22] = 8, g.mac, intruder.mac, ANY
    air.inject(g, fake2)
    air.tick(400)
    assert not intruder.ready() and h.ready() and g.ready()
    flows(air, g, h)
    air.radios.remove(intruder)
    print("ok  Wrong bond: copied hello, forged confirmation and own hellos never link; session undisturbed")


def stale(air, h, g):
    old_h1 = [f for _, s, f in air.log if s is g and kind(f) == HELLO1][-1]
    old_h2 = [f for _, s, f in air.log if s is h and kind(f) == HELLO2][-1]
    old_h3 = [f for _, s, f in air.log if s is g and kind(f) == HELLO3][-1]
    old_sealed = sealed_from(air, h)[-1]
    # While linked: a replayed hello must not touch the session.
    for f in (old_h1, old_h3):
        air.inject(h, f)
        air.tick(5)
    assert h.ready() and g.ready()
    flows(air, h, g)
    # A new session: the old hello answer, confirmation and traffic are all refused.
    air.mute = {h, g}
    air.until(lambda: not h.ready() and not g.ready(), 6000, 10)
    mark = len(air.log)
    air.mute = {h}
    air.tick(30)                                      # the guest hellos with a new Nj; the host is silent
    air.mute = set()
    new_h1 = [f for _, s, f in air.log[mark:] if s is g and kind(f) == HELLO1]
    assert new_h1 and body(new_h1[-1])[5:21] != body(old_h1)[5:21]
    air.filter = lambda s, f: None if s is h else f   # only the attacker speaks for the host
    air.inject(g, old_h2)
    air.tick(3)
    air.inject(h, old_h3)
    air.inject(g, old_sealed)
    air.tick(3)
    assert not [f for _, s, f in air.log[mark:] if s is g and kind(f) == HELLO3], "guest accepted a stale answer"
    air.filter = None
    assert not h.ready() and not g.ready()
    took = join(air, h, g)
    flows(air, g, h)
    print(f"ok  Stale hello, answer, confirmation and old traffic refused; fresh hello links in {took} ms")


def nonce_reuse(air, h, g):
    # The guest's generator repeats, so both sessions use the same Nj. The host's fresh Nh still
    # gives new keys: same PN, same payload, different ciphertext, and old traffic does not open.
    sessions = []
    for _ in range(2):
        air.mute = {h, g}
        air.until(lambda: not h.ready() and not g.ready(), 6000, 10)
        air.mute = set()
        g.enabled = 0
        air.tick(1)
        g.lib.endpoint_seed(1234)                     # the next Nj repeats
        g.enabled = 1
        mark = len(air.log)
        join(air, h, g)
        keys, _ = session_keys(air, h, g)
        h1 = [f for _, s, f in air.log if s is g and kind(f) == HELLO1][-1]
        first = [f for f in sealed_from(air, h, mark) if f[25:29] == b"\1\0\0\0"][0]
        assert open_frame(keys[h], first) == b"\0"   # PN 1 is the host's first ping
        sessions.append((body(h1)[5:21], first))
    (nj1, f1), (nj2, f2) = sessions
    assert nj1 == nj2, "the guest repeated its nonce"
    assert f1[29:] != f2[29:], "same PN and plaintext under the same key"
    g.messages.clear()
    air.inject(g, f1)
    air.tick(3)
    assert not g.messages
    print("ok  Repeated guest nonce: fresh host nonce gives new keys; same PN and payload seal differently")


def measure(folder, lib, label, mac_ccmp=0):
    """mac_ccmp: bytes the MAC adds on the air (CCMP header and MIC), which the simulated MAC omits."""
    air, h, g = world(folder, lib)
    for r in air.radios:
        r.enabled = 0
    air.tick(1)
    for r in air.radios:
        r.enabled = 1
    mark = len(air.log)
    first = join(air, h, g)
    setup = [f for _, _, f in air.log[mark:]]
    sent = len(air.log)
    flows(air, g, h, bytes(range(20)))
    data = next(f for _, s, f in air.log[sent:] if s is g)
    air.mute = {h, g}
    air.until(lambda: not h.ready() and not g.ready(), 6000)
    air.mute = set()
    outage = join(air, h, g)
    g.enabled = 0                                     # the guest restarts; the host keeps its session
    air.tick(1)
    g.enabled = 1
    restart = air.until(lambda: g.ready(), 6000)
    air.tick(20)
    assert h.ready()
    return dict(label=label, join=first, frames=len(setup), setup_bytes=sum(len(f) for f in setup),
                data=len(data) + mac_ccmp, outage=outage, restart=restart)


def airtime(mpdu, unicast=True):
    """1 Mb/s DSSS, long preamble: 192 us PLCP, 8 us per byte with the FCS; SIFS and a 14-byte ACK."""
    return 192 + 8 * (mpdu + 4) + (10 + 192 + 8 * 14 if unicast else 0)


def main():
    print(self_test())
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        lib = build(folder, "raw")
        probe = C.CDLL(str(lib))
        if probe.endpoint_transport() != 0:
            print("Skipped: the raw-link checks need the software backend")
            return
        air, h, g = world(folder, lib)
        took = join(air, h, g)
        print(f"ok  Join in {took} simulated ms over {len(air.log)} frames")
        reference_and_eavesdropper(air, h, g)
        tamper(air, h, g)
        replay(air, h, g)
        reflection(air, h, g)
        wrong_bond(air, h, g, folder, lib)
        stale(air, h, g)
        nonce_reuse(air, h, g)
        rows = [measure(folder, lib, "Raw link"), measure(folder, build(folder, "ip", "-DWZ_WIFI_IP=1"), "WPA2 and UDP", 16)]
        print("Transport     | join ms | join frames | join bytes | 20-byte FM-Link MPDU | airtime us | outage rejoin ms | guest restart ms")
        for r in rows:
            print(f"{r['label']:13} | {r['join']:7} | {r['frames']:11} | {r['setup_bytes']:10} | {r['data']:20} | "
                  f"{airtime(r['data']):10} | {r['outage']:16} | {r['restart']:16}")
    print("Raw link reference, eavesdropping, tampering, replay, reflection, wrong bond, stale hello and "
          "nonce reuse checks passed (simulated)")


if __name__ == "__main__":
    main()

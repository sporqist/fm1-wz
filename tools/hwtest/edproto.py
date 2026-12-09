# SPDX-License-Identifier: GPL-3.0-only
"""The editor protocol's frames and fields (web/EDITOR_PROTOCOL.md), just what the hardware tests use: INFO, SELECT,
DUMP, STEPS_GET, LOCKS_GET, CUE, BACKUP_LIST, BACKUP_GET and RESTORE. No device access here: bytes in, bytes out.

    request  F0 7D 48 54 <cmd> <seq> <args> F7
    reply    F0 7D 48 54 <cmd> <seq> <rc> <fields> F7        rc != 0: <rc> <detail> <message> 00
    push     F0 7D 48 54 <cmd> 7F <fields> F7

SAVE is deliberately not here: no hardware test ever writes a slot except by RESTORE of slot C's own backup."""
import zlib
from collections import namedtuple

HDR = (0x7D, 0x48, 0x54)
INFO, PAGES, DESC, GET, SET, DUMP, SELECT, WATCH = 1, 2, 3, 4, 5, 6, 7, 8
STEPS_GET, LOCKS_GET, CUE = 11, 13, 15
BACKUP_LIST, BACKUP_GET, RESTORE = 17, 18, 19
NONE7 = 0x7F
SLOT_C = 2
RC_NAMES = {0: "OK", 1: "BAD", 2: "REFUSED", 3: "STOP", 4: "FLASH", 5: "STALE", 6: "BUSY"}

EdReply = namedtuple("EdReply", "cmd seq rc detail msg body")


def frame(cmd, seq, args=b""):
    assert 0 <= seq <= 126 and all(0 <= b < 128 for b in args), (cmd, seq, bytes(args))
    return bytes([0xF0, *HDR, cmd, seq]) + bytes(args) + b"\xF7"


def parse(sysex):
    """an editor reply or push, else None (a diagnostics / remote answer, another maker's SysEx, a short frame)"""
    s = bytes(sysex)
    if len(s) < 7 or s[0] != 0xF0 or s[-1] != 0xF7 or tuple(s[1:4]) != HDR:
        return None
    cmd, seq = s[4], s[5]
    if seq == 0x7F:
        return EdReply(cmd, seq, None, None, "", s[6:-1])
    if len(s) < 8:
        return None
    rc = s[6]
    if rc:
        detail = s[7] if len(s) > 8 else 0
        return EdReply(cmd, seq, rc, detail, bytes(s[8:-1]).split(b"\0")[0].decode("ascii", "replace"), b"")
    return EdReply(cmd, seq, 0, None, "", s[7:-1])


# ---- field encoders
def u14(v):
    return [v & 0x7F, (v >> 7) & 0x7F]


def u35(v):
    return [(v >> (7 * i)) & 0x7F for i in range(5)]


def pack7(b):
    """groups of up to 7 bytes, each preceded by their top bits (upstream's ed_unpack7 format)"""
    out = []
    for i in range(0, len(b), 7):
        g = b[i:i + 7]
        out.append(sum(((x >> 7) & 1) << j for j, x in enumerate(g)))
        out += [x & 0x7F for x in g]
    return out


def unpack7(b):
    out = bytearray()
    for i in range(0, len(b), 8):
        g = b[i:i + 8]
        out += bytes(x | ((g[0] >> j) & 1) << 7 for j, x in enumerate(g[1:]))
    return bytes(out)


class Rd:
    """a reply body, read field by field; running off the end raises ValueError"""

    def __init__(self, b):
        self.b, self.i = bytes(b), 0

    def need(self, n):
        if self.i + n > len(self.b):
            raise ValueError(f"reply ends at {len(self.b)} B, wanted {n} more at {self.i}")

    def u7(self):
        self.need(1)
        self.i += 1
        return self.b[self.i - 1]

    def u14(self):
        self.need(2)
        self.i += 2
        return self.b[self.i - 2] | self.b[self.i - 1] << 7

    def v14(self):
        return self.u14() - 8192

    def u35(self):
        self.need(5)
        v = sum(self.b[self.i + k] << (7 * k) for k in range(5))
        self.i += 5
        return v

    def str(self):
        j = self.b.find(0, self.i)
        if j < 0:
            raise ValueError("unterminated string")
        s = self.b[self.i:j].decode("ascii", "replace")
        self.i = j + 1
        return s

    def raw(self, n):
        self.need(n)
        self.i += n
        return self.b[self.i - n:self.i]

    def rest(self):
        r = self.b[self.i:]
        self.i = len(self.b)
        return r


# ---- the state block (section 3)
STATE_FIELDS = ("playing", "slot", "var", "qslot", "qvar", "sel", "flags", "used", "dirty")


def read_state(r):
    st = {k: r.u7() for k in STATE_FIELDS}
    st["vmask"] = [r.u14() for _ in range(4)]
    st["restoring"] = bool(st["flags"] & 1)
    st["song"] = bool(st["flags"] & 2)
    st["noflash"] = bool(st["flags"] & 4)
    return st


def parse_info(body):
    r = Rd(body)
    d = {"magic": r.str(), "firmware": r.str(), "major": r.u7(), "minor": r.u7(), "caps": r.u14(), "ntrk": r.u7(),
         "nstep": r.u7(), "pcount": r.u7(), "gcount": r.u7(), "nmodels": r.u7(), "nfact": r.u14(),
         "nuser": r.u14(), "nbanks": r.u7(), "nslot": r.u7(), "nvar": r.u7(), "maxreq": r.u14(), "ble": r.u7()}
    d["state"] = read_state(r)
    return d


# the fields that must agree between two units that are to share a session; state is not one of them
INFO_SAME = ("magic", "firmware", "major", "minor", "caps", "ntrk", "nstep", "pcount", "gcount", "nmodels", "nfact",
             "nuser", "nbanks", "nslot", "nvar", "ble")


def parse_cue(body):
    r = Rd(body)
    return {"kind": r.u7(), "n": r.u7(), "state": read_state(r)}


def parse_select(body):
    return Rd(body).u7()


def parse_dump(body):
    """DUMP: track, model, preset, edited, the track's knobs (v14) and the globals"""
    r = Rd(body)
    d = {"track": r.u7(), "model": r.u7(), "preset": r.u14(), "edited": r.u7()}
    d["knobs"] = [r.v14() for _ in range(r.u7())]
    d["globals"] = [r.v14() for _ in range(r.u7())]
    return d


def parse_steps(body):
    r = Rd(body)
    d = {"slot": r.u7(), "var": r.u7(), "track": r.u7(), "used": r.u7(), "live": r.u7(),
         "timing": [r.u7() for _ in range(4)]}
    d["steps"] = [(r.u7(), r.u7(), r.u7()) for _ in range(64)]          # flags, cond, note
    d["nudge"] = [r.u7() - 64 for _ in range(64)] if len(r.b) - r.i >= 64 else None
    d["on"] = [i for i, s in enumerate(d["steps"]) if s[0] & 1]
    return d


def parse_locks(body):
    r = Rd(body)
    d = {"slot": r.u7(), "track": r.u7(), "total": r.u14(), "first": r.u14()}
    d["events"] = [(r.u7(), r.u7(), r.u7(), r.v14()) for _ in range(r.u7())]   # step, param, kind, value
    return d


BackupEntry = namedtuple("BackupEntry", "obj present size crc seq flags")


def parse_backup_list(body):
    r = Rd(body)
    out = {}
    for _ in range(r.u7()):
        e = BackupEntry(r.u7(), r.u7(), r.u14(), r.u35(), r.u35(), r.u7())
        out[e.obj] = e
    return out


def backup_flags(f):
    return [n for b, n in ((1, "UNSAVED"), (2, "LOST"), (4, "OLD")) if f & b]


def parse_backup_piece(body):
    r = Rd(body)
    d = {"obj": r.u7(), "offset": r.u14(), "len": r.u14()}
    d["data"] = unpack7(r.rest())[:d["len"]]
    return d


# ---- requests
def req_cue(kind, n):
    return CUE, bytes([kind, n])


def req_dump(track=NONE7):
    return DUMP, bytes([track])


def req_select(track=NONE7):
    return SELECT, bytes([track])


def req_steps(slot=NONE7, var=0, track=0):
    return STEPS_GET, bytes([slot, var, track])


def req_locks(track, first=0, slot=NONE7):
    return LOCKS_GET, bytes([slot, track] + u14(first))


def req_backup_get(obj, offset, seq):
    return BACKUP_GET, bytes([obj] + u14(offset) + u35(seq))


def objs_of_slot(s):
    """a project slot's backup objects: the record, the lock bank, the variations"""
    return (1 + s, 5 + s, 9 + s)


def restore_requests(slot, parts):
    """the RESTORE BEGIN, DATA ... and COMMIT payloads for a project slot from its three objects (EDITOR_PROTOCOL 2.6);
    a part that is b'' is absent (size 0). The first four bytes of the record are its magic."""
    rec = parts[0]
    if len(rec) < 4:
        raise ValueError("a project restore needs the record")
    magic = int.from_bytes(rec[:4], "little")
    begin = [0, 1, slot] + u35(magic)
    for p in parts:
        begin += u14(len(p)) + u35(zlib.crc32(p) if p else 0)
    reqs = [(RESTORE, bytes(begin))]
    for k, p in enumerate(parts):
        for off in range(0, len(p), 256):
            reqs.append((RESTORE, bytes([1, k] + u14(off) + pack7(p[off:off + 256]))))
    reqs.append((RESTORE, bytes([2])))
    return reqs

# SPDX-License-Identifier: GPL-3.0-only
"""Replay a synthetic eight-track project on fm1-live's virtual USB bus."""
from hashlib import sha256
import os
import re
import subprocess
import zlib

HEADER = bytes.fromhex("f0 7d 48 54")
PANEL = ("1700:PLAY,1820:PLAY^,2750:PLAY,2870:PLAY^,3150:SAVE,3270:SAVE^,"
         "3450:e5:+1,3700:e5:+1")


def requests():
    # web/EDITOR_PROTOCOL.md §§2.4–2.5. Start from the emulator's empty flash.
    for track in range(8):
        yield 1220 + track * 40, 12, [127, 0, track, track, 1, 1, 0, 60 + track]
    yield 1550, 8, [1]  # WATCH the start, stop, and slot change
    yield 4100, 17, []
    for index in range(15):
        yield 4200 + index * 55, 18, [1, 0, index * 2, 1, 0, 0, 0, 0]


def unpack(data):
    if len(data) % 8 == 1 or any(x > 127 for x in data):
        raise ValueError("bad SysEx pack7 group")
    return bytes(b | (((data[i] >> j) & 1) << 7)
                 for i in range(0, len(data), 8) for j, b in enumerate(data[i + 1:i + 8]))


def decode(trace):
    states, times, replies = [], [], []
    for ms, text in re.findall(rb"\[\s*(\d+) ms\] usb in:\s+([0-9a-fA-F ]+)", trace):
        packet = bytes.fromhex(text.decode())
        if not packet.startswith(HEADER):
            continue
        if packet[-1] != 247:
            raise ValueError("truncated editor reply")
        if packet[4:6] == b"\x41\x7f":
            states.append(packet[6:-1])
            times.append(int(ms))
        elif packet[5] != 127:
            replies.append(packet[4:-1])
    if [(s[0], s[1]) for s in states] != [(1, 127), (0, 127), (0, 0)]:
        raise ValueError(f"unexpected transport/slot transitions {states!r}")
    if [r[:3] for r in replies] != [bytes((cmd, seq, 0))
                                   for seq, (_, cmd, _) in enumerate(requests(), 1)]:
        raise ValueError("missing, rejected or out-of-order editor reply")
    entry = replies[9][4 + 15:4 + 30]  # object 1, after the count and user bank
    if entry[:4] != bytes((1, 1, 0, 30)):
        raise ValueError("expected a 3840-byte slot A record")
    crc = sum(x << (7 * i) for i, x in enumerate(entry[4:9]))
    record = bytearray()
    for index, reply in enumerate(replies[10:]):
        if reply[3:8] != bytes((1, 0, index * 2, 0, 2)):
            raise ValueError("unexpected project piece")
        record.extend(unpack(reply[8:]))
    if len(record) != 3840 or record[:4] != b"FDRG" or zlib.crc32(record) != crc:
        raise ValueError("incorrect project size, format or CRC")
    for track in range(8):
        offset = 94 + 394 * track + 138 + 4 * track
        if record[offset:offset + 3] != bytes((1, 0, track)):
            raise ValueError(f"missing sequencer edit on track {track + 1}")
    return bytes(record), dict(project_sha256=sha256(record).hexdigest(),
                               states=[s.hex() for s in states], transition_ms=times)


def replay(exe, package, folder):
    (folder / "work").mkdir(parents=True)
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("FM1_")}
    sends = [f"{ms}:" + (HEADER + bytes([cmd, seq, *args, 247])).hex()
             for seq, (ms, cmd, args) in enumerate(requests(), 1)]
    env.update(FM1_BENCH_KEYS=PANEL, FM1_USB_SEND=";".join(sends))
    result = subprocess.run([exe, "--fwsc", package, "--mhz", "240", "--shot", "5150",
                             "--lcd-only", "--usb", "--record", "-"], cwd=folder, env=env, check=True,
                            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=120)
    (folder / "trace.log").write_bytes(result.stderr)
    record, info = decode(result.stderr)
    raw = (folder / "work/audio.raw").read_bytes()
    if not any(raw):
        raise ValueError("silent edited pattern")
    info["pcm_sha256"] = sha256(raw).hexdigest()
    (folder / "slot-a.bin").write_bytes(record)
    return info

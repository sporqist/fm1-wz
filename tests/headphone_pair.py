#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Decode the local full-bandwidth output of two independent FM-1 headset encoders."""
import ctypes as C
import math
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PCM = C.c_int16 * (2 * 15 * 128)
LEADER = (330, 9900)
FOLLOWER = (1650, 11100)


def compile_pair(folder):
    cc = os.environ.get("CC", "cc")
    lib = folder / "endpoint.so"
    subprocess.run([cc, "-O2", "-fPIC", "-shared", "-Wl,-Bsymbolic",
                    "-Ifirmware/third_party/libsbc/include", "tests/headphone_endpoint.c",
                    "firmware/third_party/libsbc/src/sbc.c", "firmware/third_party/libsbc/src/bits.c",
                    "-o", lib], cwd=ROOT, check=True)
    test = folder / "gatt"
    subprocess.run([cc, "tests/ble/ble_gatt_test.c", "-o", test], cwd=ROOT, check=True)
    subprocess.run([test], check=True)
    second = folder / "endpoint-copy.so"
    shutil.copyfile(lib, second)
    return C.CDLL(str(lib)), C.CDLL(str(second))


def listen(endpoint):
    pcm = PCM()
    while n := endpoint.endpoint_listen(pcm):
        yield from pcm[:2*n]


def assert_mix(pcm, rate, tones):
    # Inspect the actual SBC output at each receiver. Ignore startup filter delay.
    frames = len(pcm) // 2
    assert frames > rate / 6, (frames, rate)
    sample_count = min(frames - 768, rate // 8)
    for ch in (0, 1):
        samples = pcm[-2*sample_count+ch::2]
        def magnitude(hz):
            step = 2 * math.pi * hz / rate
            re = sum(x * math.cos(i*step) for i, x in enumerate(samples))
            im = sum(x * math.sin(i*step) for i, x in enumerate(samples))
            return math.hypot(re, im) / len(samples)
        wanted = magnitude(tones[ch])
        assert wanted > 2800, (ch, tones, wanted)
        for hz in LEADER + FOLLOWER:
            if hz != tones[ch]:
                assert magnitude(hz) < wanted * .08, (ch, tones, hz)


def run(leader, follower, service=None):
    rates = (44100, 48000)
    devices = (leader, follower)
    def render(active):
        result = [[], []]
        for tick in range(120):
            if service:
                service()
            for i, (device, tones) in enumerate(zip(devices, (LEADER, FOLLOWER))):
                samples = (C.c_int32 * 294)(*(round(12000 * math.sin(2 * math.pi * hz *
                          (tick * 147 + j) / 44100)) for j in range(147) for hz in tones))
                device.headphone_audio_tap(samples, 147)
                device.headphone_audio_service()
                result[i].extend(listen(device))
        for i, (enabled, pcm) in enumerate(zip(active, result)):
            if enabled:
                assert_mix(pcm, rates[i], (LEADER, FOLLOWER)[i])
            else:
                assert not pcm
    for device, rate in zip(devices, rates):
        device.endpoint_headset(rate)
    render((True, True))
    leader.endpoint_headset(0)
    render((False, True))
    leader.endpoint_headset(44100)
    follower.endpoint_headset(0)
    render((True, False))
    follower.endpoint_headset(48000)
    render((True, True))
    print("Both local stereo mixes retain content above 7.35 kHz; independent A2DP reconnect passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        run(*compile_pair(Path(temp)))

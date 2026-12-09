"""Raw link diagnostics (WZ_LINK_DIAG=1) on simulated radios: tools/linkdiag.py's framing against the update
protocol's handshake, and the counters, registers and frame snapshots wz_link_diag() reports for a session join,
an RX filter override and frames the link refuses. No MAC, radio or FM-1 is involved."""
import ctypes as C
from pathlib import Path
import struct
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / "tools"))
import linkdiag  # noqa: E402
import rawlink  # noqa: E402

WR = C.CFUNCTYPE(None, C.c_uint, C.c_uint)


def diag(radio, arg=b""):
    out = (C.c_uint8 * 700)()
    n = radio.lib.wz_link_diag(out, len(out), arg, len(arg))
    assert n == 316 + 8 * 36 + 2 + 72, n
    body = bytes(out[:n])
    # the answer as editor.c frames it, through the script's own parser
    sysex = linkdiag.frame(linkdiag.CMD, body)
    assert linkdiag.answer(sysex) == body
    return linkdiag.decode(body)


def raw(radio):
    out = (C.c_uint8 * 700)()
    return bytes(out[:radio.lib.wz_link_diag(out, len(out), b"", 0)])


def main():
    # the identity handshake the installer sends (tools/fm1_install.py HS_QUERY) and the diagnostics query beside it
    assert linkdiag.frame(0x11) == bytes.fromhex("f0003245000000407ff7")
    assert linkdiag.query() == bytes.fromhex("f0003249000000407ff7")
    assert linkdiag.unpack7(linkdiag.pack7(bytes(range(256)))) [:256] == bytes(range(256))
    assert linkdiag.answer(linkdiag.query()[:-2] + b"\x00\xf7") is None       # bad checksum
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        lib = rawlink.build(folder, "diag", "-DWZ_LINK_DIAG=1")
        air, h, g = rawlink.world(folder, lib)
        writes = []
        hook = WR(lambda r, v: writes.append((r, v)))
        h.lib.endpoint_mac_wr(hook)
        rawlink.join(air, h, g)
        rawlink.flows(air, g, h)
        air.tick(500)
        hd, gd = diag(h), diag(g)
        for d, other, role in ((hd, gd, 2), (gd, hd, 1)):
            assert d["role"] == role and d["connected"] and d["keyed"] and not d["pairing"], d
            assert d["flags"] & 1 and d["flags"] & 16 and d["peer"] == other["mac"], d
            assert d["rx"] >= d["to_us"] + d["bcast"] and d["to_us"] > 0 and d["rx_t9"] > 0, d
            assert d["tx_t9"] > 0 and d["tx_ucast"] >= d["tx_t9"] and d["passes"] > 0 and not d["rx_err"], d
            assert d["frames"] and all(f["len"] > 24 for f in d["frames"]), d
            assert d["tx_ok"] > 0                     # the simulated MAC's TX_STA_CNT1, summed
            assert "pass_gap_ms" in d and d["tx_back_to_back"] <= d["tx_ucast"] + d["tx_bcast"], d
        assert hd["rx_t6"] > 0 and hd["tx_t7"] > 0 and gd["rx_t7"] > 0 and gd["tx_t6"] > 0 and hd["rx_t8"] > 0
        assert gd["rx_t9"] >= hd["tx_t9"] - 1 and hd["rx_t9"] >= gd["tx_t9"] - 1
        assert linkdiag.frame_str(gd["frames"][-1], gd["now"]).endswith("sealed")
        # a burst from other networks: up to RX_BURST frames a pass (flags bit 2: more than one)
        before = diag(h)
        for _ in range(20):
            air.inject(h, b"\x80\x00" + bytes(22) + bytes(40))
        h.lib.endpoint_tick(air.now + 1, 1, 1)
        after = diag(h)
        assert after["rx"] - before["rx"] == (8 if before["flags"] & 2 else 1), (before["rx"], after["rx"])
        assert after["not_data"] - before["not_data"] == after["rx"] - before["rx"]
        air.until(lambda: not h.frames, 100)
        # refused frames: another BSSID, our own address, unicast to someone else
        base = bytearray(air.log[-1][2])
        for change, counter in ((lambda f: f.__setitem__(slice(16, 22), b"\x02" * 6), "not_wild_bssid"),
                                (lambda f: f.__setitem__(slice(10, 16), bytes.fromhex(hd["mac"].replace(":", ""))),
                                 "self"),
                                (lambda f: f.__setitem__(slice(4, 10), b"\x02\x99\x99\x99\x99\x99"), "other_ucast"),
                                (lambda f: f.__setitem__(0, 0x80), "not_data")):
            f = bytearray(base)
            change(f)
            before = diag(h)[counter]
            air.inject(h, f)
            air.tick(2)
            assert diag(h)[counter] == before + 1, counter
        # the RX filter override: written at once and after a role change, 0 restores the link's own
        writes.clear()
        d = diag(h, bytes([1]) + (0x17F93).to_bytes(4, "little"))
        assert d["filter_override"] == 0x17F93 and d["flags"] & 8 and (0x1400, 0x17F93) in writes, writes
        writes.clear()
        h.enabled = 0
        air.tick(5)
        h.enabled = 1
        air.tick(5)
        assert [v for r, v in writes if r == 0x1400][-1] == 0x17F93, writes
        writes.clear()
        d = diag(h, bytes([1, 0, 0, 0, 0]))
        assert not d["filter_override"] and (0x1400, 0x17F97) in writes, writes
        print("ok  Diagnostics: query framing, session counters by type and direction, MAC counters, refused-frame "
              "reasons, frame snapshots and the RX filter override")
        text = linkdiag.table([type("U", (), {"name": "host", "prev": None})(),
                               type("U", (), {"name": "guest", "prev": None})()], {"host": hd, "guest": gd})
        assert "sealed" in text and "RX to us" in text   # (the simulated MAC reads its address registers as 0)
        assert "TX DMA wait us" in text and "phones" in text
        # the headphone section editor.c appends (ed_diag_phones), decoded with deltas and a verdict
        names = linkdiag.PHONES
        def phones(**v):
            words = [v.get(k, 0) for k in names]
            words[names.index("rssi")] &= 0xFFFFFFFF
            return bytes([ord("H"), 4 * len(names) + 16]) + struct.pack(f"<{len(names)}I", *words) +                 b"STREAMING".ljust(16, b"\0")
        p0 = linkdiag.decode(raw(h) + phones(hp_now=1000, active=1, hz=44100, packets=100, drops=0, full=0,
                                              dma_late=3, halves=172, rssi=-60, pull_ms=5))
        p1 = linkdiag.decode(raw(h) + phones(hp_now=2000, active=1, hz=44100, packets=186, drops=512, full=4,
                                              dma_late=5, halves=344, rssi=-60, pull_ms=420, mix_q_us=5300))
        assert p1["phones"]["rssi"] == -60 and p1["phones"]["label"] == "STREAMING"
        verdict = dict(linkdiag.phones_rows(p1, p0))
        assert "+86/s" in verdict["packets pulled"] and "SINK/RADIO" in verdict["phones hint"], verdict
        assert "CPU: audio render" in verdict["phones hint"], verdict
        # hp-dropout: the longest run's time split, and the controller's view at an "ACL already exists"
        p2 = linkdiag.decode(raw(h) + phones(hp_now=3000, active=1, hz=44100, run_us=450000, run_what=3,
                                              run_share=200 | 40 << 12 | 600 << 22,
                                              hp_fail=0x30B | (0x8000 | 0x100 | 0x08 | 1 << 9 | 0x800) << 16))
        rows2 = dict(linkdiag.phones_rows(p2, p1))
        assert rows2["  its time"].startswith("audio ISR 200 ms, encoder 40 ms, the rest 210 ms") and \
            "600 messages taken  -> a message chain" in rows2["  its time"], rows2
        assert rows2["phones last failure"].startswith("connect 0x0b"), rows2
        assert rows2["phones 0x0b link"] == "controller link, flags 0x08 DETACHING, detach step 1, a handle", rows2
        p3 = linkdiag.decode(raw(h) + phones(hp_now=3000, active=1, hz=44100, run_us=400000, run_what=3,
                                              run_share=330 | 40 << 12 | 3 << 22, hp_fail=0x30B | 0x8000 << 16))
        rows3 = dict(linkdiag.phones_rows(p3, p1))
        assert rows3["  its time"].endswith("-> starved by the interrupts"), rows3
        assert rows3["phones 0x0b link"].startswith("no controller link"), rows3
        # the reset section editor.c appends after it (ed_diag_reset): a watchdog restart and its record
        words = [4, 0, 9, 7, 3, 1, 5000, 9, 2, 0, 0x2012345, 4990, 0x4D, 1 | 5 << 8 | 3 << 16 | 4 << 24, 0x2034567,
                 19400 | 2 << 16, 12000]
        r = linkdiag.decode(raw(h) + bytes([ord("R"), 4 * len(words)]) + struct.pack(f"<{len(words)}I", *words))
        assert r["reset"]["wdt_pc"] == 0x2012345 and r["reset"]["boots"] == 9
        rows = dict(linkdiag.rows(r, None))
        assert "WATCHDOG" in rows["last reset"] and "pc 0x2012345" in rows["watchdog record"], rows
        assert rows["BT library fault"] == ("library assert in task 5 at pc 0x2034567 (the previous run); heap then "
                                            "19400 B, 2 refused") and rows["BT heap high / refused"].startswith("12000 B / 0")
        old = linkdiag.decode(raw(h) + bytes([ord("R"), 4 * 13]) + struct.pack("<13I", *words[:13]))   # (an older build)
        assert "BT library fault" not in dict(linkdiag.rows(old, None))
        # without the 'R' section the table says so instead of leaving the rows out
        assert dict(linkdiag.rows(p1, p0))["last reset"] == "reset record missing"
        assert "reset record missing" in linkdiag.table([type("U", (), {"name": "host", "prev": None})()], {"host": p1})
        # the reply's whole length as editor.c sizes it (ed_diag: WZ_LINK_DIAG_BYTES, then 'H', then 'R')
        full = raw(h) + phones(hp_now=1) + bytes([ord("R"), 4 * len(words)]) + struct.pack(f"<{len(words)}I", *words)
        assert len(raw(h)) == 678 and len(full) == 678 + 2 + 4 * len(names) + 16 + 2 + 4 * 17, len(full)
        d = linkdiag.decode(full)
        assert "tx_stale_done" in d and "phones" in d and d["reset"]["boots"] == 9, sorted(d)
        if "-v" in sys.argv:
            print(text)
    print("Raw link diagnostics passed")


if __name__ == "__main__":
    main()

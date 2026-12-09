#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Raw Wi-Fi link diagnostics: poll FM-1s running a WZ_LINK_DIAG=1 Wi-Fi build over USB-MIDI and print their link
state side by side (docs/experiments/raw-link.md, "Diagnostics build").

The query is the update protocol's framing (ota.c) with command 0x12, next to its handshake 0x11:
    F0 pack7(00 59 12 len24 [01 filter32] chk) F7      chk = ~(sum of the body bytes) & 0xFF
With no body it only reads; with 01 and a little-endian RX filter value the unit also writes that value to the MAC's
RX filter (0x1400) now and after every role change, until it powers off (0 = the link's own filter again). The answer
uses the same framing and command; its body is wz_link_diag()'s (firmware/src/wifi/wz_link_diag.c), then the
headphone stream's section ('H', editor.c ed_diag_phones: the console's `phones stats`).

    python linkdiag.py                       every unit whose port name has Hortator / WZ FM-1, once a second
    python linkdiag.py --list                the MIDI ports
    python linkdiag.py --ports "Hortator 0" "2 - Hortator 1"
    python linkdiag.py --filter 0x17F93      also set the RX filter on every unit (here: keep unicast to others)
    python linkdiag.py --filter default      back to the link's own filter
    python linkdiag.py --once --log run.jsonl

Uses python-rtmidi when it is installed (pip install python-rtmidi), else Windows' winmm through ctypes.
Every answer is also appended, with its raw bytes, to --log (default linkdiag-<time>.jsonl in the current folder).
Only reads the units, except --filter. Never sends anything else."""
import argparse
import ctypes
import json
import os
import re
import struct
import sys
import threading
import time

CMD = 0x12
MATCH = ("hortator", "wz fm-1", "fm-1")


# ---- framing (ota.c ota_pack7 / ota_unpack7: 8-to-7, LSB first)
def pack7(data):
    acc = nb = 0
    out = bytearray()
    for b in data:
        acc |= b << nb
        nb += 8
        while nb >= 7:
            out.append(acc & 0x7F)
            acc >>= 7
            nb -= 7
    if nb:
        out.append(acc & 0x7F)
    return bytes(out)


def unpack7(data):
    acc = nb = 0
    out = bytearray()
    for b in data:
        acc |= (b & 0x7F) << nb
        nb += 7
        if nb >= 8:
            out.append(acc & 0xFF)
            acc >>= 8
            nb -= 8
    return bytes(out)


def frame(cmd, body=b""):
    msg = bytes([0x00, 0x59, cmd]) + len(body).to_bytes(3, "little") + body + bytes([~sum(body) & 0xFF])
    return bytes([0xF0]) + pack7(msg) + bytes([0xF7])


def query(filter_value=None):
    return frame(CMD, b"" if filter_value is None else bytes([1]) + filter_value.to_bytes(4, "little"))


def answer(sysex):
    """the body of a 0x12 answer, else None"""
    if len(sysex) < 3 or sysex[0] != 0xF0 or sysex[-1] != 0xF7:
        return None
    m = unpack7(sysex[1:-1])
    if len(m) < 7 or m[0] != 0 or m[1] != 0x59 or m[2] != CMD:
        return None
    n = int.from_bytes(m[3:6], "little")
    if len(m) < n + 7:
        return None
    body = m[6:6 + n]
    if (~sum(body) & 0xFF) != m[6 + n]:
        return None
    return body


# ---- the body (wz_link_diag.c, version 1)
REGS = ("MAC_SYS_CTRL", "MAC_ADDR_DW0", "MAC_ADDR_DW1", "MAC_BSSID_DW0", "MAC_BSSID_DW1", "MAX_LEN_CFG",
        "RX_FILTR_CFG", "AUTO_RSP_CFG", "TX_RTY_CFG", "WL_EN", "WIFI_CHAN")
MACC = ("crc_err", "phy_err", "false_cca", "plcp_err", "rx_dup", "rx_overflow", "tx_fail", "tx_beacon", "tx_ok",
        "tx_retry")
FIFO = ("fifo_n", "fifo_ok", "fifo_ackreq", "fifo_ackreq_ok", "fifo_last")
COUNTERS = ("passes", "rx", "rx_err", "rx_short", "backlog",
            "not_data", "hdr_flags", "not_wild_bssid", "group_src", "self", "other_ucast",
            "bcast", "to_us", "pair_role", "pair_peer", "unseal_fail",
            "tx_bcast", "tx_ucast", "tx_err") + \
    tuple(f"rx_t{i}" for i in range(10)) + ("rx_tother",) + tuple(f"tx_t{i}" for i in range(10)) + ("tx_tother",)
RING, SNAP = 8, 28
PHONES = ("hp_now", "hz", "frame_b", "pcm_f", "sbc_b", "pcm_max", "sbc_max", "drops", "full", "early", "source",
          "age_ms", "pull_ms", "pull_max_ms", "gap_ms", "encode_us", "prev_drops", "prev_full", "prev_pull_ms",
          "radio_ms", "starts", "dma_late", "dma_gap_us", "mix_us", "mix_q_us", "cpu_q8", "halves", "packets",
          "active", "rssi", "extra_start",
          # appended (hpfix): the rate match and whole-packet discards, then the BR/EDR power level
          "bitpool", "bitpool_min", "low_frames", "shed", "shed_events", "drop_events", "queue_ms",
          "queue_max_ms", "tx_level",
          # appended (hp-reconnect, headphone_radio.h hp_diag): why the remembered headset does not come back
          "hp_fail", "hp_fails", "hp_disc", "hp_key", "hp_retry_ms", "hp_next_ms", "hp_state", "hp_state_ms",
          "hp_store",
          # appended (hp-swi, headphone_audio.h hp_swi_diag): the encoder in its software interrupt
          "swi_runs", "swi_us_max", "swi_main", "swi_deferred", "send_gap_ms",
          # the longest single SDK task run or inline timer since the previous query (ble.c hp_run_diag)
          "run_us", "run_what", "run_fn", "run_pc",
          # hp-dropout: where that run's time went (audio ISR ms | encoder interrupt ms << 12 | messages << 22)
          "run_share")
HP_STATES = ("STARTING", "IDLE", "INQUIRY", "CHOOSING", "CONNECTING", "OPENING", "STREAMING", "STOPPING", "FAILED",
             "UNAVAILABLE", "PAIR_FOUND", "PAIR_DRAINING")
HP_FAILS = {0xF001: "page refused by the SDK", 0xF002: "page timed out (no HCI answer in 20 s)",
            0xF003: "audio did not start", 0xF004: "profiles closed while opening",
            0xF005: "queued request dropped (cancel timed out)",
            0xF006: "stale link: the SDK lists an ACL that answered no disconnect"}
HCI_STATUS = {0x02: "unknown connection", 0x04: "page timeout", 0x05: "authentication failure",
              0x06: "PIN or key missing", 0x08: "connection timeout", 0x0B: "ACL already exists",
              0x0D: "limited resources (buds busy)", 0x13: "remote user terminated", 0x15: "remote power off",
              0x16: "terminated by local host", 0x18: "pairing not allowed", 0x22: "LMP response timeout"}
HCI_EVENT = {0x03: "connect", 0x05: "disconnect", 0x6D: "conn delete"}


def hp_code(v):
    """hp_fail / hp_disc: HCI event << 8 | status, or one of HP_FAILS"""
    v &= 0xFFFF
    if not v:
        return "-"
    if v in HP_FAILS:
        return f"{v:#x} {HP_FAILS[v]}"
    ev, st = v >> 8, v & 255
    return f"{HCI_EVENT.get(ev, hex(ev))} {st:#04x} {HCI_STATUS.get(st, '')}".rstrip()


def hp_dup(v, key):
    """hp_fail bits 16-31: the controller's record of the target at the last "ACL already exists" (hp-dropout);
    hp_key bits 16-23: that record's detach reason (hp-reconnect2, 0 in older builds)"""
    d, reason = v >> 16, (key >> 16) & 255
    if not d & 0x8000:
        return []
    if not d & 0x100:
        what = "no controller link (the duplicate is the host's)"
    else:
        what = (f"controller link, flags {d & 255:#04x}" + (" DETACHING" if d & 8 else "") +
                f", detach step {(d >> 9) & 3}, " + ("a handle" if d & 0x800 else "no handle") +
                (f", reason {reason:#04x} {HCI_STATUS.get(reason, '')}".rstrip() if reason else ""))
    return [("phones 0x0b link", what)]


def hp_stall(p):
    """hp-reconnect2: stuck detaches of the target's controller link (headphone_radio.c bound_detach), zeros included
    (always 0 in builds before hpfix3)"""
    forced, ended, v = (p["hp_fails"] >> 8) & 255, p["hp_key"] >> 24, p["hp_disc"] >> 16
    rows = [("phones stuck detach", f"{ended} ended by a re-check, {forced} forced (supervision timeout)")]
    if v & 0x8000:
        what = [f"reason {v & 255:#04x} {HCI_STATUS.get(v & 255, '')}".rstrip(), f"detach step {(v >> 8) & 3}"]
        what += [t for bit, t in ((10, "supervision disarmed"), (11, "an ACL-U packet the host never freed"),
                                  (12, "an ACL-U packet never handed over"), (13, "receive queue busy"),
                                  (14, "transmit queues busy")) if v >> bit & 1]
        rows.append(("phones last forced", ", ".join(what)))
    return rows


def hp_rows(p):
    """the reconnect record (hp-reconnect builds)"""
    if "hp_store" not in p:
        return []
    k, s, st = p["hp_key"], p["hp_state"], p["hp_store"]
    nxt = "none" if p["hp_next_ms"] == 0xFFFFFFFF else f"in {p['hp_next_ms']} ms"
    state = HP_STATES[s & 255] if (s & 255) < len(HP_STATES) else s & 255
    return [
        ("phones last failure", f"{hp_code(p['hp_fail'])}  ({p['hp_fails'] & 0xFF} since last stream, "
                                f"{p['hp_fails'] >> 16} since boot)"),
        *hp_dup(p["hp_fail"], k),
        *hp_stall(p),
        ("phones page scan", ("on" if k & 8 else "off") + f"; links the headset opened to us {(k >> 4) & 15}"
                             " (hpfix4; up to 15; off and 0 in older builds)"),
        ("phones last disconnect", hp_code(p["hp_disc"])),
        ("phones key", ("remembered " if k & 1 else "nothing remembered ") +
                       ("key stored" if k & 2 else "NO KEY") + (" -> PAIR AGAIN" if k & 4 else "") +
                       (f"; erased during an attempt {(k >> 8) & 255}x" if (k >> 8) & 255 else "")),
        ("phones retry", f"retry_ms {p['hp_retry_ms']} next {nxt}; {state} for {p['hp_state_ms']} ms "
                         f"scan {(s >> 8) & 255} queued {(s >> 16) & 255} pairing {s >> 24}"),
        ("BT store", f"dirty {st & 255} ({'pending' if st & 255 == 1 else 'write failed' if st & 255 == 2 else 'saved'})"
                     f" copy {(st >> 8) & 255} failed writes {st >> 16}"),
    ]
XFIELDS = ("tx_stale_done", "tx_back_to_back", "tx_dma_us_min", "tx_dma_us_max", "pass_gap_ms", "rx_pending",
           # the transmit path (txfix builds; wz_wifi.c TXC_*)
           "txq_queued", "txq_busy", "txq_started", "txq_done", "txq_waited_room", "txq_abandoned", "txq_depth_max",
           "txq_cost_us_max", "txq_pcnt", "txq_sta", "txq_pbf",
           # relinkfix builds: txq_cost_us_max leaves out the audio ISR's time; the wall clock's maximum
           "txq_wall_us_max")
RESET = ("rst_p33", "rst_src", "boots", "prev_stage", "prev_page", "prev_home", "prev_frames", "wdt_boot",
         "wdt_op", "wdt_task", "wdt_pc", "wdt_frame", "wdt_con",
         # since 2026-12-08 (ble.c ble_fault_record): the BT libraries' last fault, kept over its reboot, and the heap
         "bt_fault", "bt_fault_pc", "bt_heap_fault", "bt_heap_now",
         # (ed_diag.c, crash record): the last CPU exception, kept over its reboot (fm1_irq.h fm1_crash)
         "cpu_count", "cpu_vec", "cpu_pc", "cpu_rets", "cpu_emu", "cpu_dbg", "cpu_sp", "cpu_uptime_ms",
         "cpu_etm0", "cpu_etm1", "cpu_etm2", "cpu_etm3",
         "cpu_psr_icfg",
         "vec_bad", "vec_first", "vec_val", "vec_prev", "vec_next", "vec_count", "ana0", "ana1", "ana2") + tuple(f"irqv{i}" for i in range(24))
# 'V' (vecfault-diag builds, firmware/src/vec_diag.c vd_words): the vector-fault record of the last exception (zeros when
# the stored one is not that exception's), then the live state; merged into the reset record as vd_*
VFIELDS = ("vd_count", "vd_vec63", "vd_cmp", "vd_bad1", "vd_exp1", "vd_bad2", "vd_exp2", "vd_sfc_us", "vd_sfc", "vd_wr_ms",
           "vd_radio", "vd_attach", "vd_attach_ms", "vd_icfg63", "vd_cache_con", "vd_sfc_con", "vd_axi_rd_inv",
           "vd_axi_wr_inv", "vd_c0_wr_err", "vd_prp_wr_err", "vd_prp_wr_id", "vd_uptime_ms",
           "vd_live_cmp", "vd_live_vec63", "vd_live_sfc_n", "vd_live_attach")
BT_FAULTS = {0: "none", 1: "library assert", 2: "library reset request", 3: "task stack overflow"}


def decode_v(data, reset):
    """the 'V' section's words into the reset record dict (vd_*)"""
    n = min(len(VFIELDS), len(data) // 4)
    reset.update(zip(VFIELDS, struct.unpack_from(f"<{n}I", data, 0)))
    return reset
HALF_US = 256 * 1000000 // 44100                     # one DAC half: the render's whole budget (5804 us)
ROLES = {0: "OFF", 1: "JOIN", 2: "HOST"}
SAS = {0: "OFF", 1: "SEARCH", 2: "LINK", 3: "CHECK", 4: "WAIT", 5: "DONE", 6: "FAIL"}
REASON = {0: "-", 1: "LOST", 2: "DECLINED", 3: "CANCELLED", 4: "MISMATCH", 5: "TIMEOUT"}
TYPES = {0: "ping", 4: "sas", 5: "announce", 6: "hello1", 7: "hello2", 8: "hello3", 9: "sealed"}
FILTER_BITS = ("crc", "phy", "not_to_me", "not_my_bssid", "ver", "mcast", "bcast", "dup", "cfend_ack", "cfend",
               "ack", "cts", "rts", "pspoll", "ba", "bar", "ctrl")


def mac_str(b):
    return ":".join(f"{x:02x}" for x in b)


def decode(body):
    if len(body) < 316 + RING * (8 + SNAP) or body[0] != 1:
        raise ValueError(f"unknown diagnostics body (version {body[0] if body else None}, {len(body)} bytes)")
    d = {"version": body[0], "flags": body[1], "role": body[2], "pairing": body[3], "connected": body[4],
         "keyed": body[5], "sas_state": body[6], "sas_reason": body[7], "sas_target": body[8],
         "sas_hosts": body[9], "have_pk": body[10], "hello_step": body[11], "burst_max": body[12],
         "channel": body[13], "rx_bytes": struct.unpack_from("<H", body, 14)[0],
         "mac": mac_str(body[16:22]), "peer": mac_str(body[22:28])}
    d["now"], d["since_rx"], d["since_start"], d["bad_word"], d["filter_override"] = struct.unpack_from("<5I", body, 28)
    d["regs"] = dict(zip(REGS, struct.unpack_from("<11I", body, 48)))
    d.update(zip(MACC, struct.unpack_from("<10I", body, 92)))
    d.update(zip(FIFO, struct.unpack_from("<5I", body, 132)))
    d.update(zip(COUNTERS, struct.unpack_from(f"<{len(COUNTERS)}I", body, 152)))
    frames = []
    for k in range(RING):
        at = 316 + k * (8 + SNAP)
        ms, length, rssi, wcid = struct.unpack_from("<IHbB", body, at)
        if length:
            frames.append({"ms": ms, "len": length, "rssi": rssi, "wcid": wcid,
                           "head": body[at + 8:at + 8 + SNAP].hex()})
    d["frames"] = frames
    at = 316 + RING * (8 + SNAP)
    while at + 2 <= len(body) and at + 2 + body[at + 1] <= len(body):      # tagged sections: tag, length, data
        tag, size, at = chr(body[at]), body[at + 1], at + 2
        if tag == "X":
            d.update(zip(XFIELDS, struct.unpack_from(f"<{min(len(XFIELDS), size // 4)}I", body, at)))
        elif tag == "H":
            n = min(len(PHONES), (size - 16) // 4)
            p = dict(zip(PHONES, struct.unpack_from(f"<{n}I", body, at)))
            if "rssi" in p:
                p["rssi"] = struct.unpack("<i", struct.pack("<I", p["rssi"]))[0]
            p["label"] = body[at + 4 * n:at + 4 * n + 16].split(b"\0")[0].decode("ascii", "replace")
            d["phones"] = p
        elif tag == "R":
            d.setdefault("reset", {}).update(zip(RESET, struct.unpack_from(f"<{min(len(RESET), size // 4)}I", body, at)))
        elif tag == "V":
            decode_v(body[at:at + size], d.setdefault("reset", {}))
        at += size
    return d


def phones_rows(d, prev):
    """the headphone stream (docs/experiments/headphone-queues.md) and what its counters point at"""
    p = d.get("phones")
    if not p:
        return [("phones", "no headphone section (older diagnostics build)")]
    q = (prev or {}).get("phones")
    dt = (p["hp_now"] - q["hp_now"]) / 1000 if q and p["hp_now"] > q["hp_now"] else 0

    def delta(k):
        return p[k] - q[k] if dt and p[k] >= q[k] else None

    def rate(k):
        x = delta(k)
        return f"{p[k]}" + (f" (+{x / dt:.0f}/s)" if x is not None else "")

    wifi = d["flags"] & 64 or d["role"]
    out = [
        ("phones", f"{p['label']} active={p['active']} {p['hz']} Hz frame {p['frame_b']} B starts {p['starts']} "
                   f"extra_start {p['extra_start']}"),
        ("phones signal", "-" if p["rssi"] == -127 else f"{p['rssi']} dBm"),
        ("Wi-Fi while phones", ("ON: " if wifi else "off: ") + f"role {ROLES.get(d['role'], d['role'])} pairing "
                               f"{d['pairing']} radio {'up' if d['flags'] & 64 else 'never started'}"
                               + (f" WL_EN {d['regs']['WL_EN']:#x}" if d["flags"] & 48 else "")),
        ("PCM / SBC queued", f"{p['pcm_f']} f / {p['sbc_b']} B (max {p['pcm_max']} / {p['sbc_max']}; PCM 2048 f, "
                              f"SBC {'8192 or WZ_HP_SBC' if 'bitpool' in p else 2048} B)"),
        ("packets pulled", rate("packets")),
        ("pull now / max ms", f"{p['pull_ms']} / {p['pull_max_ms']}  age {p['age_ms']} ms"),
        ("drops / full / early", f"{rate('drops')} / {rate('full')} / {rate('early')}"),
        ("encoder gap / us", f"{p['gap_ms']} ms / {p['encode_us']} us   radio slice max {p['radio_ms']} ms"),
        ("DMA late / halves", f"{rate('dma_late')} / {rate('halves')}"),
        ("render us", f"{p['mix_q_us']} this poll, {p['mix_us']} since boot (budget {HALF_US}); "
                      f"load {p['cpu_q8'] * 100 // 256}%   DMA gap {p['dma_gap_us']} us"),
        ("previous session", f"drops {p['prev_drops']} full {p['prev_full']} pull {p['prev_pull_ms']} ms"),
    ]
    if "bitpool" in p:
        out += [
            ("bitpool now / min", f"{p['bitpool']} / {p['bitpool_min']}  frames below max {rate('low_frames')}  "
                                  f"TX level {p.get('tx_level', '-')}"),
            ("queued ms now / max", f"{p['queue_ms']} / {p['queue_max_ms']}"),
            ("splices: tap / packet", f"{rate('drop_events')} / {rate('shed_events')}  (shed {rate('shed')} f)"),
        ]
    if "swi_deferred" in p:
        out.append(("encoder interrupt", f"runs {rate('swi_runs')}  longest {p['swi_us_max']} us  "
                                         f"main-loop fallback {rate('swi_main')}  put off by a pull "
                                         f"{rate('swi_deferred')}"))
    if "run_pc" in p:
        w = p["run_what"]
        who = f"task {w & 255}" if w & 255 else "timer"
        out.append(("longest SDK run", f"{p['run_us']} us, {who}" +
                    (f" message {(w >> 8) & 0xFFFF} argc {w >> 24}" if w & 255 else "") +
                    f" fn {p['run_fn']:#x} pc {p['run_pc']:#x}   send gap {p['send_gap_ms']} ms (this poll)"))
    if "run_share" in p:
        s = p["run_share"]
        isr, enc, msgs = s & 0xFFF, (s >> 12) & 0x3FF, s >> 22
        rest = p["run_us"] // 1000 - isr - enc
        out.append(("  its time", f"audio ISR {isr} ms, encoder {enc} ms, the rest {max(rest, 0)} ms "
                                  f"(task, BT and TIMER5 interrupts); {msgs} messages taken"
                                  + ("  -> starved by the interrupts" if p["run_us"] >= 20000 and rest * 4 < p["run_us"] // 1000
                                     else "  -> a message chain" if msgs >= 8 else "")))
    hints = []
    if p["active"]:
        if p["pull_ms"] > 100 or p["pull_max_ms"] > 200 or (delta("full") or 0) > 0:
            hints.append("SINK/RADIO: the headset stopped pulling (pull_ms, full)")
        if (delta("dma_late") or 0) > 0 or p["mix_q_us"] * 100 > HALF_US * 85:
            hints.append("CPU: audio render over budget (dma_late, render us)")
        if p["gap_ms"] > 40 or (delta("drops") or 0) > 0 and p["pull_ms"] <= 100:
            hints.append("CPU: main loop late to encode (gap_ms, drops)")
        if p["radio_ms"] > 20:
            hints.append("BT stack held the loop (radio slice)")
        if wifi:
            hints.append("COEX: Wi-Fi is on while streaming")
        if dt and (delta("halves") or 0) / dt < 165:
            hints.append("audio halves missing (DAC IRQ)")
    out.append(("phones hint", "; ".join(hints) or ("-" if p["active"] else "not streaming")))
    return out + hp_rows(p)


def addr_reg(dw0, dw1):
    return mac_str(dw0.to_bytes(4, "little") + (dw1 & 0xFFFF).to_bytes(2, "little"))


def filter_str(v):
    kept = [n for i, n in enumerate(FILTER_BITS) if not v >> i & 1 and i < 8]
    return f"{v:#07x} keeps {'+'.join(kept) or '-'}"


def frame_str(f, now):
    h = bytes.fromhex(f["head"])
    fc, flags = h[0], h[1]
    seq = int.from_bytes(h[22:24], "little") >> 4
    body = h[24:28]
    kind = TYPES.get(body[0], f"t{body[0]}") if f["len"] > 24 and fc == 0x08 else "-"
    return (f"-{now - f['ms']:>6} ms {f['len']:>4} B {f['rssi']:>4} dBm wcid {f['wcid']:>3} fc {fc:02x}{flags:02x} "
            f"a1 {mac_str(h[4:10])} a2 {mac_str(h[10:16])} a3 {mac_str(h[16:22])} seq {seq:>4} {kind}")


def rows(d, prev):
    """(label, text) rows for one unit; prev: its previous answer, for per-second rates"""
    r = d["regs"]
    hw = d["flags"] & 16
    dt = (d["now"] - prev["now"]) / 1000 if prev and d["now"] > prev["now"] else 0

    def rate(k):
        return f"{d[k]}" + (f" (+{(d[k] - prev[k]) / dt:.0f}/s)" if dt and d[k] >= prev[k] else "")

    own_reg = addr_reg(r["MAC_ADDR_DW0"], r["MAC_ADDR_DW1"]) if hw else "?"
    out = [
        ("build", f"diag v{d['version']} flags {d['flags']:#04x}" + (" rx-fixes" if d["flags"] & 2 else "") +
         (" bt-on" if d["flags"] & 32 else "") + (" wifi-up" if d["flags"] & 64 else "") +
         (" filter-override" if d["flags"] & 8 else "") + (f" rx buffer {d['rx_bytes']} B")),
        ("role / pairing", f"{ROLES.get(d['role'], d['role'])} pairing={d['pairing']} connected={d['connected']} "
                           f"keyed={d['keyed']}"),
        ("SAS", f"{SAS.get(d['sas_state'], d['sas_state'])} reason={REASON.get(d['sas_reason'], d['sas_reason'])} "
                f"target={d['sas_target']} hosts={d['sas_hosts']} have_pk={d['have_pk']} hello={d['hello_step']}"),
        ("own address", f"{d['mac']}  register {own_reg}" + (" OK" if hw and own_reg == d["mac"] else
                                                              " MISMATCH" if hw else "")),
        ("U2ME mask / BSSID", (f"{r['MAC_ADDR_DW1'] >> 16 & 0xFF:#04x} / {addr_reg(r['MAC_BSSID_DW0'], r['MAC_BSSID_DW1'])}"
                               f" mode {r['MAC_BSSID_DW1'] >> 16 & 3}" if hw else "?")),
        ("partner", d["peer"]),
        ("RX filter", filter_str(r["RX_FILTR_CFG"]) if hw else "?"),
        ("override", f"{d['filter_override']:#07x}" if d["filter_override"] else "-"),
        ("channel / RF", (f"ch {d['channel']} (reg {r['WIFI_CHAN']:#010x}) WL_EN {r['WL_EN']:#x}" if hw else "?")),
        ("SYS_CTRL / AUTO_RSP", (f"{r['MAC_SYS_CTRL']:#x} (tx {r['MAC_SYS_CTRL'] >> 2 & 1} rx {r['MAC_SYS_CTRL'] >> 3 & 1})"
                                 f" / {r['AUTO_RSP_CFG']:#x}" if hw else "?")),
        ("TX_RTY / MAX_LEN", f"{r['TX_RTY_CFG']:#010x} / {r['MAX_LEN_CFG']:#x}" if hw else "?"),
        ("ms now / rx / role", f"{d['now']} / {d['since_rx']} / {d['since_start']}"),
        ("service passes", rate("passes")),
        ("RX frames", rate("rx")),
        ("RX errors / short", f"{d['rx_err']} (last word {d['bad_word']:#010x}) / {d['rx_short']}"),
        ("backlog / burst max", f"{d['backlog']} passes / {d['burst_max']}"),
        ("drop: not data", rate("not_data")),
        ("drop: FC flags/BSSID", f"{d['hdr_flags']} / {d['not_wild_bssid']}"),
        ("drop: grp src/self", f"{d['group_src']} / {d['self']}"),
        ("drop: other unicast", rate("other_ucast")),
        ("RX broadcast", rate("bcast")),
        ("RX to us", rate("to_us")),
        ("pairing drop role/peer", f"{d['pair_role']} / {d['pair_peer']}"),
        ("unseal failed", str(d["unseal_fail"])),
        ("RX by type", " ".join(f"{TYPES.get(i, i)}={d[f'rx_t{i}']}" for i in range(10) if d[f"rx_t{i}"]) +
         (f" other={d['rx_tother']}" if d["rx_tother"] else "") or "-"),
        ("TX bcast / ucast+ACK", f"{rate('tx_bcast')} / {rate('tx_ucast')}"),
        ("TX refused" if "txq_queued" in d else "TX DMA errors", str(d["tx_err"])),
        ("TX by type", " ".join(f"{TYPES.get(i, i)}={d[f'tx_t{i}']}" for i in range(10) if d[f"tx_t{i}"]) +
         (f" other={d['tx_tother']}" if d["tx_tother"] else "") or "-"),
        ("MAC TX ok/retry/fail", f"{d['tx_ok']} / {d['tx_retry']} / {d['tx_fail']}"),
        ("MAC TX status FIFO", f"{d['fifo_n']} ok {d['fifo_ok']} ack-req {d['fifo_ackreq']} ack-req-ok "
                               f"{d['fifo_ackreq_ok']} last {d['fifo_last']:#010x}"),
        ("MAC RX crc/phy/plcp", f"{d['crc_err']} / {d['phy_err']} / {d['plcp_err']}"),
        ("MAC RX dup/overflow", f"{d['rx_dup']} / {d['rx_overflow']}"),
        ("MAC false CCA", str(d["false_cca"])),
    ]
    if "tx_stale_done" in d:
        out += [("TX done-bit stale / b2b", f"{d['tx_stale_done']} / {d['tx_back_to_back']} (< 2 ms apart)"),
                ("TX DMA wait us", f"{d['tx_dma_us_min']} .. {d['tx_dma_us_max']}"),
                ("pass gap max / RX pend", f"{d['pass_gap_ms']} ms / {d['rx_pending']}")]
    if "txq_queued" in d:
        out += [("TXQ queued / refused", f"{rate('txq_queued')} / {d['txq_busy']} (queue full)"),
                ("TXQ started / done", f"{d['txq_started']} / {d['txq_done']} (open {d['txq_started'] - d['txq_done'] - d['txq_abandoned']})"),
                ("TXQ waited room / abandoned", f"{d['txq_waited_room']} / {d['txq_abandoned']}"),
                ("TXQ depth max / cost max", f"{d['txq_depth_max']} / {d['txq_cost_us_max']} us per call" +
                 (f" (wall {d['txq_wall_us_max']} us with the audio ISR)" if "txq_wall_us_max" in d else "")),
                ("TXQ last wait PCNT/STA/PBF", f"{d['txq_pcnt']:#010x} / {d['txq_sta']:#010x} / {d['txq_pbf']:#x}")]
    r = d.get("reset")
    if r:
        bits = r["rst_p33"]
        why = ", ".join(n for i, n in ((0, "power-on"), (2, "WATCHDOG"), (6, "soft")) if bits >> i & 1) or "-"
        out += [("last reset", f"{why} (P33 {bits:#04x}, RST_SRC {r['rst_src']:#x}) boots {r['boots']}"),
                ("reset breadcrumbs", f"stage {r['prev_stage']} page {r['prev_page']} home {r['prev_home']} "
                                      f"frames {r['prev_frames']}"),
                ("watchdog record", f"boot {r['wdt_boot']} op {r['wdt_op']} task {r['wdt_task']} pc {r['wdt_pc']:#x} "
                                    f"frame {r['wdt_frame']}" if r["wdt_boot"] else "none")]
        if "bt_heap_now" in r:
            f, now = r["bt_fault"], r["bt_heap_now"]
            fault = BT_FAULTS.get(f & 0xFF, f"code {f & 0xFF}")
            if f & 0xFF:
                last = "the previous run" if (f >> 16 & 0xFF) != (f >> 24 & 0xFF) else "this run"
                fault += (f" in task {f >> 8 & 0xFF} at pc {r['bt_fault_pc']:#x} ({last}); heap then "
                          f"{r['bt_heap_fault'] & 0xFFFF} B, {r['bt_heap_fault'] >> 16} refused")
            out += [("BT library fault", fault),
                    ("BT heap high / refused", f"{now & 0xFFFF} B / {now >> 16} (this run)")]
        if "ana2" in r:
            a = [(r["ana" + str(k // 4)] >> 8 * (k % 4)) & 0xFF for k in range(11)]
            out += [("P33 ANA_CON0..9 / VLVD", " ".join(f"{v:02x}" for v in a[:10]) + f" / {a[10]:02x}  "
                     f"(SYSVDD sel {a[9] & 15} = {0.93 + 0.03 * (a[9] & 15):.2f} V, VDC14 sel {a[6] & 7} = "
                     f"{1.25 + 0.05 * (a[6] & 7):.2f} V, VDDIOM sel {a[5] & 7} = {2.8 + 0.1 * (a[5] & 7):.1f} V)")]
        if "irqv0" in r:
            vs = [r[f"irqv{i}"] for i in range(24) if r.get(f"irqv{i}")]
            out += [("IRQ vectors attached", " ".join(f"{v >> 24}:{v & 0xFFFFFF:06x}" for v in vs))]
        if "cpu_etm3" in r:
            out += [("CPU exception", "none recorded" if not r["cpu_count"] else
                     f"#{r['cpu_count']} vec {r['cpu_vec']} pc {r['cpu_pc']:#x} rets {r['cpu_rets']:#x} "
                     f"emu {r['cpu_emu']:#x} dbg {r['cpu_dbg']:#x} sp {r['cpu_sp']:#x} at {r['cpu_uptime_ms']} ms; "
                     f"trace {r['cpu_etm0']:#x} {r['cpu_etm1']:#x} {r['cpu_etm2']:#x} {r['cpu_etm3']:#x}")]
            if "vec_next" in r and r["cpu_count"]:
                out += [("CPU vector table", ("all entries point at code" if not r["vec_bad"] else
                         f"{r['vec_bad']} bad; first VEC[{r['vec_first'] - 1}] = {r['vec_val']:#010x} "
                         f"(neighbours {r['vec_prev']:#010x} {r['vec_next']:#010x})") +
                         f" (scan of exception #{r.get('vec_count', '?')})" + f"; psr {r['cpu_psr_icfg'] >> 16:#x} icfg {r['cpu_psr_icfg'] & 0xFFFF:#x}")]
    else:
        # (editor.c appends it to every reply since 2026-12-08; an older diagnostics build left it out once the
        # headphone section had grown)
        out += [("last reset", "reset record missing")]
    return out + phones_rows(d, prev)


# ---- MIDI backends: python-rtmidi, else winmm
def strip_index(name):
    return re.sub(r"\s+\d+$", "", name)


class Rtmidi:
    def __init__(self):
        import rtmidi
        self.rtmidi = rtmidi

    def ports(self):
        return self.rtmidi.MidiIn().get_ports(), self.rtmidi.MidiOut().get_ports()

    def open(self, in_index, out_index, sink):
        mi, mo = self.rtmidi.MidiIn(), self.rtmidi.MidiOut()
        mi.ignore_types(sysex=False, timing=True, active_sense=True)
        buf = bytearray()

        def cb(event, _):
            msg = event[0]
            if msg and msg[0] == 0xF0:
                buf.clear()
            if buf or (msg and msg[0] == 0xF0):
                buf.extend(msg)
                if buf[-1] == 0xF7:
                    sink(bytes(buf))
                    buf.clear()
        mi.set_callback(cb)
        mi.open_port(in_index)
        mo.open_port(out_index)
        return mi, mo

    @staticmethod
    def send(handle, data):
        handle[1].send_message(list(data))

    @staticmethod
    def close(handle):
        handle[0].close_port()
        handle[1].close_port()


class Winmm:
    MIM_LONGDATA, CALLBACK_FUNCTION, MHDR_DONE = 0x3C4, 0x30000, 1

    def __init__(self):
        import ctypes.wintypes as W
        self.W = W
        self.mm = ctypes.WinDLL("winmm")

        class CAPS(ctypes.Structure):
            _fields_ = [("wMid", W.WORD), ("wPid", W.WORD), ("vDriverVersion", W.UINT), ("szPname", W.WCHAR * 32),
                        ("dwSupport", W.DWORD)]

        class OCAPS(ctypes.Structure):
            _fields_ = [("wMid", W.WORD), ("wPid", W.WORD), ("vDriverVersion", W.UINT), ("szPname", W.WCHAR * 32),
                        ("wTechnology", W.WORD), ("wVoices", W.WORD), ("wNotes", W.WORD), ("wChannelMask", W.WORD),
                        ("dwSupport", W.DWORD)]

        class HDR(ctypes.Structure):
            pass
        HDR._fields_ = [("lpData", ctypes.c_void_p), ("dwBufferLength", W.DWORD), ("dwBytesRecorded", W.DWORD),
                        ("dwUser", ctypes.c_void_p), ("dwFlags", W.DWORD), ("lpNext", ctypes.c_void_p),
                        ("reserved", ctypes.c_void_p), ("dwOffset", W.DWORD), ("dwReserved", ctypes.c_void_p * 8)]
        self.CAPS, self.OCAPS, self.HDR = CAPS, OCAPS, HDR
        self.PROC = ctypes.WINFUNCTYPE(None, W.HANDLE, W.UINT, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p)
        self.keep = []

    def ports(self):
        ins, outs = [], []
        for i in range(self.mm.midiInGetNumDevs()):
            c = self.CAPS()
            self.mm.midiInGetDevCapsW(i, ctypes.byref(c), ctypes.sizeof(c))
            ins.append(c.szPname)
        for i in range(self.mm.midiOutGetNumDevs()):
            c = self.OCAPS()
            self.mm.midiOutGetDevCapsW(i, ctypes.byref(c), ctypes.sizeof(c))
            outs.append(c.szPname)
        return ins, outs

    def open(self, in_index, out_index, sink):
        W, mm = self.W, self.mm
        hin, hout = W.HANDLE(), W.HANDLE()
        state = {"buf": bytearray(), "hdrs": [], "closing": False}

        def requeue(hdr):
            if not state["closing"]:
                mm.midiInUnprepareHeader(hin, ctypes.byref(hdr), ctypes.sizeof(hdr))
                hdr.dwBytesRecorded = 0
                hdr.dwFlags = 0
                mm.midiInPrepareHeader(hin, ctypes.byref(hdr), ctypes.sizeof(hdr))
                mm.midiInAddBuffer(hin, ctypes.byref(hdr), ctypes.sizeof(hdr))

        def proc(handle, msg, inst, p1, p2):
            if msg != self.MIM_LONGDATA or not p1 or state["closing"]:
                return
            hdr = ctypes.cast(p1, ctypes.POINTER(self.HDR)).contents
            data = ctypes.string_at(hdr.lpData, hdr.dwBytesRecorded)
            # a long answer may span buffers: collect from F0 to F7
            if data[:1] == b"\xF0":
                state["buf"].clear()
            state["buf"].extend(data)
            if state["buf"][-1:] == b"\xF7":
                sink(bytes(state["buf"]))
                state["buf"].clear()
            threading.Thread(target=requeue, args=(hdr,), daemon=True).start()   # winmm calls: not in the callback
        cb = self.PROC(proc)
        rc = mm.midiInOpen(ctypes.byref(hin), in_index, ctypes.cast(cb, ctypes.c_void_p), None, self.CALLBACK_FUNCTION)
        if rc:
            raise OSError(f"midiInOpen({in_index}) failed: {rc}")
        for _ in range(4):
            mem = ctypes.create_string_buffer(2048)
            hdr = self.HDR()
            hdr.lpData = ctypes.cast(mem, ctypes.c_void_p)
            hdr.dwBufferLength = len(mem)
            mm.midiInPrepareHeader(hin, ctypes.byref(hdr), ctypes.sizeof(hdr))
            mm.midiInAddBuffer(hin, ctypes.byref(hdr), ctypes.sizeof(hdr))
            state["hdrs"].append((mem, hdr))
        mm.midiInStart(hin)
        rc = mm.midiOutOpen(ctypes.byref(hout), out_index, None, None, 0)
        if rc:
            mm.midiInStop(hin)
            mm.midiInClose(hin)
            raise OSError(f"midiOutOpen({out_index}) failed: {rc}")
        handle = (hin, hout, cb, state)
        self.keep.append(handle)
        return handle

    def send(self, handle, data):
        mm, hout = self.mm, handle[1]
        mem = ctypes.create_string_buffer(bytes(data), len(data))
        hdr = self.HDR()
        hdr.lpData = ctypes.cast(mem, ctypes.c_void_p)
        hdr.dwBufferLength = len(data)
        mm.midiOutPrepareHeader(hout, ctypes.byref(hdr), ctypes.sizeof(hdr))
        mm.midiOutLongMsg(hout, ctypes.byref(hdr), ctypes.sizeof(hdr))
        t = time.time()
        while not hdr.dwFlags & self.MHDR_DONE and time.time() - t < 1:
            time.sleep(0.002)
        mm.midiOutUnprepareHeader(hout, ctypes.byref(hdr), ctypes.sizeof(hdr))

    def close(self, handle):
        hin, hout, _, state = handle
        state["closing"] = True
        self.mm.midiInStop(hin)
        self.mm.midiInReset(hin)
        for _, hdr in state["hdrs"]:
            self.mm.midiInUnprepareHeader(hin, ctypes.byref(hdr), ctypes.sizeof(hdr))
        self.mm.midiInClose(hin)
        self.mm.midiOutClose(hout)


def backend(name):
    if name in ("auto", "rtmidi"):
        try:
            return Rtmidi()
        except ImportError:
            if name == "rtmidi":
                raise
    if os.name != "nt":
        raise SystemExit("no python-rtmidi, and winmm is Windows only: pip install python-rtmidi")
    return Winmm()


class Unit:
    def __init__(self, midi, name, in_index, out_index):
        self.midi, self.name = midi, name
        self.event = threading.Event()
        self.reply = None
        self.handle = midi.open(in_index, out_index, self.sink)
        self.prev = self.last = None

    def sink(self, sysex):
        body = answer(sysex)
        if body is not None:
            self.reply = (time.time(), sysex, body)
            self.event.set()

    def ask(self, data, timeout):
        self.event.clear()
        self.reply = None
        self.midi.send(self.handle, data)
        return self.reply if self.event.wait(timeout) else None


def pick_ports(midi, wanted):
    ins, outs = midi.ports()
    pairs = []
    if wanted:
        for w in wanted:
            i = next((k for k, n in enumerate(ins) if n == w), None)
            o = next((k for k, n in enumerate(outs) if n == w), None)
            if i is None or o is None:
                base = strip_index(w)
                i = next((k for k, n in enumerate(ins) if strip_index(n) == base), i)
                o = next((k for k, n in enumerate(outs) if strip_index(n) == base), o)
            if i is None or o is None:
                raise SystemExit(f"no MIDI in/out pair named {w!r}; inputs {ins}, outputs {outs}")
            pairs.append((w, i, o))
        return pairs
    for i, n in enumerate(ins):
        if any(m in n.lower() for m in MATCH):
            o = next((k for k, m in enumerate(outs) if strip_index(m) == strip_index(n)), None)
            if o is not None:
                pairs.append((n, i, o))
    return pairs


def table(units, answers):
    cols = []
    for u in units:
        a = answers.get(u.name)
        if a is None:
            cols.append([("port", u.name), ("answer", "none (not a diagnostics build, or busy)")])
            continue
        cols.append([("port", u.name)] + rows(a, u.prev))
    labels = []
    for c in cols:
        for k, _ in c:
            if k not in labels:
                labels.append(k)
    width = max(len(k) for k in labels)
    colw = [max(len(v) for _, v in c) for c in cols]
    lines = []
    for k in labels:
        cells = [dict(c).get(k, "") for c in cols]
        lines.append(f"{k:<{width}} | " + " | ".join(f"{v:<{w}}" for v, w in zip(cells, colw)).rstrip())
    for u in units:
        d = answers.get(u.name)
        if d and d["frames"]:
            lines.append(f"-- {u.name}: last frames to us or with the wildcard BSSID")
            lines += ["   " + frame_str(f, d["now"]) for f in d["frames"]]
    return "\n".join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ports", nargs="+", help="MIDI port names (default: every Hortator / WZ FM-1 port)")
    ap.add_argument("--list", action="store_true", help="list the MIDI ports and exit")
    ap.add_argument("--interval", type=float, default=1.0, help="seconds between polls (default 1)")
    ap.add_argument("--count", type=int, default=0, help="stop after this many polls (default: until Ctrl-C)")
    ap.add_argument("--once", action="store_true", help="one poll")
    ap.add_argument("--timeout", type=float, default=0.5, help="seconds to wait for each answer")
    ap.add_argument("--filter", help="set the RX filter on every unit: a number (0x17F93) or 'default'")
    ap.add_argument("--log", help="JSON lines log (default linkdiag-<time>.jsonl)")
    ap.add_argument("--backend", choices=("auto", "rtmidi", "winmm"), default="auto")
    ap.add_argument("--no-clear", action="store_true", help="do not clear the screen between polls")
    a = ap.parse_args(argv)
    if os.name == "nt":
        os.system("")                               # ANSI screen clearing in the Windows console
    midi = backend(a.backend)
    if a.list:
        ins, outs = midi.ports()
        print("inputs: ", *[f"\n  {i}: {n}" for i, n in enumerate(ins)])
        print("outputs:", *[f"\n  {i}: {n}" for i, n in enumerate(outs)])
        return 0
    pairs = pick_ports(midi, a.ports)
    if not pairs:
        print("no Hortator / WZ FM-1 MIDI ports found (--list shows them, --ports names them)", file=sys.stderr)
        return 1
    units = []
    for name, i, o in pairs:
        try:
            units.append(Unit(midi, name, i, o))
        except OSError as e:
            print(f"{name}: {e} (is another program using the port?)", file=sys.stderr)
    if not units:
        return 1
    log = open(a.log or time.strftime("linkdiag-%Y%m%d-%H%M%S.jsonl"), "a", encoding="utf-8")
    filt = None
    if a.filter is not None:
        filt = 0 if a.filter == "default" else int(a.filter, 0)
    n = 0
    try:
        while True:
            t0 = time.time()
            answers = {}
            for u in units:
                q = query(filt)
                r = u.ask(q, a.timeout)
                rec = {"t": time.time(), "port": u.name, "query": q.hex()}
                if r:
                    d = decode(r[2])
                    answers[u.name] = d
                    rec.update(answer=r[1].hex(), decoded=d)
                log.write(json.dumps(rec) + "\n")
            log.flush()
            filt = None                             # the filter is written once
            text = table(units, answers)
            if not a.no_clear and not a.once:
                sys.stdout.write("\x1b[2J\x1b[H")
            print(time.strftime("%H:%M:%S"), f"poll {n + 1}")
            print(text, flush=True)
            for u in units:
                if u.name in answers:
                    u.prev = answers[u.name]
            n += 1
            if a.once or (a.count and n >= a.count):
                break
            time.sleep(max(0.0, a.interval - (time.time() - t0)))
    except KeyboardInterrupt:
        pass
    finally:
        for u in units:
            midi.close(u.handle)
        log.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())

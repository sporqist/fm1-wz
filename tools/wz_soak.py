#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Summarize private FM-1 console logs. Never opens a device or copies raw lines."""
import argparse
import json
import re
from pathlib import Path

FIELDS = {
    "status": "uptime_ms session session_ready playing headset voices_shed boots",
    "dbg": "ui_frames",
    "phones": "packets speaker_mode local_dac_muted",
    "phones stats": "drops full source pull_ms pull_max_ms starts dma_late dma_gap_us mix_us",
}
NUMBER = re.compile(r"([a-z_]+) (-?[0-9]+|0x[0-9a-fA-F]+)$")
MASK = (1 << 32) - 1


def records(lines):
    """A partial sample cannot borrow another sample's fields."""
    current, command, section = {}, None, 0
    for raw in lines:
        line = re.sub(r"^\d\d:\d\d:\d\d\s*\.\d+\s*", "", raw.strip())
        if line.startswith("=="):
            current, command = {}, None
            section += 1
        if line.startswith("> "):
            command = line[2:].strip()
            if command == "status":
                if current:
                    yield section, current
                current = {}
            continue
        if command not in FIELDS:
            continue
        m = NUMBER.fullmatch(line)
        if not m or m[1] not in FIELDS[command].split():
            continue
        value = int(m[2], 16 if m[2].startswith("0x") else 10)
        current[m[1]] = value if m[1] == "source" else value & MASK
        if command == "phones stats" and m[1] == "mix_us":
            yield section, current
            current, command = {}, None
    if current:
        yield section, current


def summarize(lines, period):
    required = set(" ".join(FIELDS.values()).split())
    counts = dict(samples=0, incomplete=0, gaps=0, restarts=0, media_resets=0,
                  role_changes=0, stopped=0, unready=0, no_headset=0, quiet=0,
                  no_packet_progress=0, digital_only_violations=0)
    totals = dict(drops=0, full=0, starts=0, dma_late=0, voices_shed=0)
    peaks = dict(pull_ms=0, pull_max_ms=0, mix_us=0, dma_gap_us=0)
    prev = None
    seen_ms = loops = paired_ms = headset_ms = streak = longest = 0
    for generation, row in records(lines):
        if required - row.keys():
            counts["incomplete"] += 1
            prev, streak = None, 0
            continue
        counts["samples"] += 1
        counts["stopped"] += not row["playing"]
        counts["unready"] += not row["session_ready"]
        counts["no_headset"] += not row["headset"]
        counts["quiet"] += not row["source"]
        counts["digital_only_violations"] += row["speaker_mode"] == 2 and not row["local_dac_muted"]
        for key in peaks:
            peaks[key] = max(peaks[key], row[key])
        if prev:
            old_gen, old = prev
            elapsed = (row["uptime_ms"] - old["uptime_ms"]) & MASK
            if row["boots"] != old["boots"] or elapsed > MASK // 2:
                counts["restarts"] += 1
                streak = 0
            elif old_gen != generation or not elapsed or elapsed > period * 1500:
                counts["gaps"] += 1
                streak = 0
            else:
                seen_ms += elapsed
                loops += (row["ui_frames"] - old["ui_frames"]) & MASK
                changed = row["session"] != old["session"]
                counts["role_changes"] += changed
                paired = (not changed and row["session"] in (1, 2) and
                          all(r["playing"] and r["session_ready"] for r in (old, row)))
                paired_ms += elapsed if paired else 0
                both = paired and all(r["headset"] for r in (old, row))
                headset_ms += elapsed if both else 0
                reset = any(row[k] < old[k] for k in ("drops", "full", "packets"))
                counts["media_resets"] += reset
                if both and not reset and row["source"] and row["packets"] == old["packets"]:
                    counts["no_packet_progress"] += 1
                for key in totals:
                    if key in ("drops", "full") and reset:
                        continue
                    delta = (row[key] - old[key]) & MASK
                    if delta < 1 << 31:
                        totals[key] += delta
                streak = streak + elapsed if both and not reset and row["starts"] == old["starts"] else 0
                longest = max(longest, streak)
        prev = generation, row
    if seen_ms == 0:
        raise ValueError("Need two complete, consecutive polls from one boot")
    return dict(observed_seconds=seen_ms / 1000, paired_play_seconds=paired_ms / 1000,
                headset_play_seconds=headset_ms / 1000, longest_headset_segment_seconds=longest / 1000,
                ui_loops_per_second=round(loops * 1000 / seen_ms, 2), observations=counts,
                counter_increases=totals, observed_high_water=peaks)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--period", type=float, default=5.0)
    args = parser.parse_args()
    if not 0 < args.period <= 60:
        parser.error("expected a polling period in (0, 60] seconds")
    results = []
    for path in args.logs:
        with path.open(encoding="latin-1") as stream:
            results.append(summarize(stream, args.period))
    print(json.dumps(results, indent=2))

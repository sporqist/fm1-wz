#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Read-only M1/M2 model for a vendor WZ26 fit.map and a fully allocated FM-1."""
import argparse
import json
from pathlib import Path
import re

from fm1pkg_make import APP_SLOT, FLASH_SIZE

SECTOR = 4096
APP = 0x4000
END = 0x100000
# Exclusive ends. Treat unassigned sectors as reserved until proven safe.
PARTS = (
    ("boot", APP), ("application", FLASH_SIZE), ("reserved below projects", 0x97000),
    ("projects and recovery", 0x9F000), ("radio A", 0xA0000),
    ("sample 1", 0xB4000), ("sample 2", 0xC0000), ("variations and recovery", 0xC8000),
    ("sample 3", 0xD4000), ("locks and recovery", 0xDC000), ("presets", 0xE0000),
    ("loader staging", 0xE5000), ("stock configuration and calibration", 0xFC000),
    ("settings", 0xFE000), ("radio B", 0xFF000), ("reserved final sector", END),
)


def overlaps(start, end):
    if not (0 <= start < end <= END and start % SECTOR == end % SECTOR == 0):
        raise ValueError("invalid sector range")
    lo, result = 0, {}
    for name, hi in PARTS:
        if hi <= lo or hi % SECTOR:
            raise ValueError("invalid flash map")
        count = min(hi, end) - max(lo, start)
        if count > 0:
            result[name] = count
        lo = hi
    return result


def memory(link_map):
    sections = {name: (int(addr, 16), int(size, 16)) for name, addr, size in
                re.findall(r"^(\.\w+)\s+(0x\w+)\s+(0x\w+)", link_map, re.M)}
    limits = ((".ram_text", 0x1C06000), (".ram_bss", 0x1C06000),
              (".data", 0x1C20000), (".bss", 0x1C20000), (".pool", 0x1C74000))
    previous = 0x1C00000
    for section, limit in limits:
        addr, size = sections[section]
        if addr < previous or addr + size > limit:
            raise ValueError(f"{section} crosses reserved memory")
        previous = addr + size
    if sections[".data"][0] < 0x1C08000 or sections[".pool"][0] != 0x1C20000:
        raise ValueError("expected the WZ26 debug gap and Classic DMA base")
    def symbol(name):
        return int(re.search(r"^\s*(0x\w+)\s+" + name + r" = ", link_map, re.M)[1], 16)
    dma = symbol("acl_rx_pool_end") - symbol("_classic_dma_start")
    if symbol("_classic_dma_start") != sections[".pool"][0] or not 0 < dma <= min(0x7FFF, sections[".pool"][1]):
        raise ValueError("Classic DMA exceeds 15-bit window")
    # Alignment holes between sections also consume address space.
    slack = {"ram_code": 0x1C06000 - sum(sections[".ram_bss"]),
             "static": 0x1C08000 + 94160 - sum(sections[".bss"]),
             "pool": 0x1C74000 - 2048 - sum(sections[".pool"])}  # build.py POOL_RESERVE (2 KiB since 2026-12-08)
    if min(slack.values()) < 0:
        raise ValueError("reference reserves violated")
    return {"remaining_after_reserves": slack, "classic_dma_margin": 0x7FFF - dma,
            "packed_upper_bound_preserving_reserves": sum(slack.values()),
            "packed_upper_bound_reusing_debug_gap": sum(slack.values()) + 8192}


def report():
    return {"application_capacity": APP_SLOT, "physical_bytes": END,
            "bytes_above_application": END - FLASH_SIZE,
            "second_slot_shortfall_even_if_all_data_erased": APP_SLOT - (END - FLASH_SIZE),
            "extension_to_97000": overlaps(FLASH_SIZE, 0x97000),
            "extension_to_ce000": overlaps(FLASH_SIZE, 0xCE000),
            "extension_to_e0000": overlaps(FLASH_SIZE, 0xE0000)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--map", type=Path)
    args = parser.parse_args()
    result = report()
    if args.map:
        result["ram"] = memory(args.map.read_text())
    print(json.dumps(result, indent=2))

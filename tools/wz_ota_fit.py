#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Read-only FM-1 staging audit. Reads release build outputs, never device data."""
import argparse
from hashlib import sha256
import json
import lzma
from pathlib import Path
import re
import zlib

from fm1_install import logical_image, product_of
from fm1pkg_make import APP_SLOT, FLASH_SIZE, KEY, sfc, ufw
import lz4blk
from wz_layout import APP, END, PARTS, SECTOR, memory


def rounded(size):
    return (size + SECTOR - 1) // SECTOR * SECTOR


def packed(data):
    """Same independent 4 KiB LZ4 blocks as the pinned loader, excluding JLFS headers."""
    size = 0
    for i in range(0, len(data), SECTOR):
        raw = data[i:i + SECTOR]
        block = lz4blk.compress(raw)
        if len(block) > SECTOR or lz4blk.decompress(block) != raw:
            raise ValueError("block cannot use current loader packing")
        size += 8 + len(block)
    return size


def wifi_image(link, app):
    """Count only Wi-Fi's own retained XIP payload, excluding shared dependencies."""
    origin = int(re.search(r"^\.text\s+(0x[0-9a-f]+)\s+", link, re.M)[1], 16)
    chunks = []
    end = 0
    for row in link.splitlines():
        m = re.search(r"\s(0x[0-9a-f]+)\s+(0x[0-9a-f]+)\s+\S*/wz_wifi\.o$", row)
        if not m:
            continue
        pos, n = int(m[1], 16) - origin, int(m[2], 16)
        if pos < 0 or not n:
            continue
        if pos < end or pos + n > len(app):
            raise ValueError("invalid or overlapping XIP contribution")
        chunks.append(app[pos:pos + n])
        end = pos + n
    if not chunks:
        raise ValueError("missing Wi-Fi XIP sections")
    return b"".join(chunks)


def inspect(directory):
    report = json.loads((directory / "build-report.json").read_text())
    path = Path(report["package"])
    if path.name != report["package"] or path.suffix != ".fwsc":
        raise ValueError("expected a local .fwsc file name")
    raw = (directory / path).read_bytes()
    app = (directory / "felucca.bin").read_bytes()
    loader = (directory.parent / "loader/ota.bin").read_bytes()
    link = (directory / "fit.map").read_text()
    if (sha256(raw).hexdigest() != report["sha256"] or len(app) != report["firmware_bytes"] or
            sha256(loader).hexdigest() != report["loader_sha256"]):
        raise ValueError("build outputs disagree with the local report")
    # Require the current packer's exact framing, offsets, CRCs and app padding.
    flash = logical_image(raw)[0x400:0x400 + FLASH_SIZE]
    if len(flash) != FLASH_SIZE or ufw(flash, loader, product_of(raw)) != raw:
        raise ValueError("unexpected package format")
    plain = bytearray(flash[APP:])
    sfc(plain, 0, len(plain), 0, KEY)
    if not 0 < len(app) <= APP_SLOT or plain[0x120:0x120 + APP_SLOT] != app.ljust(APP_SLOT, b"\xff"):
        raise ValueError("the packaged app does not match this build")
    wifi = wifi_image(link, app)
    stage = dict(PARTS)["loader staging"] - dict(PARTS)["presets"]
    loader_cap = stage - 0x200  # ota_session bounds the inner body, excluding the outer JLFS header
    free = loader_cap - (len(loader) - 32)
    # Deliberately generous counterfactual. The real loader owns every app sector.
    whole_padding = (APP + 0x120 + APP_SLOT) // SECTOR * SECTOR - rounded(APP + 0x120 + len(app))
    table = 20 + 32 * ((FLASH_SIZE - APP) // SECTOR)
    compressed = lzma.compress(app, preset=9)
    if lzma.decompress(compressed) != app:
        raise ValueError("compression round trip")
    return {
        "source": report["source_commit"], "package_sha256": report["sha256"],
        "raw_package": len(raw), "app": len(app), "app_slot": APP_SLOT,
        "app_slack": APP_SLOT - len(app), "whole_sector_padding_inside_app": max(0, whole_padding),
        "independent_free_sectors": 0, "update_window": FLASH_SIZE - APP,
        "rounded_app_only": rounded(len(app)), "all_bytes_after_app": END - FLASH_SIZE,
        "app_zlib9": len(zlib.compress(app, 9)), "app_xz9": len(compressed),
        "loader_stage": stage, "max_loader_body": loader_cap,
        "current_loader_body": len(loader) - 32, "remaining_in_loader_body": free,
        "wifi_retained_xip": len(wifi), "wifi_lz4_blocks": packed(wifi),
        "sector_table_no_signature": table,
        "remaining_with_wifi_and_table": free - packed(wifi) - table,
        "ram": memory(link),
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="Wi-Fi build containing fit.map and build-report.json")
    print(json.dumps(inspect(parser.parse_args().directory), indent=2))

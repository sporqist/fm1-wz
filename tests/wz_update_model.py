#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Stage 0 host model. Writes synthetic bytes in memory, never a device or installer."""
from hashlib import sha256
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from wz_layout import APP, END, FLASH_SIZE, SECTOR, memory, overlaps, report

BLOCKS = (FLASH_SIZE - APP) // SECTOR
HEADER = struct.Struct(">8sIII")
IMAGE = tuple(sha256(struct.pack(">I", i)).digest() * (SECTOR // 32) for i in range(BLOCKS))
ORIGINAL = bytes(range(256)) * (END // 256)


def manifest(model=b"FM1-WZ26", sequence=2, start=APP, count=BLOCKS):
    return HEADER.pack(model, sequence, start, count) + b"".join(sha256(b).digest() for b in IMAGE)


class Recovery:
    """Assume a persistent trusted recovery agent and a signed sector table.

    Neither exists in the current USB loader. No flash space is reclaimed here.
    """
    def __init__(self, table, signature, verify, installed=1):
        if len(table) != HEADER.size + BLOCKS * 32 or not verify(table, signature):
            raise ValueError("signature or manifest length")
        model, sequence, first, count = HEADER.unpack_from(table)
        if model != b"FM1-WZ26" or sequence <= installed or first != APP or count != BLOCKS:
            raise ValueError("wrong target, rollback or bounds")
        self.digests = tuple(table[i:i+32] for i in range(HEADER.size, len(table), 32))

    def steps(self, flash, index, block):
        if (not 0 <= index < BLOCKS or len(block) != SECTOR or
                sha256(block).digest() != self.digests[index]):
            raise ValueError("invalid sector")
        start = APP + index * SECTOR
        end = start + SECTOR
        if flash[start:end] == block:
            return
        flash[start:end] = b"\xff" * SECTOR
        yield "erased"
        mid = SECTOR // 2
        flash[start:start+mid] = block[:mid]
        yield "partial"
        flash[start+mid:end] = block[mid:]
        yield "written"
        if sha256(flash[start:end]).digest() != self.digests[index]:
            raise ValueError("readback")
        yield "verified"

    def missing(self, flash):
        for i, digest in enumerate(self.digests):
            start = APP + i * SECTOR
            if sha256(flash[start:start+SECTOR]).digest() != digest:
                yield i


class UpdateModel(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.root = Path(tmp.name)
        cls.ssl("genpkey", "-algorithm", "ED25519", "-out", "test.key")
        cls.ssl("pkey", "-in", "test.key", "-pubout", "-out", "test.pub")

    @classmethod
    def ssl(cls, *args):
        return subprocess.check_output(["openssl", *args], cwd=cls.root, stderr=subprocess.PIPE)

    def sign(self, table):
        (self.root / "table").write_bytes(table)
        return self.ssl("pkeyutl", "-sign", "-rawin", "-inkey", "test.key", "-in", "table")

    def verify(self, table, signature):
        (self.root / "table").write_bytes(table)
        (self.root / "sig").write_bytes(signature)
        try:
            self.ssl("pkeyutl", "-verify", "-rawin", "-pubin", "-inkey", "test.pub",
                     "-in", "table", "-sigfile", "sig")
        except subprocess.CalledProcessError:
            return False
        return True

    def test_geometry(self):
        self.assertEqual(BLOCKS, 143)
        self.assertEqual(sum(overlaps(0, END).values()), END)
        self.assertEqual(overlaps(APP, FLASH_SIZE), {"application": 143 * SECTOR})
        self.assertEqual(report()["second_slot_shortfall_even_if_all_data_erased"], 135100)
        self.assertEqual(report()["extension_to_ce000"]["sample 3"], 24576)
        for bounds in ((1, APP), (APP, APP), (-SECTOR, END), (APP, END + SECTOR)):
            with self.assertRaises(ValueError):
                overlaps(*bounds)

    def test_wifi_alignment_and_reserves(self):
        layout = """.ram_text 0x1c00000 0x1aa0
.ram_bss 0x1c01aa0 0x44dc
.data 0x1c08000 0x968
.bss 0x1c08970 0x154b4
.pool 0x1c20000 0x50f30
 0x1c20000 _classic_dma_start = .
 0x1c27ff4 acl_rx_pool_end = ."""
        # The frozen 1.x build reserves 2 KiB of the 0x54000-byte pool.
        self.assertEqual(memory(layout)["remaining_after_reserves"],
                         {"ram_code": 132, "static": 4524, "pool": 10448})
        at_limit = layout.replace("0x50f30", "0x53800")
        self.assertEqual(memory(at_limit)["remaining_after_reserves"]["pool"], 0)
        for old, new in [("0x1c27ff4", "0x1c28000"), ("0x154b4", "0x16661"),
                         ("0x50f30", "0x53801"), ("0x1c01aa0", "0x1c01a90")]:
            with self.assertRaises(ValueError):
                memory(layout.replace(old, new))

    def test_refuse(self):
        table = manifest()
        signature = self.sign(table)
        for bad in (manifest(model=b"OTHER"), manifest(sequence=1), manifest(start=0), manifest(count=144)):
            with self.assertRaises(ValueError):
                Recovery(bad, self.sign(bad), self.verify)
        for bad in (table[:-1], table[:-1] + bytes([table[-1] ^ 1])):
            with self.assertRaises(ValueError):
                Recovery(bad, signature, self.verify)
        agent = Recovery(table, signature, self.verify)
        flash = bytearray(ORIGINAL)
        for i, block in ((-1, IMAGE[-1]), (BLOCKS, IMAGE[0]), (0, IMAGE[1]), (0, IMAGE[0][:-1])):
            with self.assertRaises(ValueError):
                list(agent.steps(flash, i, block))
        self.assertEqual(flash, ORIGINAL)

    def test_interrupted_writes(self):
        table = manifest()
        signature = self.sign(table)
        agent = Recovery(table, signature, self.verify)
        # Independent recovery instance has no volatile transfer cursor.
        reboot = Recovery(table, signature, self.verify)
        flash = bytearray(ORIGINAL)
        cases = 0
        for i, block in enumerate(IMAGE):
            for phase in agent.steps(flash, i, block):
                cut = flash.copy()
                missing = list(reboot.missing(cut))
                self.assertEqual(missing, list(range(i + int(phase in ("written", "verified")), BLOCKS)))
                for j in missing:
                    list(reboot.steps(cut, j, IMAGE[j]))
                self.assertEqual(list(reboot.missing(cut)), [])
                self.assertEqual(cut[:APP], ORIGINAL[:APP])
                self.assertEqual(cut[FLASH_SIZE:], ORIGINAL[FLASH_SIZE:])
                cases += 1
            self.assertEqual(list(agent.steps(flash, i, block)), [])
        self.assertEqual(cases, 572)
        # Failed first boot cannot restore the old app without a source.
        self.assertNotEqual(flash[APP:FLASH_SIZE], ORIGINAL[APP:FLASH_SIZE])
        flash[APP] ^= 1
        self.assertEqual(list(reboot.missing(flash)), [0])

    def test_failed_boot_needs_an_external_recovery_source(self):
        table = manifest()
        agent = Recovery(table, self.sign(table), self.verify)
        flash = bytearray(ORIGINAL)
        for i, block in enumerate(IMAGE):
            list(agent.steps(flash, i, block))
        # Model a separate, trusted USB recovery source after an unhealthy boot.
        # Use a new sequence number to prevent treating rollback as a replay.
        old = [ORIGINAL[i:i+SECTOR] for i in range(APP, FLASH_SIZE, SECTOR)]
        recovery = HEADER.pack(b"FM1-WZ26", 3, APP, BLOCKS) + b"".join(sha256(b).digest() for b in old)
        restore = Recovery(recovery, self.sign(recovery), self.verify, installed=2)
        for i in list(restore.missing(flash)):
            list(restore.steps(flash, i, old[i]))
        self.assertEqual(flash, ORIGINAL)


if __name__ == "__main__":
    unittest.main()

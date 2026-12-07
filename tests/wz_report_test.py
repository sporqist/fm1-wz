#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Disposable signing tests. Set WZ_REPORT_RUN to include the two real WZ26 builds."""
from collections import Counter
import copy
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import wz_report as report


class ReportTest(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.manifest = self.root / "manifest.json"
        self.installer = self.root / "installer"
        self.sig = self.root / "signature"
        self.pub = self.root / "public"
        self.installer.write_bytes(b"test-package")
        self.doc = {"schema": report.SCHEMA, "source": "a" * 40, "edition": "test", "config": {"type": "fixture"},
                    "memory": {"used": {"flash": 89, "static": 12}},
                    "artifacts": {"installer": report.artifact(self.installer.read_bytes()),
                                  "loader": {"sha256": report.ref.OUTPUTS["loader/ota.bin"]}}}

    def ssl(self, *args):
        subprocess.run(["openssl", *args], check=True, cwd=self.root, stderr=subprocess.PIPE)

    def keys(self):
        self.ssl("genpkey", "-algorithm", "ED25519", "-out", "key")
        self.ssl("pkey", "-in", "key", "-pubout", "-out", self.pub)

    def sign(self, doc):
        self.manifest.write_bytes(report.canonical(doc))
        self.ssl("pkeyutl", "-sign", "-rawin", "-inkey", "key", "-in", self.manifest, "-out", self.sig)

    def verify(self):
        return report.verify(self.manifest, self.pub, self.sig, self.installer)

    def test_signature_tamper_and_wrong_key(self):
        self.keys()
        self.sign(self.doc)
        self.assertEqual(self.verify(), self.doc)
        saved = self.manifest.read_bytes()
        self.manifest.write_bytes(saved.replace(b"fixture", b"changed"))
        with self.assertRaises(subprocess.CalledProcessError):
            self.verify()
        self.manifest.write_bytes(saved)
        self.keys()
        with self.assertRaises(subprocess.CalledProcessError):
            self.verify()
        self.sign(self.doc)
        sig = self.sig.read_bytes()
        self.sig.write_bytes(bytes([sig[0] ^ 1]) + sig[1:])
        with self.assertRaises(subprocess.CalledProcessError):
            self.verify()

    def test_installer_substitution_and_unrecognized_loader(self):
        self.keys()
        self.sign(self.doc)
        self.installer.write_bytes(b"test-pacKage")
        with self.assertRaisesRegex(ValueError, "installer"):
            self.verify()
        self.installer.write_bytes(b"test-package")
        self.doc["artifacts"]["loader"]["sha256"] = "0" * 64
        self.sign(self.doc)
        with self.assertRaisesRegex(ValueError, "loader"):
            self.verify()

    def test_different_configs_rejected(self):
        old = copy.deepcopy(self.doc)
        old["config"]["audio_profile"] = True
        with self.assertRaisesRegex(ValueError, "different build configurations"):
            report.compare((self.doc, Counter()), (old, Counter()))

    def test_deltas_include_additions_removals_and_growth(self):
        old = copy.deepcopy(self.doc)
        old["memory"]["used"] = {"flash": 86, "static": 13}
        before = Counter({(".text", "removed"): 11, (".text", "shared"): 22})
        after = Counter({(".text", "new"): 10, (".text", "shared"): 26})
        result = report.compare((self.doc, after), (old, before))
        self.assertEqual(result["regressions"], ["flash"])
        self.assertEqual(result["delta"], {"flash": 3, "static": -1})
        self.assertEqual([s["delta"] for s in result["largest_symbol_changes"]], [-11, 10, 4])

    @unittest.skipUnless(os.getenv("WZ_REPORT_RUN"), "set WZ_REPORT_RUN for real WZ26 artifacts")
    def test_real_packages(self):
        run = Path(os.environ["WZ_REPORT_RUN"]).resolve()
        inputs = report.inputs(run / "sdk")
        current = report.collect(run / "one", inputs)
        old = report.collect(run / "different-path", inputs)
        value = current[0]
        value["comparison"] = report.compare(current, old)
        self.assertFalse(value["comparison"]["regressions"])
        self.assertFalse(value["comparison"]["largest_symbol_changes"])
        self.assertFalse(any(value["comparison"]["delta"].values()))
        self.assertEqual(value["memory"]["free_after_reserves"],
                         dict(static=980, ram_code=132, pool=196, classic_dma=11, flash=784))
        self.assertIsNone(value["memory"]["stacks"]["main"]["runtime_headroom"])
        self.assertNotIn(str(run), str(value))
        folder = run / "one/build/headphone-session-wz26"
        self.installer = folder / "Wanderzirkus-FM1-WZ26.fwsc"
        self.keys()
        self.sign(value)
        self.assertEqual(self.verify(), value)
        command = [sys.executable, "-B", report.__file__, "verify", self.manifest, self.pub, self.sig,
                   self.installer, "--application", folder / "felucca.bin", "--elf", folder / "fit.elf",
                   "--loader", run / "one/build/loader/ota.bin", "--map", folder / "fit.map"]
        subprocess.run(command, check=True)
        # The second build produces the same installer, but its map contains a distinct path.
        command[-1] = run / "different-path/build/headphone-session-wz26/fit.map"
        bad = subprocess.run(command, capture_output=True, text=True)
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn("map differs", bad.stderr)
        image = (folder / "felucca.bin").read_bytes()
        elf = (folder / "fit.elf").read_bytes()
        link_map = (folder / "fit.map").read_text()
        with self.assertRaisesRegex(ValueError, "ELF load"):
            report.inspect(elf, link_map, image[:-1])
        for symbol in ("_guard0", "acl_rx_pool_end"):
            with self.assertRaisesRegex(ValueError, "inconsistent"):
                report.inspect(elf, link_map.replace(symbol + " = ", "wrong = "), image)


if __name__ == "__main__":
    unittest.main()

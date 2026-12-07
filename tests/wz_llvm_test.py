#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise C3's comparison against the probe's saved outputs, without relinking."""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import wz_llvm_probe as probe


class ProbeTest(unittest.TestCase):
    def replay(self, key="", old="", new=""):
        def saved(label, _cmd):
            report = (probe.OUT / (label + ".log")).read_text()
            if label == key:
                self.assertIn(old, report)
                return report.replace(old, new, 1)
            return report
        with patch.object(probe, "run", saved):
            probe.check_assembly()

    def test_original(self):
        self.replay()

    def test_missing_irq_barrier(self):
        with self.assertRaisesRegex(SystemExit, "instructions differ"):
            self.replay("open-dis", "csync", "nop")

    def test_wrong_call(self):
        with self.assertRaisesRegex(SystemExit, "instructions differ"):
            self.replay("open-dis", "<fm1_timer5_irq>", "<fm1_alnk0_irq>")

    def test_wrong_relocation(self):
        with self.assertRaisesRegex(SystemExit, "relocation mismatch"):
            self.replay("fm1_isr-open-rel", "fm1_timer5_irq", "fm1_alnk0_irq")

    def test_wrong_stack(self):
        with self.assertRaisesRegex(SystemExit, "relocation mismatch"):
            self.replay("crt0-open-rel", "_ustack_top", "_sstack_top")


if __name__ == "__main__":
    unittest.main()

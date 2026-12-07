#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the real Ninja runner against tiny inputs without any proprietary SDK."""
from contextlib import chdir
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import wz_incremental as inc


class CacheTest(unittest.TestCase):
    def setUp(self):
        self.cache = Path(self.enterContext(tempfile.TemporaryDirectory())) / "cache"
        self.calls = self.cache.parent / "calls"

    def generate(self, **edits):
        work = Path(self.enterContext(tempfile.TemporaryDirectory()))
        with chdir(work):
            for path in ("assets/fonts/regular.txt", "assets/wanderzirkus-logo.png", "assets/palapa-wz.png",
                         "assets/samples-cc0/kit/test.wav", "tools/gen_waves.py", "tools/sampleio.py"):
                Path(path).parent.mkdir(exist_ok=True, parents=True)
                Path(path).write_text(edits.get(path, "original"))
            for name in ("font", "tables", "samples", "seek"):
                code = f"""from pathlib import Path
import sys
with Path({str(self.calls)!r}).open('a') as f:
    f.write('{name}\\n')
data = Path(sys.argv[1]).read_text() if len(sys.argv) == 3 else ''
Path(sys.argv[-1]).write_text(data + '{name}')
"""
                Path(f"tools/gen_{name}.py").write_text(code + edits.get(name, ""))
            self.calls.write_text("")
            inc.generators(self.cache)
            self.assertEqual(Path("build/gen/felucca_seek.h").read_text(), "samplesseek")
            return sorted(self.calls.read_text().splitlines())

    def test_fresh_relocated_inputs_and_transitive_changes(self):
        self.assertEqual(self.generate(), ["font", "samples", "seek", "tables"])
        self.assertEqual(self.generate(), [])
        self.assertEqual(self.generate(tables="# table change"), ["tables"])
        for path in ("assets/fonts/regular.txt", "assets/palapa-wz.png", "assets/wanderzirkus-logo.png"):
            self.assertEqual(self.generate(**{path: "changed"}), ["font"])
        for path in ("assets/samples-cc0/kit/test.wav", "tools/gen_waves.py", "tools/sampleio.py"):
            self.assertEqual(self.generate(**{path: "changed"}), ["samples", "seek"])
        self.assertEqual(self.generate(seek="# seek change"), ["seek"])
        self.assertEqual(self.generate(), [])

    def test_corrupt_cache_entry_is_rejected(self):
        self.generate()
        marker = next((self.cache / "headers").glob("*.sha256"))
        marker.with_suffix("").write_text("bad")
        with self.assertRaisesRegex(SystemExit, "Corrupt cache entry"):
            self.generate()

    def test_failed_generation_cannot_be_reused(self):
        with self.assertRaises(inc.subprocess.CalledProcessError):
            self.generate(tables="raise SystemExit(4)")
        self.assertEqual(self.generate(), ["font", "samples", "seek", "tables"])


if __name__ == "__main__":
    unittest.main()

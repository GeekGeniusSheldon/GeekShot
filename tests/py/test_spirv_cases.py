# tests/support/spirv_cases.json (read by the renderer's C and the game side's Rust) is what tests/support/spirv_cases.py writes.
from tests.py.support import ROOT
import subprocess
import sys
import unittest

class SpirvCases(unittest.TestCase):
    def test_json_is_the_scripts(self):
        r = subprocess.run([sys.executable, "-I", "-B", str(ROOT / "tests/support/spirv_cases.py"), "--check"],
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

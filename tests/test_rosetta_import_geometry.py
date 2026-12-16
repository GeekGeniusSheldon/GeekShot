"""macOS import alignment and free geometry under a simulated 4 KiB process page (Rosetta 2): CPU arithmetic only."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class RosettaImportGeometryTests(unittest.TestCase):
    def test_geometry(self):
        compiler = shutil.which("clang++") or shutil.which("g++")
        if not compiler:
            self.skipTest("no C++ compiler")
        with tempfile.TemporaryDirectory(prefix="longshot-rosetta-geometry-") as tmp:
            binary = Path(tmp) / "rosetta_import_geometry_test"
            compile = subprocess.run(
                [compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                 "-I", str(ROOT / "gpu" / "vk"), "-I", str(ROOT / "host" / "posix"),
                 str(ROOT / "tests" / "rosetta_import_geometry_test.cpp"), "-o", str(binary)],
                cwd=ROOT, text=True, capture_output=True)
            self.assertEqual(compile.returncode, 0, compile.stderr)
            run = subprocess.run([str(binary)], cwd=ROOT, text=True, capture_output=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn("0 failures", run.stdout)


if __name__ == "__main__":
    raise SystemExit(unittest.main(verbosity=1))

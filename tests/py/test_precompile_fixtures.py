# The precompile's standalone fixtures under tests/ (the hand-off, its giant and heavy compiles, tries alone, the slow list, the
# compiler service's reach, Metal's binary archives and cache folder): each script builds its C++ fixture against the real headers
# and runs it. Run here so that `mise run test` (py) reaches them. A missing C++ compiler skips them all; missing Vulkan headers
# skip those that need them.
import os
import shutil
import subprocess
import sys
import unittest

from tests.py.support import ROOT, load

# (script, needs the Vulkan headers)
FIXTURES = [
    ("tests/test_precompile_handoff.py", True),
    ("tests/test_admission_handoff.py", True),
    ("tests/test_giant_memory.py", True),
    ("tests/test_giant_alone.py", False),
    ("tests/test_retry_alone.py", False),
    ("tests/test_slow_first.py", False),
    ("tests/test_service_reach.py", False),
    ("tests/test_metal_archive.py", False),
    ("tests/test_metal_cache_dir.py", False),
]


def cxx():
    return os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++") or ""


def vulkan_headers():
    return load("tests/test.py", "ls_test_driver").tools()["LS_VULKAN_HEADERS"]


class PrecompileFixtures(unittest.TestCase):
    def test_registered_scripts_exist(self):
        for script, _ in FIXTURES:
            self.assertTrue((ROOT / script).is_file(), script)

    def test_fixtures(self):
        compiler = cxx()
        if not compiler:
            self.skipTest("no C++ compiler")
        headers = vulkan_headers()
        for script, needs_headers in FIXTURES:
            with self.subTest(script=script):
                if needs_headers and not headers:
                    self.skipTest("no Vulkan headers (mise run test-deps)")
                args = [sys.executable, "-I", "-B", str(ROOT / script), "--cxx", compiler]
                if needs_headers:
                    args += ["--headers", headers]
                r = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=900)
                self.assertEqual(r.returncode, 0, "%s failed:\n%s%s" % (script, r.stdout[-4000:], r.stderr[-4000:]))


if __name__ == "__main__":
    unittest.main()

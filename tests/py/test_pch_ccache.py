"""The C/C++ checks' build rules (tests/CMakeLists.txt): no precompiled header is compiled through ccache, what uses one is.

A .pch holds its inputs' absolute paths, but under CI's CCACHE_BASEDIR checkouts at different paths share one result: a
runner is served another's .pch, which clang refuses ("malformed or corrupted AST file", issue #4071). Only configured,
never built."""
import json
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.py.support import ROOT

LAUNCHER = "ls_launcher=ccache"   # (cmake -E env's argument: a launcher every PC has, known by its text)
LIBS = ("ls_recompiler", "ls_recompiler_maxwell")


class PrecompiledHeaders(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cmake, ninja = shutil.which("cmake"), shutil.which("ninja")
        if not cmake or not ninja:
            raise unittest.SkipTest("cmake and ninja (mise install)")
        build = Path(tempfile.mkdtemp(prefix="ls-py-"))
        cls.addClassCleanup(shutil.rmtree, build, True)
        launcher = ";".join((Path(cmake).as_posix(), "-E", "env", LAUNCHER))
        args = [cmake, "-S", str(ROOT / "tests"), "-B", str(build), "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=" + ninja,
                "-DLS_PCH=ON", "-DLS_SPIRV_HEADERS=" + build.as_posix(),   # (any folder: the recompiler libraries need one)
                "-DCMAKE_C_COMPILER_LAUNCHER=" + launcher, "-DCMAKE_CXX_COMPILER_LAUNCHER=" + launcher]
        if not os.environ.get("CXX") and shutil.which("clang++"):   # (as tests/test.py picks it)
            args += ["-DCMAKE_CXX_COMPILER=clang++", "-DCMAKE_C_COMPILER=clang"]
        for cmd in (args, [ninja, "-C", str(build), "-t", "compdb"]):
            r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
            if r.returncode:
                raise AssertionError("%s failed:\n%s" % (cmd[0], (r.stdout + r.stderr)[-4000:]))
        edges = [(e["output"].replace("\\", "/"), e["command"].replace("\\", "/"))
                 for e in json.loads(r.stdout[r.stdout.index("["):])]   # (after ninja's "Entering directory" line)
        cls.headers = {o: c for o, c in edges if re.search(r"/cmake_pch\.hxx\.(pch|gch)$", o)}
        cls.objects = {lib: {o: c for o, c in edges if re.match(r"CMakeFiles/%s\.dir/.*\.cpp\.(o|obj)$" % lib, o)}
                       for lib in LIBS}
        found = "".join(p.read_text(encoding="utf-8", errors="replace")
                        for p in build.glob("CMakeFiles/*/CMakeCXXCompiler.cmake"))
        cls.clang = re.search(r'CMAKE_CXX_COMPILER_ID "\w*Clang"', found) is not None

    def test_no_header_goes_through_the_cache(self):
        self.assertTrue(self.headers)
        self.assertEqual([o for o, c in self.headers.items() if LAUNCHER in c], [])

    def test_the_recompiler_files_use_one_and_are_cached(self):
        for lib in LIBS:
            with self.subTest(lib=lib):
                objects = self.objects[lib]
                self.assertTrue(objects)
                self.assertEqual([o for o, c in objects.items() if LAUNCHER not in c], [])
                used = {o: re.search(r"CMakeFiles/\w+\.dir/cmake_pch\.hxx", c) for o, c in objects.items()}
                headers = {m.group() for m in used.values() if m}
                self.assertEqual(len(headers), 1, headers)
                self.assertTrue({h + ext for h in headers for ext in (".pch", ".gch")} & set(self.headers), headers)
                without = sorted(o.rsplit("/", 1)[1] for o, m in used.items() if not m)
                self.assertEqual([o for o in without if not o.startswith("msl_")], [])

    def test_a_header_is_the_same_bytes_every_build(self):
        # (ccache hashes the header for each file using it: with its inputs' times in it, none of them would hit)
        if not self.clang:
            self.skipTest("clang's -fno-pch-timestamp")
        self.assertEqual([o for o, c in self.headers.items() if "-fno-pch-timestamp" not in c], [])


if __name__ == "__main__":
    unittest.main()

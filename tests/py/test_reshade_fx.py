# The real ReShade FX compiler, the built-in presets and the include bounds (scripts/reshade/check_fx.py). Skipped
# without a C++ compiler, cargo (or LONGSHOT_RESHADE_PREPROCESSOR, check_fx.py's preprocessor built already) or the
# SPIR-V headers.
from tests.py.support import ROOT
import importlib.util
import os
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

def spirv_headers():
    spec = importlib.util.spec_from_file_location("ls_test_driver", ROOT / "tests" / "test.py")
    driver = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(driver)
    inc = driver.headers("LONGSHOT_SPIRV_HEADERS", "spirv-headers", "spirv/unified1/spirv.h", "spirv-headers")
    if not inc:
        return None
    for d in (Path(inc), Path(inc) / "spirv" / "unified1"):
        if (d / "spirv.hpp").is_file():
            return d
    return None

class ReshadeFx(unittest.TestCase):
    def test_check_fx(self):
        cxx, cargo, headers = shutil.which("clang++") or shutil.which("g++"), shutil.which("cargo"), spirv_headers()
        cargo = cargo or ("cargo" if os.environ.get("LONGSHOT_RESHADE_PREPROCESSOR") else None)
        if not (cxx and cargo and headers):
            self.skipTest("needs a C++ compiler, cargo and the SPIR-V headers")
        r = subprocess.run([sys.executable, "-I", "-B", str(ROOT / "scripts/reshade/check_fx.py"), "--spirv-headers", str(headers),
                            "--cxx", cxx, "--cargo", cargo], capture_output=True, text=True, timeout=1800)
        self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-4000:])

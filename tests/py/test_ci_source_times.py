# scripts/ci_source_times.py: after a restored cargo target folder, unchanged files (tracked and generated shaders) are
# dated back so cargo skips them, changed ones are left new.
import os
import shutil
import subprocess
import sys
import unittest

from tests.py.support import ROOT, temp_repo

OLD = 946684800


@unittest.skipUnless(shutil.which("git"), "no git")
class SourceTimes(unittest.TestCase):
    def run_tool(self, *args):
        r = subprocess.run([sys.executable, "-I", str(ROOT / "scripts" / "ci_source_times.py"), *args], cwd=self.tree,
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)

    def write(self, rel, text):
        (self.tree / rel).parent.mkdir(parents=True, exist_ok=True)
        (self.tree / rel).write_text(text, encoding="utf-8")

    def dated(self, rel):
        return (self.tree / rel).stat().st_mtime == OLD

    def test_record_and_apply(self):
        self.tree = t = temp_repo(self, {".gitignore": "gen/\n*_spv.h\n", "src/lib.rs": "pub fn a() {}\n",
                                         "src/changed.rs": "pub fn b() {}\n", "gpu/vk/shaders/blit.comp": "void main() {}\n"})
        generated = {"gen/shaders/mods/fx.spv": "spv", "gpu/vk/shaders/blit_spv.h": "const int x;\n"}

        def gen_shaders(changed=None):
            for rel, text in generated.items():
                self.write(rel, changed if rel == changed else text)
            self.write("gen/shaders/STAMP", "glslang 1\nout  gpu/vk/shaders/blit_spv.h\n")
        gen_shaders()
        target = t / "target"
        target.mkdir()
        self.run_tool("record", str(target))
        self.write("src/changed.rs", "pub fn c() {}\n")
        gen_shaders(changed="gen/shaders/mods/fx.spv")
        for rel in ["src/lib.rs", "gpu/vk/shaders/blit.comp"]:
            os.utime(t / rel)
        self.run_tool("apply", str(target))
        for rel in ["src/lib.rs", "gpu/vk/shaders/blit.comp", "gpu/vk/shaders/blit_spv.h", "gen/shaders/STAMP"]:
            self.assertTrue(self.dated(rel), rel)
        for rel in ["src/changed.rs", "gen/shaders/mods/fx.spv"]:
            self.assertFalse(self.dated(rel), rel)
        release = target / "release"
        release.mkdir()
        self.run_tool("record", str(release))
        self.write("src/changed.rs", "pub fn d() {}\n")
        self.run_tool("record", str(target))
        self.write("src/changed.rs", "pub fn c() {}\n")
        os.utime(t / "src/changed.rs")
        os.utime(t / "src/lib.rs")
        self.run_tool("apply", str(target), str(release))
        self.assertTrue(self.dated("src/lib.rs"))
        self.assertFalse(self.dated("src/changed.rs"))
        os.utime(t / "src/changed.rs")
        self.run_tool("apply", str(release))
        self.assertTrue(self.dated("src/changed.rs"))
        shutil.rmtree(release)
        shutil.rmtree(t / "gen")
        (t / "gpu/vk/shaders/blit_spv.h").unlink()
        self.run_tool("record", str(target))
        self.run_tool("apply", str(target))

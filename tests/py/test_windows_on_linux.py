# Longshot's Windows files are made on Linux: no workflow asks for a Windows runner (it would queue forever), the
# Linux llvm-mingw is tools.lock's, the bundle's dav1d has its recipe, and ci.yml runs the renderer's build check.
from tests.py.support import ROOT, load
import json
import os
from pathlib import Path
import re
import unittest

WORKFLOWS = ROOT / ".forgejo" / "workflows"

def module(name, path):
    return load(path, name)

class WindowsOnLinuxTests(unittest.TestCase):
    def test_no_windows_runner(self):
        for wf in sorted(WORKFLOWS.glob("*.yml")):
            text = wf.read_text(encoding="utf-8")
            with self.subTest(wf.name):
                self.assertIsNone(re.search(r"runs-on:.*windows", text, re.I))
                self.assertIsNone(re.search(r"^\s*-?\s*os:\s*windows", text, re.I | re.M))

    def test_linux_llvm_mingw_is_tools_lock_release(self):
        package = module("longshot_build_under_test", ROOT / "scripts" / "longshot_builder.py")
        lock = (ROOT / "tools.lock").read_text(encoding="utf-8").splitlines()
        windows = [l.split()[2] for l in lock if l.startswith("tool llvm-mingw ") and l.split()[3] == "windows-x64"]
        version, prefix, sha256, url = package.linux_llvm_mingw()
        self.assertEqual(len(windows), 1)
        self.assertTrue(windows[0].startswith(version + "-"), (windows, version))
        self.assertEqual(prefix, "llvm-mingw-%s-ucrt-ubuntu-22.04-x86_64" % version)
        self.assertRegex(sha256, r"^[0-9a-f]{64}$")
        self.assertEqual(url, "https://github.com/mstorsjo/llvm-mingw/releases/download/%s/%s.tar.xz" % (version, prefix))

    def test_llvm_mingw_is_the_linux_build_in_ci(self):
        text = (WORKFLOWS / "vulkan-dlss.yml").read_text(encoding="utf-8")
        self.assertNotIn("NUMBER_OF_PROCESSORS", text)   # (Windows' own variable)
        for line in re.findall(r"^(?![ \t]*#).*longshot_builder\.py llvm-mingw.*", text, re.M):
            self.assertIn("--host linux", line)

    def test_dav1d_is_the_bundles(self):
        self.assertTrue((ROOT / "builder" / "tools" / "windows-x64" / "dav1d.sh").is_file())

    def test_the_back_end_is_checked_in_ci_not_in_a_release(self):
        ci = (WORKFLOWS / "ci.yml").read_text(encoding="utf-8")
        job = ci[ci.index("\n  renderer:\n"):]
        job = job[:job.index("\n\n  # ")]
        self.assertIn("needs.plan.outputs.renderer == 'true'", job)
        self.assertIn("runs-on: ci", job)
        self.assertNotRegex(job, r"runs-on: *(release|deploy)")
        self.assertIn("--system linux-x64", job)
        self.assertIn("RX_TARGET: windows", job)
        self.assertEqual(job.count('"$BUILDER" dev compile --only renderer'), 2)   # (a function each for Linux and Windows)
        self.assertEqual(re.findall(r"^ *compile (\S+) (\S+)", job, re.M),
                         [("linux", "longshot_vk.so"), ("linux-fsr4", "longshot_vk.so"), ("windows", "longshot_vk.dll"),
                          ("windows-fsr4", "longshot_vk.dll")])
        self.assertEqual(job.count("--upscaler fsr4 || failed=1"), 2)
        self.assertIn('if [ "$TIER" = main ] || [ "$FSR4" = true ]; then', job)
        self.assertIn('grep -q "with AMD FSR 4"', job)
        self.assertEqual(job.count("if: ${{ !cancelled() && needs.plan.outputs.tier == 'main' }}"), 4)
        windows = ci[ci.index("\n  windows-compile:\n"):]
        windows = windows[:windows.index("\n\n  # ")]
        self.assertIn("--dirs host,game,gpu", windows)
        self.assertIn("RX_TARGET: windows", windows)
        self.assertIn("scripts/ci_shaders.sh", windows)   # (the plan checks gen/shaders/STAMP)

    def test_the_windows_compile_check_takes_the_folders_asked_for(self):
        import sys
        sys.path.insert(0, str(ROOT / "scripts"))
        try:
            check = module("check_host_compile_under_test", ROOT / "scripts" / "check_host_compile.py")
        finally:
            sys.path.pop(0)
        root = "/home/a person/My Projects/Longshot"
        units = ("host/a.c", "game/b.cpp", "gpu/vk/c.cpp", "third_party/d.c", "host/e.h")
        argv = lambda n: ["clang", "-I%s/host" % root, '-DLONGSHOT_VERSION="v3.1 (source)"', "-c", "%s/%s" % (root, n),
                          "-o", "%s/build/obj/x.o" % root]
        plan = "".join(json.dumps({"fate": "compile", "name": Path(n).name, "source": "%s/%s" % (root, n),
                                   "argv": argv(n)}) + "\n" for n in units)
        got = lambda dirs: check.host_commands(plan, dirs, root=root)
        names = lambda dirs: [Path(s).relative_to(root).as_posix() for s, _ in got(dirs)]
        self.assertEqual(names(check.DIRS), ["host/a.c", "game/b.cpp"])
        self.assertEqual(names(("host", "game", "gpu")), ["host/a.c", "game/b.cpp", "gpu/vk/c.cpp"])
        self.assertEqual(got(check.DIRS)[0][1], argv("host/a.c"))
        self.assertEqual(check.syntax_only(argv("host/a.c")),
                         ["clang", "-I%s/host" % root, '-DLONGSHOT_VERSION="v3.1 (source)"', "%s/host/a.c" % root,
                          "-fsyntax-only"])
        # (Windows' extended-length paths: a UNC checkout's \\?\UNC\ is its ordinary \\server\share, in the sources
        # matched and in the arguments clang is given)
        self.assertEqual(check.plain(r"\\?\UNC\srv\share\ls\host\a.c"), r"\\srv\share\ls\host\a.c")
        self.assertEqual(check.plain(r"\\?\C:\ls\host\a.c"), r"C:\ls\host\a.c")
        self.assertEqual(check.plain(r"-I\\?\unc\srv\share\ls\host"), r"-I\\srv\share\ls\host")
        self.assertEqual(check.syntax_only(["clang", r"-I\\?\UNC\srv\s\host", "-c", r"\\?\UNC\srv\s\host\a.c"]),
                         ["clang", r"-I\\srv\s\host", r"\\srv\s\host\a.c", "-fsyntax-only"])
        unc = r"\\srv\share\ls"
        plan_unc = json.dumps({"fate": "compile", "name": "a.c", "source": "\\\\?\\UNC\\srv\\share\\ls\\host\\a.c",
                               "argv": ["clang"]}) + "\n"
        if os.name == "nt":
            self.assertEqual(len(check.host_commands(plan_unc, ("host",), root=unc)), 1)
        else:   # (here a backslash is no separator: the match is by the text plain makes)
            self.assertTrue(check.plain(json.loads(plan_unc)["source"]).startswith(unc + "\\host\\"))
        self.assertIn('"--json"', (ROOT / "scripts" / "check_host_compile.py").read_text(encoding="utf-8"))
        self.assertIn('"--json"', (ROOT / "builder" / "crates" / "build-compile" / "examples" / "plan.rs")
                      .read_text(encoding="utf-8"))
        changes = module("ci_changes_under_test", ROOT / "scripts" / "ci_changes.py")
        for f in ("gpu/vk/vk_draw.cpp", "host/hos_tracy.h", "host/posix/win32_posix.c", "tools.lock", "builder/Cargo.toml",
                  "third_party/fonts/README.md", ".forgejo/workflows/ci.yml"):
            self.assertTrue(changes.needs_renderer([f]), f)
        for f in ("docs/dev/reference/ci.md", "host/hos_main.c", "game/crates/game-core/src/lib.rs", "website/index.html",
                  ".forgejo/workflows/release.yml"):
            self.assertFalse(changes.needs_renderer([f]), f)
        self.assertTrue(changes.needs_renderer([]))   # (no file: unsure, it runs)

"""No build script in the workspace depends on host-sys.

host-sys declares the C host's `hos_*` functions, which only the game's own link resolves. A build script is a program
of its own with no C host: on Windows its link pulls host-sys's objects in and stops on their `hos_*` symbols (LNK2019,
then LNK1120), where Linux's linker leaves the unused objects out. This is what stopped `longshot-game`'s build script
when `content` (which depends on host-sys) became one of its build-dependencies.

The check asks cargo for everything that reaches host-sys through normal and build edges (every target's, or this PC's
when cargo's cache lacks some), and fails
on a `[build-dependencies]` edge among them, naming the build script's crate.

Run: python -I tests/test_build_scripts_host.py
"""

import shutil
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class BuildScriptsHostTest(unittest.TestCase):

    @unittest.skipUnless(shutil.which("cargo"), "no cargo")
    def test_no_build_script_reaches_host_sys(self):
        # (every target's dependencies when cargo's cache has them all, so a Windows-only build-dependency shows on
        # Linux too; else this PC's target's)
        for target in (["--target", "all"], []):
            r = subprocess.run(["cargo", "tree", "--workspace", "--invert", "host-sys", "--edges", "normal,build",
                                "--locked", "--offline", "--charset", "utf8", "--format", "{p}", *target],
                               cwd=ROOT, capture_output=True, encoding="utf-8", timeout=600)
            if r.returncode == 0 or "offline" not in r.stderr:
                break
        if r.returncode != 0 and "offline" in r.stderr:
            self.skipTest("the crates are not in cargo's cache (run cargo fetch)")
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = r.stdout.splitlines()
        self.assertTrue(lines and lines[0].startswith("host-sys "), r.stdout[:500])
        # (inverted, a crate's dependents are listed under it: the crates listed under a [build-dependencies] header,
        # at its column, are crates whose build scripts depend on the crate above the header)
        scripts = []
        for i, line in enumerate(lines):
            if line.strip(" │") != "[build-dependencies]":
                continue
            col = line.index("[")
            for below in lines[i + 1:]:
                if below[col:col + 1] in ("├", "└"):
                    scripts.append(below[col:].lstrip("├└─ ").split(" ")[0])
                elif below[col:col + 1] != "│":
                    break
        self.assertEqual(scripts, [], "these crates' build scripts depend on host-sys, which a build script cannot "
                         "link on Windows: " + ", ".join(scripts))


if __name__ == "__main__":
    unittest.main()

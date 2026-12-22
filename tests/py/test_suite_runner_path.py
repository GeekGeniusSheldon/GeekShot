"""tests/test.py finds the checkout's own llvm-mingw on Windows: a machine whose only clang is the one the checkout
downloads runs `mise run test` without adding tools/llvm-mingw/bin to PATH by hand"""
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from tests.py.support import load

runner = load("tests/test.py", "ls_test_runner_path")


class BundledLlvmPath(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.bin = self.root / "tools" / "llvm-mingw" / "bin"

    def add(self, windows=True, which=None, exe=True):
        if exe:
            self.bin.mkdir(parents=True)
            (self.bin / "clang++.exe").write_text("")
        env = {"PATH": "x"}
        with mock.patch.object(runner.shutil, "which", return_value=which):
            runner.add_bundled_llvm(env, self.root, windows)
        return env["PATH"]

    def test_prepended_when_clang_is_not_on_path(self):
        self.assertEqual(self.add(), str(self.bin) + os.pathsep + "x")

    def test_left_alone_when_clang_is_on_path(self):
        self.assertEqual(self.add(which="/usr/bin/clang++"), "x")

    def test_left_alone_off_windows(self):
        self.assertEqual(self.add(windows=False), "x")

    def test_left_alone_without_the_bundled_clang(self):
        self.assertEqual(self.add(exe=False), "x")


class MainSetsUpPath(unittest.TestCase):
    def test_cpp_job_sees_the_bundled_clang_when_it_starts(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bin_dir = root / "tools" / "llvm-mingw" / "bin"
            bin_dir.mkdir(parents=True)
            (bin_dir / "clang++.exe").write_text("")
            real = runner.add_bundled_llvm
            seen = []

            def cpp_job(*args):
                seen.append(os.environ["PATH"])

            with mock.patch.dict(os.environ, {"PATH": "x"}), \
                    mock.patch.object(runner.sys, "argv", ["test.py", "cpp"]), \
                    mock.patch.object(runner.shutil, "which", return_value=None), \
                    mock.patch.object(runner, "add_bundled_llvm", lambda env: real(env, root, True)), \
                    mock.patch.object(runner, "untracked", return_value=None), \
                    mock.patch.object(runner, "run_cpp", cpp_job), \
                    mock.patch.object(runner, "say"):
                runner.main()
        self.assertEqual(seen, [str(bin_dir) + os.pathsep + "x"])

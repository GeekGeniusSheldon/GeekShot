"""tests/run_all.py's run controls, on tiny made-up checks in a scratch repository with a copy of the runner: --budget
leaves out the checks whose times are over it, --skip-alone the RUN_ALL_ALONE ones; --deadline stops a running check
at it, starts none after it, prints the whole summary and fails the run, and stops a slow preparation (a stand-in
cargo for gen-shaders) with the processes it started, saying so in the summary; a failure's first error line is printed when it
ends; each check gets LONGSHOT_CHECK_JOBS; --times files merge (a later one wins) and drop checks no longer in the tree;
--times-out writes the run's times.

python -I -B tests/test_run_all_flags.py
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
CHECKS = {
    "test_a_slow.py": "import time\nprint('started', flush=True)\ntime.sleep(60)\n",
    "test_b_fast.py": "print('ok')\n",
    "test_c_alone.py": "RUN_ALL_ALONE = True\nprint('ok')\n",
    "test_d_fails.py": "import sys\nprint('setting up')\nprint('error: the thing is broken')\nsys.exit(1)\n",
    "test_e_jobs.py": ("import os, sys\nwant = max(1, (os.cpu_count() or 2) // 2)\n"
                       "got = os.environ.get('LONGSHOT_CHECK_JOBS')\n"
                       "sys.exit(0 if got == str(want) else 'error: LONGSHOT_CHECK_JOBS=%s, not %d' % (got, want))\n"),
    "test_f_two.py": "import time\ntime.sleep(2.2)\n",
}


class Flags(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        tree = cls.tree = Path(cls.tmp.name)
        (tree / "tests").mkdir()
        for f in ("run_all.py", "compiler_command.py"):
            shutil.copy(ROOT / "tests" / f, tree / "tests" / f)
        for name, text in CHECKS.items():
            (tree / "tests" / name).write_text(text, encoding="utf-8")
        git = ["git", "-c", "user.name=t", "-c", "user.email=t@example.invalid"]
        for cmd in (["init", "-q"], ["add", "-A"], ["commit", "-qm", "t"]):
            subprocess.run(git + cmd, cwd=tree, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        cls.times = tree / "times.json"
        cls.times.write_text(json.dumps({"linux": {"tests/test_a_slow.py": 100, "tests/test_gone.py": 50},
                                         "windows": {"tests/test_a_slow.py": 100}}), encoding="utf-8")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_all(self, *args, timeout=60):
        env = {k: v for k, v in os.environ.items() if not k.startswith(("GITHUB_", "LONGSHOT_"))}
        env["LONGSHOT_CHECK_CACHE"] = "0"
        r = subprocess.run([sys.executable, "-I", "-B", str(self.tree / "tests" / "run_all.py"), *args], cwd=self.tree,
                           env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=timeout)
        return r.returncode, r.stdout, r.stderr

    def listed(self, *args):
        code, out, err = self.run_all("--list", *args)
        self.assertEqual(code, 0, err)
        return [line for line in out.splitlines() if line.startswith("tests/test_")]

    def test_budget(self):
        self.assertIn("tests/test_a_slow.py", self.listed())
        got = self.listed("--budget", "10", "--times", str(self.times))
        self.assertNotIn("tests/test_a_slow.py", got)
        self.assertIn("tests/test_b_fast.py", got)   # (no time: 1 s)
        self.assertNotIn("tests/test_b_fast.py", self.listed("--budget", "0.5", "--times", str(self.times)))

    def test_skip_alone(self):
        self.assertIn("tests/test_c_alone.py", self.listed())
        self.assertNotIn("tests/test_c_alone.py", self.listed("--skip-alone"))

    def test_write_times_needs_a_full_run(self):
        # (a run that leaves checks out would write a file without them: --times-out FILE is for such a run)
        for extra in (["--budget", "10"], ["--skip-alone"]):
            code, _, err = self.run_all("--write-times", *extra)
            self.assertEqual(code, 2, extra)
            self.assertIn("--times-out", err, extra)

    def test_deadline(self):
        t = time.time()
        code, out, err = self.run_all("--jobs", "1", "--deadline", "3", "--exact", "tests/test_a_slow.py",
                                      "tests/test_b_fast.py", "--times", str(self.times))
        took = time.time() - t
        self.assertEqual(code, 1, out + err)
        self.assertLess(took, 30, out)                                   # (not the slow check's 60 s)
        self.assertRegex(out, r"TIMEOUT +\d+\.\ds  tests/test_a_slow\.py")
        self.assertIn("stopped at the --deadline", out)
        self.assertIn("started", out)                                    # (its output so far, in the summary)
        self.assertIn("not started: the --deadline had passed", out)    # (test_b_fast: after the slow one)
        self.assertRegex(out, r"\n0 passed, 1 failed, 1 skipped in \d+ s .*--deadline")

    def test_failure_printed_when_it_ends(self):
        code, out, err = self.run_all("--exact", "tests/test_d_fails.py")
        self.assertEqual(code, 1, err)
        head = out[:out.index("\n==== ")]   # (before the whole outputs at the end)
        self.assertRegex(head, r"FAIL +\d+\.\ds  tests/test_d_fails\.py\n +error: the thing is broken\n")

    def test_check_jobs(self):
        code, out, err = self.run_all("--jobs", "2", "--exact", "tests/test_e_jobs.py")
        self.assertEqual(code, 0, out + err)

    def test_times_out_and_merge(self):
        out_file = self.tree / "out.json"
        code, out, err = self.run_all("--exact", "tests/test_f_two.py", "tests/test_b_fast.py", "--times-out", str(out_file))
        self.assertEqual(code, 0, out + err)
        mine = json.loads(out_file.read_text(encoding="utf-8"))
        os_name = "windows" if os.name == "nt" else "linux"
        # (every check that ran, a fast one too: CI's merge then drops a check that got fast, scripts/ci_merge_times.py)
        self.assertEqual(sorted(mine[os_name]), ["tests/test_b_fast.py", "tests/test_f_two.py"])
        self.assertLess(mine[os_name]["tests/test_b_fast.py"], 2)
        # (merged: a later file wins; a check gone from the tree is left out)
        sys.path.insert(0, str(self.tree / "tests"))
        try:
            import importlib.util
            spec = importlib.util.spec_from_file_location("run_all_copy", self.tree / "tests" / "run_all.py")
            run_all = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(run_all)
        finally:
            sys.path.pop(0)
        later = self.tree / "later.json"
        later.write_text(json.dumps({os_name: {"tests/test_a_slow.py": 7}}), encoding="utf-8")
        merged = run_all.load_times([str(self.times), str(later), str(out_file)])
        self.assertEqual(merged["tests/test_a_slow.py"], 7.0)
        self.assertIn("tests/test_f_two.py", merged)
        self.assertNotIn("tests/test_gone.py", merged)


@unittest.skipUnless(sys.platform.startswith("linux"), "the processes a run started are ended on Linux")
class SlowPreparation(unittest.TestCase):
    """--deadline covers what the run prepares before any check: a gen-shaders that hangs (a stand-in cargo that
    starts a child of its own and sleeps) is stopped at it with its child, and the summary says so"""

    def test_stopped_at_the_deadline(self):
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp, "tree")
            (tree / "tests").mkdir(parents=True)
            for f in ("run_all.py", "compiler_command.py"):
                shutil.copy(ROOT / "tests" / f, tree / "tests" / f)
            (tree / "tests" / "test_b_fast.py").write_text("print('ok')\n", encoding="utf-8")
            (tree / "builder" / "crates" / "gen-shaders").mkdir(parents=True)
            (tree / "builder" / "crates" / "gen-shaders" / "Cargo.toml").write_text("", encoding="utf-8")
            bin_ = Path(tmp, "bin")
            bin_.mkdir()
            pidfile = Path(tmp, "child.pid")
            (bin_ / "cargo").write_text('#!/bin/sh\nsleep 300 &\necho $! > "$FAKE_CHILD_PID"\nsleep 300\n',
                                        encoding="utf-8")
            (bin_ / "glslangValidator").write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            for f in bin_.iterdir():
                f.chmod(0o755)
            env = {k: v for k, v in os.environ.items() if not k.startswith(("GITHUB_", "LONGSHOT_"))}
            env.update(LONGSHOT_CHECK_CACHE="0", FAKE_CHILD_PID=str(pidfile),
                       PATH=str(bin_) + os.pathsep + env.get("PATH", ""))
            t = time.monotonic()
            r = subprocess.run([sys.executable, "-I", "-B", str(tree / "tests" / "run_all.py"), "--deadline", "3",
                                "--exact", "tests/test_b_fast.py"], cwd=tree, env=env, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, text=True, timeout=120)
            took = time.monotonic() - t
            out = r.stdout + r.stderr
            self.assertEqual(r.returncode, 1, out)
            self.assertLess(took, 30, out)                                      # (not the stand-in's 300 s)
            self.assertIn("gen-shaders stopped at the --deadline", r.stderr)
            self.assertIn("not started: the --deadline had passed", r.stdout)   # (no check after it)
            self.assertRegex(r.stdout, r"\n0 passed, 0 failed, \d+ skipped in \d+ s .*"
                                       r"the --deadline \(3 s\) passed while preparing: gen-shaders stopped")
            child = int(pidfile.read_text(encoding="ascii"))
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline and alive(child):
                time.sleep(0.05)
            self.assertFalse(alive(child), "the stand-in's child still runs")


def alive(pid):
    """Whether pid runs (a zombie, ended and not yet reaped, does not)"""
    try:
        with open("/proc/%d/stat" % pid, "rb") as f:
            return f.read().rsplit(b")", 1)[1].split()[0] != b"Z"
    except OSError:
        return False


if __name__ == "__main__":
    unittest.main(verbosity=1)

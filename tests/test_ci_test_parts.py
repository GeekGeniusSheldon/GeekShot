"""scripts/ci_test_parts.py, the build job's pick of a ready pull request's game-free checks (.forgejo/workflows/ci.yml):
the checks run_all.py --changed picks and every cheap one, in as many parts as their time needs; every check when that
is all of them; the release builder only for the checks that run it. And ci.yml's side: the pick is a ready pull
request's alone, the tests job takes the build job's parts and checks (--exact), main every check in the plan's parts.

    python -I -B tests/test_ci_test_parts.py
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts" / "ci_test_parts.py"
CI = ROOT / ".forgejo" / "workflows" / "ci.yml"
sys.path.insert(0, str(ROOT / "scripts"))
import ci_test_parts as tp  # noqa: E402

TIMES = {"tests/test_slow.py": 900.0, "tests/test_lifter_semantics.py": 750.0, "tests/native_suatom": 650.0,
         "tests/test_mid.py": 60.0, "tests/test_ten.py": 10.0, "tests/test_five.py": 5.0}
EVERY = sorted(TIMES) + ["tests/test_fast.py", "byte-compile"]


class Pick(unittest.TestCase):
    def test_the_changed_checks_and_every_cheap_one(self):
        out = tp.pick(EVERY, ["--changed: 3 files changed since abc, 1 checks read them", "tests/test_mid.py"], TIMES)
        self.assertEqual(set(out["checks"].split()),
                         {"byte-compile", "tests/test_five.py", "tests/test_mid.py", "tests/test_ten.py",
                          "tests/test_fast.py"})
        self.assertEqual(json.loads(out["shards"]), ["1/1"])
        self.assertEqual(out["release"], "false")

    def test_the_parts_follow_the_time(self):
        out = tp.pick(EVERY, ["tests/test_slow.py", "tests/test_lifter_semantics.py"], TIMES)
        # (1667 s of 2377: more than two parts' worth of 792 s each, so three)
        self.assertEqual(json.loads(out["shards"]), ["1/3", "2/3", "3/3"])
        self.assertEqual(out["release"], "true")
        out = tp.pick(EVERY, ["tests/test_slow.py"], TIMES)
        self.assertEqual(json.loads(out["shards"]), ["1/2", "2/2"])

    def test_every_check_is_mains_run(self):
        out = tp.pick(EVERY, EVERY, TIMES)
        self.assertEqual(out["checks"], "")
        self.assertEqual(json.loads(out["shards"]), ["1/3", "2/3", "3/3"])
        self.assertEqual(out["release"], "true")

    def test_a_name_with_a_space_runs_everything(self):
        out = tp.pick(EVERY + ["tests/a check"], [], TIMES)
        self.assertEqual(out["checks"], "")

    def test_a_time_that_is_no_finite_number_is_left_out(self):
        with tempfile.TemporaryDirectory() as tmp:
            f = Path(tmp) / "times.json"
            f.write_text('{"linux": {"a": Infinity, "b": NaN, "c": -1, "d": 4, "e": true, "f": 1' + "0" * 400 + '}}',
                         encoding="utf-8")
            times = tp.load_times([str(f)])
        self.assertEqual(times, {"d": 4.0})
        out = tp.pick(["a", "b", "d", "x"], ["a"], times)   # (no Infinity left to round)
        self.assertTrue(json.loads(out["shards"]))

    def test_the_cheap_line(self):
        out = tp.pick(EVERY, [], TIMES, cheap=5)
        self.assertNotIn("tests/test_ten.py", out["checks"].split())
        self.assertIn("tests/test_five.py", out["checks"].split())

    def test_the_command_line(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / "all").write_text("\n".join(EVERY) + "\n", encoding="utf-8")
            (tmp / "changed").write_text("--changed: 1 files\ntests/test_mid.py\n", encoding="utf-8")
            (tmp / "times.json").write_text(json.dumps({"linux": TIMES, "windows": {"tests/test_five.py": 99}}),
                                            encoding="utf-8")
            env = dict(os.environ, GITHUB_OUTPUT=str(tmp / "gh"))
            r = subprocess.run([sys.executable, "-I", str(SCRIPT), "--all", str(tmp / "all"), "--changed",
                                str(tmp / "changed"), "--times", str(tmp / "times.json")], capture_output=True,
                               text=True, env=env)
            self.assertEqual(r.returncode, 0, r.stderr)
            got = dict(line.split("=", 1) for line in (tmp / "gh").read_text().splitlines())
            self.assertEqual(got["shards"], '["1/1"]')
            self.assertIn("tests/test_mid.py", got["checks"].split())
            self.assertIn("tests/test_five.py", got["checks"].split())   # (Linux's time, not Windows')


class Workflow(unittest.TestCase):
    def setUp(self):
        text = CI.read_text(encoding="utf-8")
        job = lambda name: re.search(r"(?ms)^  %s:\n(.*?)(?=^  [\w-]+:\n)" % name, text).group(1)  # noqa: E731
        self.build, self.tests = job("build"), job("tests")

    def test_the_build_job_picks_for_a_ready_pull_request_alone(self):
        self.assertIn("AFFECTED: ${{ github.event_name == 'pull_request' && needs.plan.outputs.tier == 'full' }}",
                      self.build)
        self.assertIn('if [ "$AFFECTED" != true ]; then every; exit 0; fi', self.build)
        self.assertIn("--list --strict --skip-alone --changed \"$BASE\"", self.build)
        self.assertIn("scripts/ci_test_parts.py", self.build)
        self.assertIn("shards: ${{ steps.pick.outputs.shards }}", self.build)
        self.assertIn("checks: ${{ steps.pick.outputs.checks }}", self.build)
        # (the release builder on main, or for a check that runs it)
        self.assertIn("needs.plan.outputs.tier == 'main' || steps.pick.outputs.release == 'true'", self.build)

    def test_the_tests_job_takes_the_pick(self):
        self.assertIn("shard: ${{ fromJSON(needs.build.outputs.shards) }}", self.tests)
        self.assertIn("CHECKS: ${{ needs.build.outputs.checks }}", self.tests)
        self.assertIn('args+=(--exact "${names[@]}")', self.tests)


if __name__ == "__main__":
    unittest.main()

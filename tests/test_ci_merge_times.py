"""The Main tier's timings (.forgejo/workflows/ci.yml, the tests job's uploads and the times job; scripts/ci_merge_times.py):
a part whose timings upload fails (the forge answered one with a 502) never fails the run, and the checks it ran keep
their older times instead of being dropped from the saved timings.

    python -I -B tests/test_ci_merge_times.py
"""
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts" / "ci_merge_times.py"
CI = ROOT / ".forgejo" / "workflows" / "ci.yml"


def step(text, name):
    """The workflow step named so, as text (to the next step or job)"""
    m = re.search(r"(?ms)^      - name: " + re.escape(name) + r"\n(.*?)(?=^      - |^  [a-z]|\Z)", text)
    assert m, "no step %r in ci.yml" % name
    return m.group(1)


class Merge(unittest.TestCase):
    def run_merge(self, older, parts, bad=()):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / "parts").mkdir()
            args = [sys.executable, "-I", str(SCRIPT), "--parts", str(tmp / "parts"), "--out", str(tmp / "out.json"),
                    "--github-output", str(tmp / "gh")]
            if older is not None:
                (tmp / "older.json").write_text(json.dumps(older), encoding="utf-8")
                args += ["--older", str(tmp / "older.json")]
            for i, part in enumerate(parts, 1):
                (tmp / "parts" / ("part-%d.json" % i)).write_text(json.dumps(part), encoding="utf-8")
            for name in bad:
                (tmp / "parts" / name).write_text("{not json", encoding="utf-8")
            r = subprocess.run(args, capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            out = json.loads((tmp / "out.json").read_text()) if (tmp / "out.json").exists() else None
            return out, (tmp / "gh").read_text(), r.stdout

    def test_a_missing_part_keeps_its_checks_older_times(self):
        older = {"linux": {"tests/a.py": 10, "tests/b.py": 50, "tests/c.py": 90}}
        out, gh, _ = self.run_merge(older, [{"linux": {"tests/a.py": 12}}])   # (b and c's part never arrived)
        self.assertEqual(out, {"linux": {"tests/a.py": 12, "tests/b.py": 50, "tests/c.py": 90}})
        self.assertIn("merged=true", gh)

    def test_every_part_replaces_the_older_times(self):
        out, _, _ = self.run_merge({"linux": {"tests/a.py": 10}, "windows": {"tests/w.py": 3}},
                                   [{"linux": {"tests/a.py": 4}}, {"linux": {"tests/new.py": 7}}])
        self.assertEqual(out, {"linux": {"tests/a.py": 4, "tests/new.py": 7}, "windows": {"tests/w.py": 3}})

    def test_a_check_that_got_fast_loses_its_older_time(self):
        out, _, _ = self.run_merge({"linux": {"tests/a.py": 40, "tests/b.py": 9}}, [{"linux": {"tests/a.py": 0.8}}])
        self.assertEqual(out, {"linux": {"tests/b.py": 9}})   # (a: now under 2 s, counted as 1 s again)

    def test_no_part_saves_nothing_and_passes(self):
        out, gh, said = self.run_merge({"linux": {"tests/a.py": 10}}, [])
        self.assertIsNone(out)
        self.assertIn("merged=false", gh)
        self.assertIn("no part's timings", said)

    def test_an_unreadable_part_is_left_out(self):
        out, gh, said = self.run_merge(None, [{"linux": {"tests/a.py": 5}}], bad=("part-9.json",))
        self.assertEqual(out, {"linux": {"tests/a.py": 5}})
        self.assertIn("part-9.json left out", said)

    def test_a_time_that_is_no_number_is_left_out(self):
        older = {"linux": {"tests/a.py": "slow", "tests/b.py": 50, "tests/c.py": True, "tests/f.py": float("inf")}}
        out, gh, said = self.run_merge(older, [{"linux": {"tests/d.py": None, "tests/e.py": 6, "tests/g.py": float("nan"),
                                                          "tests/h.py": -3, "tests/i.py": 10 ** 400}}])
        self.assertEqual(out, {"linux": {"tests/b.py": 50, "tests/e.py": 6}})
        self.assertIn("merged=true", gh)
        for check in ("tests/a.py", "tests/c.py", "tests/d.py", "tests/f.py", "tests/g.py", "tests/h.py", "tests/i.py"):
            self.assertIn("%s's time" % check, said)


class Workflow(unittest.TestCase):
    def setUp(self):
        self.ci = CI.read_text(encoding="utf-8")

    def test_a_parts_upload_failing_never_fails_the_part(self):
        self.assertRegex(step(self.ci, "Upload this part's timings"), r"(?m)^        continue-on-error: true$")

    def test_a_lost_upload_never_fails_the_times_job(self):
        self.assertRegex(step(self.ci, "Download the parts' timings"), r"(?m)^        continue-on-error: true$")
        merge = step(self.ci, "Put together")
        self.assertIn("scripts/ci_merge_times.py", merge)
        self.assertIn("--older", merge)
        for name in ("Save the timings", "Keep the timings (a run by hand)"):
            self.assertIn("steps.merge.outputs.merged == 'true'", step(self.ci, name))

    def test_the_older_timings_are_restored_first(self):
        # (from the path they were saved at: actions/cache finds a cache only for the same paths)
        restore = step(self.ci, "Restore the older timings")
        self.assertIn("restore-keys: run-all-times-", restore)
        saved = re.search(r"path: (.*)", step(self.ci, "Save the timings")).group(1)
        self.assertEqual(re.search(r"path: (.*)", restore).group(1), saved)
        self.assertIn("older-times", step(self.ci, "The older timings, aside"))


if __name__ == "__main__":
    unittest.main()

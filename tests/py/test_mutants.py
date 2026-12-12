"""The mutants' verdict (tests/test.py run_verdict) and their output field (tests/tools/cuts.py)"""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from tests.py.support import load

runner = load("tests/test.py", "ls_test_runner")
cuts = load("tests/tools/cuts.py", "ls_cuts")

WANT = r"GPU_CLOCK_MUTANT_CAUGHT: 17 compute units: not"


class RunVerdict(unittest.TestCase):
    def test_matching_output_and_a_normal_failure_is_a_catch(self):
        self.assertIsNone(runner.run_verdict(1, "FAIL ...\nGPU_CLOCK_MUTANT_CAUGHT: 17 compute units: not\n", WANT))

    def test_a_failure_without_its_output_is_no_catch(self):
        why = runner.run_verdict(1, "FAIL  another check\n", WANT)
        self.assertTrue(why.startswith("failed without its output"), why)

    def test_a_crash_is_no_catch_for_a_mutant_that_names_its_output(self):
        why = runner.run_verdict(-11, "GPU_CLOCK_MUTANT_CAUGHT: 17 compute units: not\n", WANT)
        self.assertEqual(why, "crashed (signal 11)")
        with mock.patch.object(runner.os, "name", "nt"):
            self.assertEqual(runner.run_verdict(0xC0000005, WANT, WANT), "crashed (0xC0000005)")
            self.assertEqual(runner.run_verdict(0x80000003, WANT, WANT), "crashed (0x80000003)")
            self.assertIsNone(runner.run_verdict(0xFFFFFFFF, "GPU_CLOCK_MUTANT_CAUGHT: 17 compute units: not", WANT))
            self.assertTrue(runner.run_verdict(3, "", WANT).startswith("failed without its output"))

    def test_a_mutant_without_output_is_caught_by_any_nonzero_status_as_before(self):
        self.assertIsNone(runner.run_verdict(-11, "", None))
        self.assertIsNone(runner.run_verdict(1, "", None))
        self.assertIsNone(runner.run_verdict(1, "", runner.tsv_output("")))   # (a row from before the output column)
        with mock.patch.object(runner.os, "name", "nt"):
            for status in (0xC0000005, 0xC0000409, 0x80000003, 0xFFFFFFFF, 3):
                self.assertIsNone(runner.run_verdict(status, "", None), hex(status))

    def test_a_pass_is_never_a_catch(self):
        self.assertEqual(runner.run_verdict(0, "", None), "PASSES")
        self.assertEqual(runner.run_verdict(0, "GPU_CLOCK_MUTANT_CAUGHT: 17 compute units: not", WANT), "PASSES")


decoded = runner.tsv_output


class OutputField(unittest.TestCase):
    def test_none(self):
        self.assertEqual(cuts._cmake_output("c", {"name": "m"}), "-")
        self.assertIsNone(decoded("-"))
        self.assertIsNone(decoded(""))

    def test_a_literal_hyphen_is_a_pattern_not_none(self):   # (review F11)
        field = cuts._cmake_output("c", {"name": "m", "output": "-"})
        self.assertEqual(field, "2d")
        want = decoded(field)
        self.assertEqual(want, "-")
        self.assertIsNone(runner.run_verdict(1, "a-b", want))
        self.assertTrue(runner.run_verdict(1, "no hyphen here", want).startswith("failed without its output"))
        self.assertTrue(runner.run_verdict(-11, "a-b", want).startswith("crashed"))

    def test_any_character_round_trips_and_matches_only_its_text(self):
        for rx in (r"\[", r"x\]", r"a;b", r"\$<X>", r'"q" \\ [ab]', "\u00e9t\u00e9: \\[1\\]"):
            with self.subTest(rx=rx):
                field = cuts._cmake_output("c", {"name": "m", "output": rx})
                self.assertRegex(field, r"^[0-9a-f]+$")   # (nothing CMake or the TSV could split on)
                self.assertEqual(decoded(field), rx)
        bracket = decoded(cuts._cmake_output("c", {"name": "m", "output": r"\["}))
        self.assertIsNone(runner.run_verdict(1, "ERROR [ here", bracket))
        self.assertTrue(runner.run_verdict(1, "ERROR ] here", bracket).startswith("failed without its output"))

    def test_adjacent_bracket_outputs_stay_apart_in_a_cmake_list(self):
        outs = [r"\[", r"x;y", r"\]", None]
        fields = [cuts._cmake_output("c", {"name": "m", "output": o}) if o is not None else "-" for o in outs]
        cmake = shutil.which("cmake")
        if not cmake:
            self.assertEqual([decoded(f) for f in ";".join(fields).split(";")], outs)
            self.skipTest("no cmake here: the list checked as split by ;")
        with tempfile.TemporaryDirectory() as d:
            script = Path(d) / "list.cmake"
            script.write_text('set(L "%s")\nforeach(k RANGE 0 %d)\n  list(GET L ${k} v)\n  message("${v}")\nendforeach()\n'
                              % (";".join(fields), len(fields) - 1))
            r = subprocess.run([cmake, "-P", str(script)], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual([decoded(f) for f in r.stderr.split()], outs)

    def test_refused(self):
        for bad in ("", ".*", "a?", "x|", "^", "(", "[a"):
            with self.subTest(bad=bad), self.assertRaises(SystemExit):
                cuts._cmake_output("c", {"name": "m", "output": bad})
        with self.assertRaises(SystemExit):   # (a build_fails mutant never runs)
            cuts._cmake_output("c", {"name": "m", "output": "x", "build_fails": True, "build_error": "y"})

class LinePaths(unittest.TestCase):
    """A cut's #line names its source by the path from the build folder, so ccache finds the file there and the cached
    result fits any checkout's location (review F6); across Windows drives, the absolute path (F9)"""
    CUT = {"source": "tests/tools/cuts.py", "whole": True}

    def line_path(self, text):
        return next(line for line in text.splitlines() if line.startswith("#line ")).split('"')[1]

    def test_the_path_is_relative_to_the_build_and_resolves_there(self):
        build = cuts.ROOT / "build" / "a" / "b"
        path = self.line_path(cuts.make("c", self.CUT, build=build))
        self.assertFalse(Path(path).is_absolute(), path)
        self.assertEqual((build / path).resolve(), (cuts.ROOT / "tests/tools/cuts.py").resolve())

    def test_another_drive_gives_the_absolute_path(self):
        with mock.patch.object(cuts.os.path, "relpath", side_effect=ValueError("path is on mount 'D:'")):
            path = self.line_path(cuts.make("c", self.CUT, build=Path("D:/build")))
        self.assertEqual(path, (cuts.ROOT / "tests/tools/cuts.py").as_posix())


if __name__ == "__main__":
    unittest.main()

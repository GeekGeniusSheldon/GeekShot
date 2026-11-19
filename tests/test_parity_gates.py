"""The parity gates (scripts/parity_gates.py, docs/parity-gates.md) without the game: what gate 3 compares exactly and what
within a tolerance (and how two runs of one build widen it), gate 4's save comparison (caption.sav's date and picture left
out, nothing else; ranges two runs of one build differed in left out), gate 5's rules over a log, folders and a process's
threads and children, the noise of runs of one build, and that a game run starts only inside a job of the PC's queue
(--mode shared), never on a RAM file system, with ab putting every run through the queue. Made-up results and saves only.

python -I -B tests/test_parity_gates.py
"""
import contextlib
import copy
import importlib.util
import io
import json
import os
import shutil
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


pg = load("parity_gates", ROOT / "scripts" / "parity_gates.py")
saves = pg.module("longshot_saves")


def point(name, kind="spawn", **kw):
    p = {"name": name, "kind": kind, "map": "KokiriForest_Child", "pos": [1.0, 0.0, 2.0], "facing": 90.0,
         "camera": 45.0, "age": "child", "life": 12, "max_life": 12, "rupees": 0, "event": False, "loading": False,
         "changed": {}, "values": {}, "more": 0}
    p.update(kw)
    return p


def result(points, name="a", error=None):
    return {"scenario_hash": pg.scenario_hash(), "name": name, "checkpoints": points, "error": error,
            "saves": {"path": "saves"}, "log": "log.txt"}


def caption(jpeg, scene=b"KokiriForest", year=2026, second=7):
    """A made-up caption.sav in the layout longshot_saves.py knows (as tests/test_longshot_saves.py makes one)"""
    head = bytearray(saves.CAPTION_JPEG)
    head[:4] = saves.CAPTION_MAGIC
    head[saves.CAPTION_CHECK:saves.CAPTION_CHECK + 4] = saves.CAPTION_JPEG_LEN.to_bytes(4, "little")
    date = {"year": year, "month": 11, "day": 14, "hour": 9, "minute": 41, "second": second}
    for i, (field, key) in enumerate(saves.CAPTION_DATE_KEYS):
        at = 280 + 8 * i
        head[at:at + 8] = key.to_bytes(4, "little") + date[field].to_bytes(4, "little")
    head[saves.CAPTION_SCENE:saves.CAPTION_SCENE + len(scene)] = scene
    head[saves.CAPTION_MAP:saves.CAPTION_MAP + 8] = b"Map_Room"
    head[saves.CAPTION_JPEG_LEN:saves.CAPTION_JPEG] = len(jpeg).to_bytes(4, "little")
    return bytes(head) + jpeg


PROGRESS = bytes(range(256)) * 4


class Behaviour(unittest.TestCase):
    """Gate 3"""

    def check(self, a_points, b_points, noise=None, a_error=None, b_error=None):
        return pg.compare_behaviour(result(a_points, "a", a_error), result(b_points, "b", b_error), noise)

    def test_the_same_run_passes(self):
        pts = [point("start"), point("walk", "moved")]
        verdict, lines = self.check(pts, copy.deepcopy(pts))
        self.assertEqual(verdict, "pass", lines)

    def test_the_game_values_are_exact(self):
        for key, value in (("map", "HyruleField_Child"), ("age", "adult"), ("life", 11), ("max_life", 16),
                           ("rupees", 5)):
            verdict, lines = self.check([point("start")], [point("start", **{key: value})])
            self.assertEqual(verdict, "fail", key)
            self.assertIn(key, "\n".join(lines))

    def test_position_within_its_kinds_tolerance(self):
        verdict, _ = self.check([point("walk", "moved")], [point("walk", "moved", pos=[1.2, 0.0, 2.1])])
        self.assertEqual(verdict, "pass")   # (0.22 m: a walk may start a frame apart)
        verdict, lines = self.check([point("start")], [point("start", pos=[1.2, 0.0, 2.1])])
        self.assertEqual(verdict, "fail")   # (a spawn is a fixed point)
        self.assertIn("pos", lines[-1])

    def test_angles_wrap(self):
        verdict, lines = self.check([point("start", facing=359.5)], [point("start", facing=0.2)])
        self.assertEqual(verdict, "pass", lines)

    def test_noise_widens_never_narrows(self):
        far = [point("start", pos=[1.3, 0.0, 2.0])]
        noise = {"checkpoints": {"start": {"pos": 0.11}}, "flags": [], "runs": ["x", "y"]}
        self.assertEqual(self.check([point("start")], far, noise)[0], "pass")
        noise["checkpoints"]["start"]["pos"] = 0.0
        self.assertEqual(self.check([point("start")], far, noise)[0], "fail")

    def test_flags_exact_and_noise_left_out(self):
        a = [point("start", changed={"0x00000001": 1, "0x00000002": 5})]
        b = [point("start", changed={"0x00000001": 1, "0x00000002": 6})]
        self.assertEqual(self.check(a, b)[0], "fail")
        self.assertEqual(self.check(a, b, {"flags": ["0x00000002"], "checkpoints": {}, "runs": []})[0], "pass")

    def test_a_flag_changed_on_one_side_only_fails(self):
        verdict, lines = self.check([point("start")], [point("start", changed={"0x0000abcd": 1})])
        self.assertEqual(verdict, "fail")
        self.assertIn("only in B", "\n".join(lines))

    def test_values_read_now_win_over_the_last_change(self):
        a = [point("start", changed={"0x00000001": 3}, values={"0x00000001": 0})]
        b = [point("start", values={"0x00000001": 0})]   # (a change and back seen in A only: the value now is the same)
        self.assertEqual(self.check(a, b)[0], "pass")

    def test_unreported_changes_are_inconclusive(self):
        verdict, _ = self.check([point("start", more=3)], [point("start")])
        self.assertEqual(verdict, "inconclusive")

    def test_unfinished_runs(self):
        pts = [point("start"), point("field")]
        self.assertEqual(self.check(pts, pts[:1], b_error="Failed: the game ended")[0], "fail")
        self.assertEqual(self.check(pts[:1], pts, a_error="Failed: the game ended")[0], "inconclusive")
        self.assertEqual(self.check(pts, pts[:1])[0], "fail")

    def test_other_scenarios_are_not_compared(self):
        a, b = result([point("start")]), result([point("start")])
        b["scenario_hash"] = "0" * 16
        self.assertEqual(pg.compare_behaviour(a, b)[0], "inconclusive")


class Saves(unittest.TestCase):
    """Gate 4"""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp)

    def folder(self, name, files):
        for rel, data in files.items():
            p = os.path.join(self.tmp, name, "saves", rel)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "wb") as f:
                f.write(data)
        return os.path.join(self.tmp, name)

    def check(self, fa, fb, noise=None):
        return pg.compare_saves(result([]), self.folder("a", fa), result([]), self.folder("b", fb), noise)

    def test_identical_passes(self):
        files = {"slot_01/progress.sav": PROGRESS, "slot_01/caption.sav": caption(saves.grey_jpeg(64, 32))}
        verdict, lines = self.check(files, dict(files))
        self.assertEqual(verdict, "pass", lines)

    def test_caption_date_and_picture_left_out(self):
        a = {"slot_01/caption.sav": caption(saves.grey_jpeg(64, 32), year=2026, second=7)}
        longer = saves.grey_jpeg(64, 32, level=90)
        longer = longer[:2] + b"\xff\xfe\x00\x05abc" + longer[2:]   # (a comment segment: another picture, another length)
        b = {"slot_01/caption.sav": caption(longer, year=2027, second=9)}
        verdict, lines = self.check(a, b)
        self.assertEqual(verdict, "pass", lines)
        self.assertIn("date and picture", "\n".join(lines))

    def test_caption_place_and_picture_size_compared(self):
        a = {"slot_01/caption.sav": caption(saves.grey_jpeg(64, 32))}
        self.assertEqual(self.check(a, {"slot_01/caption.sav": caption(saves.grey_jpeg(64, 32), scene=b"Market")})[0],
                         "fail")
        self.assertEqual(self.check(a, {"slot_01/caption.sav": caption(saves.grey_jpeg(32, 32))})[0], "fail")

    def test_progress_byte_for_byte(self):
        b = bytearray(PROGRESS)
        b[100] ^= 1
        verdict, lines = self.check({"slot_01/progress.sav": PROGRESS}, {"slot_01/progress.sav": bytes(b)})
        self.assertEqual(verdict, "fail")
        self.assertIn("100-100", "\n".join(lines))
        noise = {"saves": {"slot_01/progress.sav": [[96, 104]]}}
        self.assertEqual(self.check({"slot_01/progress.sav": PROGRESS}, {"slot_01/progress.sav": bytes(b)}, noise)[0],
                         "pass")

    def test_a_file_on_one_side_fails(self):
        verdict, lines = self.check({"slot_01/progress.sav": PROGRESS},
                                    {"slot_01/progress.sav": PROGRESS, "slot_02/progress.sav": PROGRESS})
        self.assertEqual(verdict, "fail")
        self.assertIn("only in B", "\n".join(lines))

    def test_no_save_folder(self):
        a = self.folder("a", {"slot_01/progress.sav": PROGRESS})
        empty = result([])
        empty["saves"] = {"path": None}
        self.assertEqual(pg.compare_saves(result([]), a, empty, a)[0], "fail")
        self.assertEqual(pg.compare_saves(empty, a, result([]), a)[0], "inconclusive")


class NothingStarted(unittest.TestCase):
    """Gate 5"""

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp)
        self.game = os.path.join(self.tmp, "game")
        self.user = os.path.join(self.tmp, "run", "user")
        os.makedirs(os.path.join(self.game, "cache"))
        os.makedirs(self.user)

    def check(self, log, threads=("Game", "sead::MainThread"), children=(), read=True):
        run = os.path.join(self.tmp, "run")
        with open(os.path.join(run, "log.txt"), "w", encoding="utf-8") as f:
            f.write(log)
        r = {"name": "b", "log": "log.txt", "game": self.game, "user": self.user,
             "evidence": {"read": read, "threads": list(threads), "children": list(children), "cwd": self.game}}
        return pg.nothing_started(r, run)

    NONE = "[hos main] mods: none in /x/run/no-mods (a mod: <name>\\romfs)\n[hos main] vk: 10 presents\n"

    def test_a_vanilla_run_passes(self):
        verdict, lines = self.check(self.NONE)
        self.assertEqual(verdict, "pass", lines)

    def test_the_loaders_line_is_required(self):
        self.assertEqual(self.check("[hos main] vk: 10 presents\n")[0], "fail")

    def test_a_run_with_mods_is_not_the_gates(self):
        verdict, _ = self.check(self.NONE.replace("none in", "2 mods from") + "[hos main] mods: a: 3 RomFS files\n")
        self.assertIn(verdict, ("fail", "inconclusive"))

    def test_reserved_lines(self):
        for line in ("[hos main] script runtime: started for 0 mods", "[hos io] modcache: wrote 3 files",
                     "[hos main] broker: started (pid 7)"):
            verdict, lines = self.check(self.NONE + line + "\n")
            self.assertEqual(verdict, "fail", line)

    def test_a_merged_file_cache_folder(self):
        os.makedirs(os.path.join(self.user, "modcache"))
        verdict, lines = self.check(self.NONE)
        self.assertEqual(verdict, "fail")
        self.assertIn("modcache", "\n".join(lines))

    def test_threads_and_children(self):
        self.assertEqual(self.check(self.NONE, threads=("Game", "lsmod-rt"))[0], "fail")
        self.assertEqual(self.check(self.NONE, children=({"pid": 9, "name": "longshot-broker"},))[0], "fail")
        verdict, lines = self.check(self.NONE, children=({"pid": 9, "name": "something"},))
        self.assertEqual(verdict, "pass")
        self.assertIn("not the mod system's", "\n".join(lines))
        self.assertEqual(self.check(self.NONE, read=False)[0], "inconclusive")


class Noise(unittest.TestCase):
    def test_runs_of_one_build(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp)
        runs = []
        for i, (x, flag, byte) in enumerate(((1.0, 5, 0), (1.04, 6, 1))):
            run = os.path.join(tmp, "a-%d" % i)
            os.makedirs(os.path.join(run, "saves", "slot_01"))
            data = bytearray(PROGRESS)
            data[200] = byte
            with open(os.path.join(run, "saves", "slot_01", "progress.sav"), "wb") as f:
                f.write(data)
            r = result([point("walk", "moved", pos=[x, 0.0, 2.0], changed={"0x00000002": flag, "0x00000003": 1})])
            with open(os.path.join(run, "result.json"), "w") as f:
                json.dump(r, f)
            runs.append(run)
        noise = pg.make_noise(runs)
        self.assertEqual(noise["flags"], ["0x00000002"])
        self.assertAlmostEqual(noise["checkpoints"]["walk"]["pos"], 0.04, places=3)
        self.assertEqual(noise["saves"]["slot_01/progress.sav"], [[200, 201]])


class Queue(unittest.TestCase):
    """A game run starts only inside a job of the PC's queue in --mode shared, never on a RAM file system"""

    def call(self, argv, env):
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.dict(os.environ, env, clear=False), contextlib.redirect_stdout(out), \
                contextlib.redirect_stderr(err), mock.patch.object(pg, "ctl", side_effect=AssertionError("started")):
            for k in ("LONGSHOT_JOB", "LONGSHOT_JOB_MODE"):
                if k not in env:
                    os.environ.pop(k, None)
            code = pg.main(argv)
        return code, out.getvalue(), err.getvalue()

    def test_run_refuses_outside_the_queue(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp)
        argv = ["run", "--game", tmp, "--out", tmp, "--name", "a"]
        code, _, err = self.call(argv, {})
        self.assertEqual(code, 2)
        self.assertIn("job_queue.py run", err)
        code, _, err = self.call(argv, {"LONGSHOT_JOB": "1", "LONGSHOT_JOB_MODE": "timing"})
        self.assertEqual(code, 2)
        self.assertIn("--mode shared", err)
        with mock.patch.object(pg, "on_ram", return_value=True):
            code, _, err = self.call(argv, {"LONGSHOT_JOB": "1", "LONGSHOT_JOB_MODE": "shared"})
        self.assertEqual(code, 2)
        self.assertIn("RAM file system", err)

    def test_ab_puts_every_run_through_the_queue(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp)
        with mock.patch.object(pg, "on_ram", return_value=False):   # (the test's own folder may be in a tmpfs /tmp)
            code, out, _ = self.call(["ab", "--a", "main=" + tmp, "--b", "fix=" + tmp, "--out", os.path.join(tmp, "o"),
                                      "--b-env", "HOS_FPS_STEP=1", "--dry-run"], {})
        self.assertEqual(code, 0)
        runs = [line for line in out.splitlines() if "job_queue.py run" in line]
        self.assertEqual(len(runs), 3)   # (A, B, A again)
        for line in runs:
            self.assertIn("--mode shared --", line)
        self.assertIn("--watch-from", runs[1])
        self.assertIn("HOS_FPS_STEP=1", runs[1])
        self.assertNotIn("HOS_FPS_STEP=1", runs[0] + runs[2])


class Scenario(unittest.TestCase):
    def test_steps(self):
        names = [s["name"] for s in pg.SCENARIO]
        self.assertEqual(len(names), len(set(names)))
        self.assertEqual(pg.SCENARIO[0]["do"], "control")
        for s in pg.SCENARIO:
            self.assertIn(s["kind"], pg.TOLERANCE)
            for step in s.get("steps", ()):
                self.assertTrue(1 <= step["frames"] <= 216000 and 0 <= step["at"] <= 216000, step)

    def test_the_runs_settings_are_per_frame_game_time(self):
        self.assertEqual(pg.BASE_ENV["HOS_FPS_STEP"], "0")
        self.assertEqual(pg.BASE_ENV["HOS_REALTIME_STEP"], "0")

    def test_the_loaders_line_is_the_sources(self):
        text = (ROOT / "host" / "mods.c").read_text(encoding="utf-8")
        self.assertIn('hos_log("mods: none in %s', text)
        self.assertIn('hos_log("mods: %d mods from %s', text)


if __name__ == "__main__":
    unittest.main()

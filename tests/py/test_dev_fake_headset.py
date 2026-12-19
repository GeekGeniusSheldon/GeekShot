# `dev.py smoke --headset`'s report (scripts/devtools/fakeheadset.py), game-free: each of its checks passes on what a
# right run leaves and fails, saying what it expected and saw, on what a wrong one leaves; the environment a game run
# gets, the runtime's manifest and build line. Run: python3 -m unittest tests.py.test_dev_fake_headset
#
# A right dump, as these make them (100 x 100 px an eye): the room black; the screen at x 30..69, y 35..64 (40 x 30 px),
# with a picture on it: a colour ramp, many colours and brightnesses; the same picture in both eyes.
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest

from devtools import fakeheadset, gametests, smoke
from tests.py.support import symlink

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

GAME_LOG = "vk: headset: OpenXR runtime Longshot fake headset 1.0.0\nhid: VR controllers in use, as a pad\n"
FAKE_LOG = ("[fake xr] 0.4 s: session state FOCUSED\n"
            "[fake xr] 0.5 s: controllers bound: /interaction_profiles/oculus/touch_controller\n"
            "[fake xr] the session ends: 1800 frames ended (1800 layers: 1800 quad, 0 projection), 0 frames refused\n")
PRESSED = [json.dumps({"f": 0, "cmd": "pad", "frames": 84, "bits": "0x202", "buttons": "B+ZR", "lx": 0, "ly": 32767,
                       "rx": 0, "ry": 0})]
W = H = 100
SCREEN = (30, 69, 35, 64)   # (x0, x1, y0, y1)


def ramp(x, y):
    """The right picture's pixel: a ramp of colours across the screen"""
    return (40 + (x - SCREEN[0]) * 5, 30 + (y - SCREEN[2]) * 6, 120)


def write_dump(folder, eye, pixel=ramp, screen=SCREEN, everywhere=False):
    """An eye's dump: black, the screen's rectangle (everywhere: the whole eye) drawn with pixel(x, y)"""
    data = bytearray(W * H * 3)
    for y in range(H):
        for x in range(W):
            inside = screen and screen[0] <= x <= screen[1] and screen[2] <= y <= screen[3]
            if inside or everywhere:
                c = pixel(x, y)
                data[(y * W + x) * 3:(y * W + x) * 3 + 3] = bytes(c)
    with open(os.path.join(folder, "dump1-%s.ppm" % eye), "wb") as f:
        f.write(b"P6\n%d %d\n255\n" % (W, H) + bytes(data))


def dump_line(folder, eye, screen=SCREEN):
    """The runtime's line about an eye's dump: where the screen (layer 0, a quad) landed in it"""
    x0, x1, y0, y1 = screen if screen else (0, 0, 0, 0)
    pixels = (x1 - x0 + 1) * (y1 - y0 + 1) if screen else 0
    return ("[fake xr] 32.4 s: dump 1, the %s eye: %s (%dx%d), head turned 7.9 degrees; layer 0 quad: %d pixels in x %d..%d, "
            "y %d..%d\n" % (eye, os.path.join(folder, "dump1-%s.ppm" % eye), W, H, pixels, x0, x1, y0, y1))


class Run(unittest.TestCase):
    """A run's folder with both eyes' dumps (right ones unless a test changes one) and the logs"""

    def setUp(self):
        self._dir = tempfile.TemporaryDirectory()
        self.folder = self._dir.name
        self.fake_log = FAKE_LOG + dump_line(self.folder, "left") + dump_line(self.folder, "right")
        write_dump(self.folder, "left")
        write_dump(self.folder, "right")

    def tearDown(self):
        self._dir.cleanup()

    def failed(self, fake_log=None, game_log=GAME_LOG, recording=PRESSED):
        """The checks that failed: {what: expected and seen}"""
        rows = fakeheadset.report(self.fake_log if fake_log is None else fake_log, game_log, recording, self.folder)
        return {what: detail for ok, what, detail in rows if not ok}


class Report(Run):
    def test_a_right_run_passes_every_check(self):
        rows = fakeheadset.report(self.fake_log, GAME_LOG, PRESSED, self.folder)
        self.assertEqual([what for ok, what, _ in rows if not ok], [])
        self.assertEqual(len(rows), 7 + 2 * 6 + 3)   # (the session's seven, six a dump; the eyes' size, place and cells)
        self.assertEqual(fakeheadset.verdict(self.fake_log, GAME_LOG, PRESSED, self.folder), [])

    def test_the_game_never_reached_the_runtime(self):
        failed = self.failed("", "vk: headset: the OpenXR loader ... is not installed: off this run\n", [])
        for what in ("the game reached the fake runtime", "the headset's session reached FOCUSED", "frames were ended",
                     "the presses reached the game's controller No.1", "the left eye's dump was written"):
            self.assertIn(what, failed)

    def test_a_refused_call_fails_it_and_is_named(self):
        log = self.fake_log + "[fake xr] xrEndFrame refused: XR_ERROR_SWAPCHAIN_RECT_INVALID: layer 0: imageRect 0,0 17x9 of 16x9\n"
        self.assertEqual(self.failed(log), {"the runtime refused no call": "expected none, saw 1: xrEndFrame refused: "
                                            "XR_ERROR_SWAPCHAIN_RECT_INVALID: layer 0: imageRect 0,0 17x9 of 16x9"})

    def test_no_frames(self):
        """A run that ended no frame fails "frames were ended", saying it saw 0"""
        log = self.fake_log.replace("1800 frames ended", "0 frames ended")
        self.assertEqual(self.failed(log), {"frames were ended": "expected 1 or more, saw 0"})

    def test_the_presses_must_reach_the_pad(self):
        held_alone = [json.dumps({"cmd": "pad", "buttons": "B", "ly": 32767})]
        stick_down = [json.dumps({"cmd": "pad", "buttons": "B+ZR", "ly": -32767})]
        no_face = [json.dumps({"cmd": "pad", "buttons": "ZR+X", "ly": 32767})]
        for rec in ([], held_alone, stick_down, no_face, ["not json"]):
            self.assertEqual(list(self.failed(recording=rec)), ["the presses reached the game's controller No.1"])
        a_held = [json.dumps({"cmd": "pad", "buttons": "A+ZR", "ly": 32767})]   # (a Button mapping that makes it A)
        self.assertEqual(self.failed(recording=a_held), {})
        self.assertEqual(list(self.failed(game_log="vk: headset: OpenXR runtime Longshot fake headset")),
                         ["the game took the controllers as a pad"])
        unbound = self.fake_log.replace("controllers bound: /interaction_profiles/oculus/touch_controller", "controllers bound: none")
        self.assertEqual(list(self.failed(unbound)), ["the controllers were bound"])


class Pictures(Run):
    """Each picture check fails on the wrong picture it is there for, and says what it expected and saw"""

    def test_a_black_frame(self):
        write_dump(self.folder, "left", lambda x, y: (0, 0, 0))
        failed = self.failed()
        self.assertIn("the left eye: the game's picture is on the screen, not black", failed)
        self.assertIn("saw 0.0%", failed["the left eye: the game's picture is on the screen, not black"])

    def test_a_frame_from_the_fade_into_play(self):
        # (what a dump at the first moment in play held: black but for a fairy's few pixels)
        write_dump(self.folder, "left", lambda x, y: (220, 220, 200) if 48 <= x <= 53 and 48 <= y <= 53 else (0, 0, 0))
        self.assertIn("the left eye: the game's picture is on the screen, not black", self.failed())

    def test_one_flat_colour(self):
        write_dump(self.folder, "right", lambda x, y: (120, 120, 120))
        failed = self.failed()
        self.assertIn("the right eye: the picture is a picture, not one flat colour", failed)
        self.assertIn("saw 1 and 0.0", failed["the right eye: the picture is a picture, not one flat colour"])

    def test_the_screen_missing(self):
        log = FAKE_LOG + dump_line(self.folder, "left", None) + dump_line(self.folder, "right")
        write_dump(self.folder, "left", screen=None)
        failed = self.failed(log)
        self.assertIn("the left eye sees the screen", failed)
        self.assertIn("saw 0.0%", failed["the left eye sees the screen"])

    def test_the_picture_outside_the_screen(self):
        write_dump(self.folder, "left", lambda x, y: (60 + x, 60 + y, 90), everywhere=True)   # (all over the eye)
        self.assertIn("the left eye: the room round the screen is black", self.failed())

    def test_a_screen_filling_the_eye(self):
        """A screen that fills the eye (a placement or composition gone wrong) leaves no room to see: it fails, though its
        picture is right and nothing round it is lit"""
        everything = (0, W - 1, 0, H - 1)
        log = FAKE_LOG + dump_line(self.folder, "left", everything) + dump_line(self.folder, "right")
        write_dump(self.folder, "left", lambda x, y: (40 + x * 2, 30 + y * 2, 120), everything)
        failed = self.failed(log)
        self.assertIn("the left eye: the room is seen round the screen", failed)
        self.assertIn("saw 0.0%", failed["the left eye: the room is seen round the screen"])

    def test_the_right_eye_mirrored(self):
        """The right eye showing the left's picture mirrored keeps every mean, colour count and spread; compared place by
        place it fails"""
        write_dump(self.folder, "right", lambda x, y: ramp(SCREEN[0] + SCREEN[1] - x, y))
        failed = self.failed()
        self.assertEqual(list(failed), ["both eyes see the same screen, place by place"])

    def test_the_eyes_see_different_pictures(self):
        """Another picture in the right eye fails the place-by-place check, naming the cell most apart and both colours"""
        write_dump(self.folder, "right", lambda x, y: (200 - (x - SCREEN[0]) * 4, 40, 40 + (y - SCREEN[2]) * 3))
        failed = self.failed()
        self.assertEqual(list(failed), ["both eyes see the same screen, place by place"])
        self.assertRegex(failed["both eyes see the same screen, place by place"], r"saw [\d.]+ on average, \d+ at most \(cell \d+ across")

    def screen_seen(self, eye, corner, cut=W - 1, width=60):
        """An eye seeing a screen `width` px wide whose image's corner is at x `corner`, cut at the eye's edge x `cut`:
        its dump (the picture by the screen's own u, v) and the runtime's line, the part of the image it shows"""
        x1 = min(cut, corner + width - 1)

        def pixel(x, y):
            u, v = (x - corner + 0.5) / width, (y - SCREEN[2] + 0.5) / (SCREEN[3] - SCREEN[2] + 1)
            return (int(40 + 190 * u), int(30 + 200 * v), 120)
        write_dump(self.folder, eye, pixel, (corner, x1, SCREEN[2], SCREEN[3]))
        u1 = (x1 - corner + 1) / width
        return dump_line(self.folder, eye, (corner, x1, SCREEN[2], SCREEN[3])).replace(
            "y %d..%d\n" % (SCREEN[2], SCREEN[3]), "y %d..%d, its image u 0.000..%.3f, v 0.000..1.000\n" % (SCREEN[2], SCREEN[3], u1))

    def test_a_screen_the_eyes_edges_cut_is_compared_like_with_like(self):
        """A screen 60 px wide from x 62 in the left eye and x 60 in the right (each eye from its side), both cut at the
        eye's edge, x 99: each shows the image's left part, u 0 to 0.63 and 0.67. The eyes are compared over the part both
        show, and the size and place found from it are the whole screen's: it passes"""
        log = FAKE_LOG + self.screen_seen("left", 62) + self.screen_seen("right", 60)
        self.assertEqual(self.failed(log), {}, "expected the cut screen the same in both eyes")

    def test_the_screen_moved_in_one_eye(self):
        """The screen 13 px further right in the right eye than the left's 62 (placed wrong in one eye): its size and its
        picture alike, its place not; it fails, saying both places"""
        log = FAKE_LOG + self.screen_seen("left", 62) + self.screen_seen("right", 75)
        failed = self.failed(log)
        self.assertIn("both eyes see the screen in the same place", failed)
        self.assertIn("saw it at 62,35 against 75,35", failed["both eyes see the screen in the same place"])

    def test_no_part_of_the_screen_in_both_eyes(self):
        """The left eye showing the screen's image u 0 to 0.4 and the right u 0.6 to 1: nothing to compare place by place;
        it fails, never passes on an empty comparison"""
        log = FAKE_LOG + dump_line(self.folder, "left").replace("y 35..64\n", "y 35..64, its image u 0.000..0.400, v 0.000..1.000\n") + \
            dump_line(self.folder, "right").replace("y 35..64\n", "y 35..64, its image u 0.600..1.000, v 0.000..1.000\n")
        failed = self.failed(log)
        self.assertIn("both eyes see the same screen, place by place", failed)
        self.assertIn("expected both eyes to show a common part of the screen", failed["both eyes see the same screen, place by place"])

    def test_one_eyes_colours_swapped(self):
        """The right eye's red and blue swapped (a byte order slip in one eye's path): its brightness alike, its colours
        not; it fails"""
        write_dump(self.folder, "right", lambda x, y: tuple(reversed(ramp(x, y))))
        self.assertEqual(list(self.failed()), ["both eyes see the same screen, place by place"])

    def test_a_patch_gone_in_one_eye(self):
        """A patch of the right eye's screen black (an eighth of it): the average may hold, the worst cell does not"""
        write_dump(self.folder, "right", lambda x, y: (0, 0, 0) if x < SCREEN[0] + 5 and y < SCREEN[2] + 30 else ramp(x, y))
        self.assertIn("both eyes see the same screen, place by place", self.failed())

    def test_the_screen_a_size_in_one_eye_only(self):
        """The screen half as wide in the right eye (placed or sized wrong in one eye): it fails, saying both sizes"""
        half = (SCREEN[0], SCREEN[0] + 19, SCREEN[2], SCREEN[3])
        log = FAKE_LOG + dump_line(self.folder, "left") + dump_line(self.folder, "right", half)
        write_dump(self.folder, "right", screen=half)
        failed = self.failed(log)
        self.assertIn("both eyes see the screen the same size", failed)
        self.assertIn("saw 40x30 against 20x30", failed["both eyes see the screen the same size"])

    def test_no_dump(self):
        """A missing dump fails "the eye's dump was written", and the eyes are then not compared"""
        os.remove(os.path.join(self.folder, "dump1-right.ppm"))
        self.assertIn("the right eye's dump was written", self.failed())
        self.assertNotIn("both eyes see the same screen, place by place", self.failed())   # (nothing to compare)

    def test_the_runtimes_line_read(self):
        d = fakeheadset.dumps_of(self.fake_log)
        self.assertEqual(d["left"]["layers"], [{"kind": "quad", "pixels": 1200, "x0": 30, "x1": 69, "y0": 35, "y1": 64,
                                                "u0": 0.0, "u1": 1.0, "v0": 0.0, "v1": 1.0}],
                         "a line with no part of the image named: the whole of it")
        self.assertEqual((d["right"]["w"], d["right"]["h"]), (W, H))

    def test_a_ppm_is_read_whole_whatever_its_first_bytes(self):
        """A dump's pixels are read as written, a first pixel that looks like whitespace (10, 10, 32) too; one cut
        short, or no file, is none"""
        path = os.path.join(self.folder, "x.ppm")
        pixels = bytes([10, 10, 32, 200, 10, 10, 0, 0, 0, 9, 13, 32])
        with open(path, "wb") as f:
            f.write(b"P6\n2 2\n255\n" + pixels)
        self.assertEqual(fakeheadset.read_ppm(path), (2, 2, pixels), "expected all 12 bytes as written")
        with open(path, "wb") as f:
            f.write(b"P6\n2 2\n255\n" + bytes(3))
        self.assertIsNone(fakeheadset.read_ppm(path), "a PPM cut short is no picture")
        self.assertIsNone(fakeheadset.read_ppm(os.path.join(self.folder, "none.ppm")))


class Runtime(unittest.TestCase):
    def test_env(self):
        """The two variables a run needs, the build's folder first on LD_LIBRARY_PATH, and only once however often"""
        env = fakeheadset.env_of("/d", {"LD_LIBRARY_PATH": "/usr/lib/x"})
        self.assertEqual(env["XR_RUNTIME_JSON"], os.path.join("/d", "fake_openxr.json"))
        self.assertEqual(env["LD_LIBRARY_PATH"], os.path.join("/d", "loader") + ":/usr/lib/x")
        self.assertEqual(fakeheadset.env_of("/d", {})["LD_LIBRARY_PATH"], os.path.join("/d", "loader"))
        again = fakeheadset.env_of("/d", {"LD_LIBRARY_PATH": env["LD_LIBRARY_PATH"]})   # (a second eval: not twice)
        self.assertEqual(again["LD_LIBRARY_PATH"], env["LD_LIBRARY_PATH"])

    def test_a_build_counts_only_when_whole(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertFalse(fakeheadset.built(d), "an empty folder is no build")
            for name in (fakeheadset.LIBRARY, fakeheadset.MANIFEST):
                with open(os.path.join(d, name), "w") as f:
                    f.write("x")
            self.assertFalse(fakeheadset.built(d), "no loader link: not a build")
            os.makedirs(os.path.join(d, "loader"))
            library, loader = (os.path.join(d, name) for name in (fakeheadset.LIBRARY, fakeheadset.LOADER))
            os.link(library, loader)
            self.assertTrue(fakeheadset.built(d), "the library, its manifest and its loader: a build")
            os.remove(library)
            self.assertFalse(fakeheadset.built(d), "a loader still there cannot stand in for the missing library")
            with self.subTest("symbolic loader"):
                os.link(loader, library)
                os.remove(loader)
                symlink(self, loader, os.path.join("..", fakeheadset.LIBRARY))
                self.assertTrue(fakeheadset.built(d), "a loader link to the library also counts")
                os.remove(library)
                self.assertFalse(fakeheadset.built(d), "the library gone: the link leads nowhere")

    def test_manifest(self):
        """The runtime manifest names the library beside it, in the loader's file format 1.0.0"""
        m = fakeheadset.manifest("/d/libfake_openxr.so")
        self.assertEqual(m["file_format_version"], "1.0.0")
        self.assertEqual(m["runtime"]["library_path"], "./libfake_openxr.so")   # (beside the manifest)

    def test_compile_line(self):
        """The compile: a hidden-symbol shared library, the Vulkan headers found, a CXX with its own arguments kept"""
        line = fakeheadset.compile_line("/o/lib.so", cxx="clang++", headers="/h/include")
        self.assertEqual(line[0], "clang++")
        self.assertIn("-shared", line)
        self.assertIn("-fvisibility=hidden", line)
        self.assertEqual(line[line.index("-isystem") + 1], "/h/include")
        self.assertEqual(line[line.index("-o") + 1], "/o/lib.so")
        self.assertNotIn("-isystem", fakeheadset.compile_line("/o/lib.so", cxx="c++", headers="/usr/include"))
        self.assertEqual(fakeheadset.compile_line("/o/lib.so", cxx="ccache clang++", headers="")[:2], ["ccache", "clang++"])

    def test_the_input_files_the_run_writes(self):
        line = fakeheadset.INPUT.strip()
        self.assertEqual(line, "press 0:RA+RTRIGGER+LUP/1500", "the presses the report's press check looks for")
        self.assertEqual(fakeheadset.DUMP.strip(), "dump")


class Plan(unittest.TestCase):
    def test_headset_plan(self):
        """smoke --headset's run: the Headset row on, the fake's two variables, its log, input file, dumps and the input
        recording in the run's folder"""
        a = type("A", (), {"runtime": "/x/rt-mine", "save": "kokiri-start", "frames": 900, "timeout": 300,
                           "window": False, "desc": None, "headset": True})()
        p = smoke.plan_of(a, "/fake")
        env = p["env"]
        self.assertTrue(p["headset"])
        self.assertEqual(env["LONGSHOT_SET"], smoke.SKIP_TITLE + "," + fakeheadset.HEADSET_ON)
        self.assertEqual(env["XR_RUNTIME_JSON"], os.path.join("/fake", "fake_openxr.json"))
        for name in ("FAKE_XR_LOG", "FAKE_XR_INPUT", "HOS_INPUT_RECORD"):
            self.assertTrue(env[name].startswith(p["folder"] + os.sep), name)
        self.assertEqual(env["FAKE_XR_DUMP"], p["folder"])
        self.assertIn("fake headset", p["desc"])

    def test_plain_plan_has_no_headset(self):
        a = type("A", (), {"runtime": "/x/rt-mine", "save": "kokiri-start", "frames": 900, "timeout": 300,
                           "window": False, "desc": None})()
        p = smoke.plan_of(a)
        self.assertFalse(p["headset"])
        self.assertNotIn("XR_RUNTIME_JSON", p["env"])


@unittest.skipUnless(sys.platform.startswith("linux"), "the fake headset is Linux's")
class Build(unittest.TestCase):
    """dev.py fake-headset's build: a build made whole in builds/ and a link to it per source, published without a gap;
    stdout of `env` the shell's lines alone; a shell's FAKE_XR_ switches kept out of smoke's runs"""

    def setUp(self):
        self._dir = tempfile.TemporaryDirectory()
        self.home = self._dir.name
        self.saved = (fakeheadset.folder, fakeheadset.SOURCE, fakeheadset.vulkan_headers, fakeheadset.jobqueue.run)
        fakeheadset.folder = lambda: os.path.join(self.home, "fake-headset")
        self.source = os.path.join(self.home, "fake_openxr.cpp")
        with open(self.source, "w") as f:
            f.write("// one\n")
        fakeheadset.SOURCE = self.source
        fakeheadset.vulkan_headers = lambda: "/usr/include"
        self.compiles = []

        def compile_(name, mode, line, environ=None, cwd=None):   # (the queue's job: the library written where -o says)
            self.compiles.append(line)
            with open(line[line.index("-o") + 1], "w") as f:
                f.write("lib")
            return 0
        fakeheadset.jobqueue.run = compile_

    def tearDown(self):
        fakeheadset.folder, fakeheadset.SOURCE, fakeheadset.vulkan_headers, fakeheadset.jobqueue.run = self.saved
        self._dir.cleanup()

    def test_a_build_per_source_made_whole_once(self):
        """A build is a folder made whole in builds/ and a link to it named for its source; the same source builds once; a
        new source another link, the first build kept; --force a new build, the link switched to it in one rename and
        the build before left for a run that may have it open"""
        link = fakeheadset.build()
        self.assertTrue(os.path.islink(link), "expected %s a link to its build" % link)
        self.assertTrue(fakeheadset.built(link), "expected the library, manifest and loader link through it")
        first = os.path.realpath(link)
        self.assertEqual(os.path.dirname(first), os.path.join(fakeheadset.folder(), "builds"))
        self.assertEqual(fakeheadset.build(), link, "the same source: the same build, not compiled again")
        self.assertEqual(len(self.compiles), 1)
        self.assertEqual([n for n in os.listdir(fakeheadset.folder()) if ".new-" in n], [], "no link left half made")
        with open(self.source, "w") as f:
            f.write("// two\n")
        other = fakeheadset.build()
        self.assertNotEqual(other, link, "another source: another link")
        self.assertTrue(fakeheadset.built(link), "the first build stays for a run still using it")
        before = os.path.realpath(other)
        self.assertEqual(fakeheadset.build(force=True), other)
        self.assertNotEqual(os.path.realpath(other), before, "--force: the link names a new build")
        self.assertTrue(fakeheadset.built(other), "whole")
        self.assertTrue(os.path.isfile(os.path.join(before, fakeheadset.LIBRARY)), "the build before is left for a run that has it")
        self.assertEqual(len(self.compiles), 3)

    def test_a_build_finished_first_by_another_run_is_kept(self):
        """Two runs building the same source: the one that publishes first stays; the second's own goes, the link unmoved"""
        link = fakeheadset.build()
        first = os.path.realpath(link)
        real_built = fakeheadset.built
        calls = []

        def built_late(d):   # (the second run: not built when it looks first, built by the other once it has compiled)
            calls.append(d)
            return len(calls) > 1 and real_built(d)
        fakeheadset.built = built_late
        try:
            self.assertEqual(fakeheadset.build(), link)
        finally:
            fakeheadset.built = real_built
        self.assertEqual(os.path.realpath(link), first, "the first run's build still published")
        self.assertEqual(len(os.listdir(os.path.join(fakeheadset.folder(), "builds"))), 1, "the second's own build gone")

    def test_old_builds_and_leftovers_pruned(self):
        """A build's link unused for 14 days goes with its build; a build no link names (a --force's old one) goes after a
        day; the build kept stays"""
        link = fakeheadset.build()
        builds = os.path.join(fakeheadset.folder(), "builds")
        old_build = os.path.join(builds, "0123456789abcdef-x")
        os.makedirs(old_build)
        old_link = os.path.join(fakeheadset.folder(), "0123456789abcdef")
        os.symlink(os.path.relpath(old_build, fakeheadset.folder()), old_link)
        orphan = os.path.join(builds, "fedcba9876543210-y")
        os.makedirs(orphan)
        now = time.time()
        os.utime(old_link, (now - 20 * 86400, now - 20 * 86400), follow_symlinks=False)
        os.utime(old_build, (now - 20 * 86400, now - 20 * 86400))
        os.utime(orphan, (now - 2 * 86400, now - 2 * 86400))
        fakeheadset.prune(keep=link, now=now)
        self.assertFalse(os.path.lexists(old_link), "a link unused 20 days is pruned")
        self.assertFalse(os.path.exists(old_build), "and its build")
        self.assertFalse(os.path.exists(orphan), "a build no link names, 2 days old, is pruned")
        self.assertTrue(fakeheadset.built(link), "the build kept stays")

    def test_a_build_force_replaced_stays_a_day_from_the_switch(self):
        """A build made 10 days ago that --force replaces stays a day from the switch, for a run that has it open, then
        goes"""
        link = fakeheadset.build()
        old = os.path.realpath(link)
        now = time.time()
        os.utime(old, (now - 10 * 86400, now - 10 * 86400))
        fakeheadset.build(force=True)
        fakeheadset.prune(keep=None, now=time.time())
        self.assertTrue(os.path.isdir(old), "expected the replaced build still there right after the switch")
        fakeheadset.prune(keep=None, now=time.time() + 2 * 86400)
        self.assertFalse(os.path.isdir(old), "expected it gone two days after the switch")

    def test_prune_waits_for_a_run_publishing_or_finding_its_build(self):
        """Prune and a run that finds, publishes or switches a build take one lock: a link 20 days unused, which another
        run finds and marks used while prune waits for the lock, is kept, never removed under that run's launch"""
        link = fakeheadset.build()
        now = time.time()
        os.utime(link, (now - 20 * 86400, now - 20 * 86400), follow_symlinks=False)
        with fakeheadset.published():   # (the other run, in the lock: it finds the build and marks it used)
            pruning = threading.Thread(target=fakeheadset.prune, kwargs={"keep": None, "now": time.time()})
            pruning.start()
            time.sleep(0.3)
            self.assertTrue(pruning.is_alive(), "expected prune to wait for the lock, saw it run past it")
            fakeheadset.touch(link)
        pruning.join(10)
        self.assertFalse(pruning.is_alive(), "expected prune done once the lock was let go, saw it still waiting")
        self.assertTrue(fakeheadset.built(link), "expected the link the other run used kept, saw it removed")

    def test_finding_a_build_waits_for_a_prune(self):
        """A run finding its source's build already made (and marking it used) waits while another run prunes, so the
        prune never judges a link that run is about to launch from: no compile, and the link once the lock is let go"""
        link = fakeheadset.build()
        found = []
        with fakeheadset.published():   # (another run pruning)
            finding = threading.Thread(target=lambda: found.append(fakeheadset.build()))
            finding.start()
            time.sleep(0.3)
            self.assertTrue(finding.is_alive(), "expected finding the build to wait for the lock, saw it pass it")
        finding.join(10)
        self.assertFalse(finding.is_alive(), "expected it done once the lock was let go, saw it still waiting")
        self.assertEqual(found, [link], "expected the link it found, saw %r" % found)
        self.assertEqual(len(self.compiles), 1, "expected no compile for a build already made, saw %d" % len(self.compiles))

    def test_publishing_waits_for_a_prune(self):
        """A run publishing its new build waits while another run prunes: the link is made only once the lock is let go,
        never while the prune judges it"""
        link = fakeheadset.build()
        with open(self.source, "w") as f:
            f.write("// two\n")
        new_link = os.path.join(fakeheadset.folder(), fakeheadset.stamp_of())
        released, held = threading.Event(), threading.Event()

        def pruning():   # (another run takes the lock while the build compiles, outside it)
            with fakeheadset.published():
                held.set()
                released.wait(10)
        compile_ = fakeheadset.jobqueue.run

        def compile_then_wait(*a, **k):
            other = threading.Thread(target=pruning)
            other.start()
            held.wait(10)
            self.other = other
            return compile_(*a, **k)
        fakeheadset.jobqueue.run = compile_then_wait
        building = threading.Thread(target=fakeheadset.build)
        building.start()
        held.wait(10)
        time.sleep(0.3)
        self.assertFalse(os.path.lexists(new_link), "expected no link made while the prune held the lock, saw %s" % new_link)
        released.set()
        building.join(10)
        self.other.join(10)
        self.assertFalse(building.is_alive(), "expected the build done once the lock was let go, saw it still waiting")
        self.assertTrue(fakeheadset.built(new_link), "expected the new build published then, saw none at %s" % new_link)
        self.assertNotEqual(new_link, link)

    def test_prune_keeps_what_is_in_use(self):
        """A link used today keeps its build however old; a build no link names yet, under a day old (another run's,
        compiling), stays; a link left half made and the old layout's folders over a day old go"""
        link = fakeheadset.build()
        root, builds = fakeheadset.folder(), os.path.join(fakeheadset.folder(), "builds")
        now = time.time()
        os.utime(os.path.realpath(link), (now - 10 * 86400, now - 10 * 86400))   # (built 10 days ago, its link used today)
        compiling = os.path.join(builds, "aaaaaaaaaaaaaaaa-z")
        os.makedirs(compiling)
        half = os.path.join(root, "0123456789abcdef.new-7")
        os.symlink("builds/none", half)
        old_layout = os.path.join(root, "fedcba9876543210")
        os.makedirs(old_layout)
        for x in (half, old_layout):
            os.utime(x, (now - 2 * 86400, now - 2 * 86400), follow_symlinks=False)
        fakeheadset.prune(keep=None, now=now)
        self.assertTrue(fakeheadset.built(link), "a build its link uses today stays, built 10 days ago")
        self.assertTrue(os.path.isdir(compiling), "a build under a day old that no link names yet stays")
        self.assertFalse(os.path.lexists(half), "a link left half made, 2 days old, goes")
        self.assertFalse(os.path.exists(old_layout), "the old layout's folder, 2 days old, goes")

    def test_its_paths_are_absolute(self):
        """A relative development folder still gives the game absolute paths: it resolves them from its own folder"""
        old = os.environ.get("LONGSHOT_DEV_HOME")
        os.environ["LONGSHOT_DEV_HOME"] = "relative-dev-home"
        try:
            real_folder = self.saved[0]   # (the module's own folder(), before setUp put a test folder in its place)
            self.assertTrue(os.path.isabs(real_folder()), "expected the build folder absolute, saw %s" % real_folder())
            a = type("A", (), {"runtime": "/x/rt-mine", "save": "kokiri-start", "frames": 900, "timeout": 300,
                               "window": False, "desc": None, "headset": True})()
            p = smoke.plan_of(a, None)
            for name in ("FAKE_XR_LOG", "FAKE_XR_INPUT", "FAKE_XR_DUMP", "HOS_INPUT_RECORD"):
                self.assertTrue(os.path.isabs(p["env"][name]), "expected %s absolute, saw %s" % (name, p["env"][name]))
            self.assertTrue(os.path.isabs(p["folder"]))
        finally:
            if old is None:
                os.environ.pop("LONGSHOT_DEV_HOME")
            else:
                os.environ["LONGSHOT_DEV_HOME"] = old

    def test_env_prints_shell_lines_alone(self):
        script = ("import sys, re, json, argparse; sys.path.append(%r)\n"
                  "from devtools import fakeheadset as f\n"
                  "def chatter(force=False):\n"
                  "    print('dev.py fake-headset: compiling', flush=True)\n"
                  "    import os; os.system('echo the queue says something')\n"
                  "    return '/d'\n"
                  "f.build = chatter\n"
                  "f.cmd_env(None)\n") % os.path.join(ROOT, "scripts")
        done = subprocess.run([sys.executable, "-I", "-c", script], capture_output=True, text=True, timeout=60)
        self.assertEqual(done.returncode, 0, done.stderr)
        lines = done.stdout.splitlines()
        self.assertTrue(all(x.startswith(("export ", "# ")) for x in lines), "expected shell lines alone, saw %r" % lines)
        self.assertIn("compiling", done.stderr)
        self.assertIn("the queue says something", done.stderr)

    def test_a_shells_fake_xr_switches_left_out_of_a_run(self):
        os.environ["FAKE_XR_NO_HMD"] = "1"
        try:
            with gametests.without_switches() as left_out:
                self.assertNotIn("FAKE_XR_NO_HMD", os.environ, "expected the shell's FAKE_XR_NO_HMD out of the run's environment")
                self.assertIn("FAKE_XR_NO_HMD", left_out, "and said")
            self.assertEqual(os.environ.get("FAKE_XR_NO_HMD"), "1", "and given back after")
        finally:
            os.environ.pop("FAKE_XR_NO_HMD", None)

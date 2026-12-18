# `dev.py ab` (scripts/devtools/ab.py), its parts that need no game, build or queue.
from tests.py.support import ROOT, tmpdir
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

from devtools import mod_manifest
from devtools import ab
from tours import route

def setUpModule():
    # The repository's switches scanned once for the module, not once a call (a few seconds each: host/, game/ and gpu/
    # read whole). Each folder is still read by the real scan, on its first call: the tree does not change under the tests.
    for name in ("wired_switches", "renderer_switches"):
        real, seen = getattr(ab, name), {}
        def once(root=ab.common.ROOT, real=real, seen=seen):
            if root not in seen:
                seen[root] = real(root)
            return set(seen[root])
        patch = mock.patch.object(ab, name, once)
        patch.start()
        unittest.addModuleCleanup(patch.stop)

HEAD = ("frame,ms,pipe_waits,pipe_wait_ms,left_out,translate_ms,uploads,upload_mb,textures,memsync_ms,pipelines_ms,uploads_ms,"
        "programs_ms,slot_wait_ms,gpu_behind_ms,draw_ms,desc_ms,cmds_ms,tex_lookup_ms,textures_gone,late_wait_ms,"
        "readback_wait_ms,tex_frame_ms,game_ms,render_ms,gpu_wait_ms,pace_ms,wait_render_ms,wait_gpu_ms,wait_main_ms,"
        "main_cpu_ms,main_blocked_ms,main_vcore_ms,shown_ms,shown_at_ns,at_ns,ab_side")

def row(frame, ms, at_ns, side=-1, pipe_waits=0, pipelines_ms=0.0):
    cells = {k: "0" for k in HEAD.split(",")}
    cells.update(frame=str(frame), ms="%.2f" % ms, at_ns=str(int(at_ns)), ab_side=str(side), pipe_waits=str(pipe_waits),
                 pipelines_ms="%.2f" % pipelines_ms)
    return ",".join(cells[k] for k in HEAD.split(","))

def plan(how="separate", what="change"):
    a_env, b_env = ({}, {}) if what == "change" else ({}, {"HOS_COLLECT_WIDE": "0"})
    return ab.make_plan(a_env, b_env, what == "change", ab.scene_of("market"), 60, 2, 10, dict(ab.COMMON_ENV), how, "",
                        {"A": "1a2b3c4d" + "0" * 32, "B": "9f8e7d6c" + "0" * 32}, {"A": "/rt-base", "B": "/rt-x"}, "/runs/x")

class Plan(unittest.TestCase):
    def test_sides(self):
        self.assertEqual(ab.differing({"A_X": "1"}, {"A_X": "1", "B_Y": "2"}), ["B_Y"])
        self.assertEqual(ab.differing({"X": "1"}, {"X": "2"}), ["X"])
        with self.assertRaises(SystemExit):
            ab.assignments(["lower=1"], "--env")
        with self.assertRaises(SystemExit):
            ab.assignments(["NOEQUALS"], "--env")
        self.assertEqual(ab.assignments(["HOS_X=a=b"], "--env"), {"HOS_X": "a=b"})

    def test_in_run_or_separate(self):
        wired = {"HOS_COLLECT_WIDE"}
        self.assertEqual(ab.in_run({}, {"HOS_COLLECT_WIDE": "0"}, wired), (True, "HOS_COLLECT_WIDE"))
        self.assertEqual(ab.in_run({"HOS_COLLECT_WIDE": "1"}, {"HOS_COLLECT_WIDE": "0"}, wired)[0], True)
        self.assertFalse(ab.in_run({}, {"RX_VK_ASYNC": "0"}, wired)[0])                        # (read once)
        self.assertFalse(ab.in_run({}, {"HOS_COLLECT_WIDE": "off"}, wired)[0])                 # (HOS_AB takes numbers)
        self.assertFalse(ab.in_run({"HOS_COLLECT_WIDE": "x"}, {"HOS_COLLECT_WIDE": "0"}, wired)[0])
        self.assertFalse(ab.in_run({}, {"HOS_COLLECT_WIDE": "0", "RX_Y": "1"}, wired)[0])      # (two switches)
        self.assertFalse(ab.in_run({}, {"HOS_COLLECT_WIDE": "1000000001"}, wired)[0])
        self.assertTrue(ab.in_run({}, {"HOS_COLLECT_WIDE": "-1000000000"}, wired)[0])
        self.assertFalse(ab.in_run({}, {"HOS_COLLECT_WIDE": "0" * 24}, wired)[0])

    def test_in_run_renderer_values(self):
        wired, renderer = {"RX_VK_PIPE_FAST", "HOS_COLLECT_WIDE"}, {"RX_VK_PIPE_FAST"}
        self.assertEqual(ab.in_run({}, {"RX_VK_PIPE_FAST": "0"}, wired, renderer), (True, "RX_VK_PIPE_FAST"))
        self.assertFalse(ab.in_run({}, {"RX_VK_PIPE_FAST": "3"}, wired, renderer)[0])
        self.assertFalse(ab.in_run({}, {"RX_VK_PIPE_FAST": "1"}, wired, renderer)[0])
        self.assertFalse(ab.in_run({"RX_VK_PIPE_FAST": "2"}, {"RX_VK_PIPE_FAST": "0"}, wired, renderer)[0])
        self.assertTrue(ab.in_run({}, {"HOS_COLLECT_WIDE": "3"}, wired, renderer)[0])   # (the host's own: as before)
        self.assertIn("RX_VK_PIPE_FAST", ab.renderer_switches())
        self.assertNotIn("HOS_COLLECT_WIDE", ab.renderer_switches())

    def test_in_run_not_with_two_runtimes_or_a_route(self):
        wired = {"RX_VK_MESH_CONV"}
        self.assertFalse(ab.in_run({}, {"RX_VK_MESH_CONV": "0"}, wired, wired, two_runtimes=True)[0])
        self.assertFalse(ab.in_run({}, {"RX_VK_MESH_CONV": "0"}, wired, wired, route=True)[0])

    def test_wired_from_source(self):
        found = ab.wired_switches()
        self.assertTrue({"HOS_COLLECT_WIDE", "HOS_OS_YIELD", "HOS_GAME_BARRIER_WAIT"} <= found, found)
        d = str(tmpdir(self))
        os.makedirs(os.path.join(d, "host"))
        with open(os.path.join(d, "host", "x.c"), "w") as f:
            f.write('int a = hos_ab_value("HOS_ONE", v); int b = getenv("HOS_TWO");')
        self.assertEqual(ab.wired_switches(d), {"HOS_ONE"})

    def test_wired_renderer_readers(self):
        self.assertIn("RX_VK_MESH_CONV", ab.wired_switches())
        d = str(tmpdir(self))
        os.makedirs(os.path.join(d, "gpu", "vk"))
        with open(os.path.join(d, "gpu", "vk", "x.cpp"), "w") as f:
            f.write('const int v = host && host->ab_value ? host->ab_value("RX_VK_ONE", e) : e; getenv("RX_VK_TWO");')
        self.assertEqual(ab.wired_switches(d), {"RX_VK_ONE"})

    def test_order_interleaved(self):
        self.assertEqual(ab.order(3, "separate"), [("A", 1), ("B", 1), ("A", 2), ("B", 2), ("A", 3), ("B", 3)])
        self.assertEqual(ab.order(2, "in-run"), [("AB", 1), ("AB", 2)])

    def test_plan(self):
        p = plan()
        self.assertEqual(p["sides"]["A"]["label"], "main @ 1a2b3c4d")
        self.assertEqual(p["sides"]["B"]["label"], "this PR @ 9f8e7d6c")
        self.assertEqual(ab.short("9f8e7d6c11+uncommitted"), "9f8e7d6c (uncommitted files)")
        p = plan("in-run", "switch")
        self.assertEqual(p["sides"]["AB"]["env"], {"HOS_AB": "HOS_COLLECT_WIDE=0,%d,0" % ab.AB_PERIOD_S})
        self.assertEqual(p["sides"]["A"]["label"], "HOS_COLLECT_WIDE unset")
        self.assertEqual(p["sides"]["B"]["label"], "HOS_COLLECT_WIDE=0")
        self.assertIn("AB1, AB2", ab.plan_text(p))
        json.dumps(p)

    def test_common_env(self):
        self.assertEqual(ab.COMMON_ENV["HOS_FPS_MAX"], "1000")
        self.assertEqual(ab.COMMON_ENV["RX_VK_FRAME_TRACE"], "1")

    def test_trace_where_the_game_writes_it(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(ab.trace_path(d), os.path.join(d, "logs", "longshot_frames.csv"))
            os.makedirs(os.path.join(d, "data"))
            open(os.path.join(d, "data", "image.bin"), "wb").close()
            self.assertEqual(ab.trace_path(d), os.path.join(d, "diagnostics", "logs", "longshot_frames.csv"))

class Scenes(unittest.TestCase):
    def test_every_scene_resolves(self):
        saves = os.listdir(os.path.join(ROOT, "assets", "saves"))
        actions = route.actions()
        self.assertIn(ab.DEFAULT_SCENE, ab.SCENES)
        for name, (save, to, age, hour, about) in ab.SCENES.items():
            self.assertIn(save, saves, name)
            self.assertIn(age, ("child", "adult"), name)
            self.assertTrue(hour is None or 0 <= hour < 24, name)
            dest = ab.destination(ab.scene_of(name), actions)
            if to:
                self.assertEqual(actions["teleports"][dest[0]][0], to)
                self.assertTrue(dest[1])
            else:
                self.assertIsNone(dest)

    def test_custom_save(self):
        s = ab.scene_of("kokiri-house", "/x/my-save", "03")
        self.assertEqual((s["save"], s["folder"], s["slot"]), (None, os.path.abspath("/x/my-save"), "03"))
        with self.assertRaises(SystemExit):
            ab.scene_of("nowhere")

    def test_options_keys_in_source(self):
        rows = {}
        for path in mod_manifest.folders(os.path.join(ROOT, "game", "mods")):
            for s in mod_manifest.read(path).get("settings", []):
                rows[s["id"]] = (s["label"], s, path)
        self.assertIn(ab.SKIP_TITLE[0], rows)
        self.assertEqual(rows[ab.SKIP_TITLE[0]][0], "Skip title screen")
        self.assertEqual(rows[ab.SKIP_TITLE[0]][1]["type"], "toggle")
        self.assertEqual(rows[ab.SKIP_TITLE[0]][1]["legacyId"], 44)
        self.assertEqual(ab.SKIP_TITLE[1], 1)
        for (key, value), label, choice in ((ab.FRAMEGEN_OFF, "Frame generation", "Off"), (ab.VSYNC_OFF, "V-Sync", "Off")):
            self.assertIn(key, rows)
            self.assertEqual(rows[key][0], label)
            self.assertEqual(rows[key][1].get("store"), "options")
            self.assertEqual(rows[key][1]["options"][value], choice)
        with open(os.path.join(ROOT, "game", "crates", "host-sys", "src", "upscaler_legacy_codec.rs"), encoding="utf-8") as f:
            self.assertIn("LEGACY_RESOLUTION_TO_TWELFTH: [u8; LEGACY_RES_COUNT] = [0, 12, 9, 8,", f.read())   # (FIXED_RESOLUTION's 3: 8/12 = 67 %, Auto 0)
        res_row = rows["resolution"][1]
        self.assertEqual(res_row.get("codec"), "resolution")
        self.assertNotIn("first", res_row)   # (codec = "resolution" implies canonical twelfth offset 4; omitting first keeps raw readers on legacy 0..=9 IDs)
        self.assertEqual(res_row["options"][8 - 4], "67%")

    def test_title_skipped_straight_into_the_newest_save(self):
        self.assertEqual(ab.SKIP_TITLE, ("skip_title_screen", 1))
        src = os.path.join(ROOT, "game", "mods", "skip-title", "src")
        with open(os.path.join(src, "skip.ts"), encoding="utf-8") as f:
            self.assertIn('export const KEY = "skip_title_screen";', f.read())
        with open(os.path.join(ROOT, "game", "mods", "skip-title", "mod.toml"), encoding="utf-8") as f:
            self.assertIn('titleSkip = "skip_title_screen"', f.read())

class Trace(unittest.TestCase):
    def write(self, lines, cut=False):
        d = str(tmpdir(self))
        p = os.path.join(d, "longshot_frames.csv")
        with open(p, "w") as f:
            f.write(HEAD + "\n" + "\n".join(lines) + "\n" + ("12,16.0,0" if cut else ""))
        return p

    def test_read_window_warm(self):
        s = 1e9
        lines = [row(i, 16, i * 0.016 * s, pipe_waits=1 if i < 100 else 0) for i in range(1000)]
        p = self.write(lines, cut=True)
        rows = ab.read_trace(p)
        self.assertEqual(len(rows), 1000)   # (the line cut short left out)
        self.assertTrue(ab.cold(rows[0]) and not ab.cold(rows[500]))
        self.assertTrue(ab.settled(rows))                       # (16 s of trace, the last 5 s warm)
        self.assertFalse(ab.settled(rows[:400]))                # (cold frames in the last 5 s)
        self.assertFalse(ab.settled(rows[150:200]))             # (under 5 s of trace)
        w = ab.window(rows, 2 * s, 4)
        self.assertTrue(all(2 * s < ab.num(r, "at_ns") <= 6 * s for r in w))
        self.assertEqual(len(w), 250)
        self.assertEqual(ab.read_trace(os.path.join(os.path.dirname(p), "none.csv")), [])

    def test_frame_stats(self):
        st = ab.frame_stats([10.0] * 99 + [20.0])
        self.assertEqual(st["frames"], 100)
        self.assertAlmostEqual(st["mean_ms"], 10.1)
        self.assertAlmostEqual(st["fps"], 1000 / 10.1)
        self.assertEqual(st["median_ms"], 10.0)
        self.assertAlmostEqual(st["low1_fps"], 1000 / st["p99_ms"])

    def test_in_run(self):
        rows, t = [], 0
        for period in range(10):   # (side 0 at 16 ms, side 1 at 18 ms, 3 s each)
            ms = 16.0 if period % 2 == 0 else 18.0
            for _ in range(int(3000 / ms)):
                t += ms * 1e6
                rows.append({"ms": str(ms), "ab_side": str(period % 2), "at_ns": str(t)})
        summary, periods, dropped, left_out = ab.in_run_stats(rows, "t")
        self.assertAlmostEqual(summary["sides"]["0"]["mean_ms"], 16.0)
        self.assertAlmostEqual(summary["sides"]["1"]["mean_ms"], 18.0)
        self.assertEqual(ab.verdict_in_run(summary)[0], "loss")

LOG = """longshot v0.9.1-12-gabc
run_id 1234
vk: device 0: AMD Radeon RX 580, Vulkan 1.3, driver 0x80000; mesh shaders: compute
[main] vk: switches set (3): HOS_FPS_MAX=1000 (player), RX_VK_FRAME_TRACE=1 (diag), HOS_COLLECT_WIDE=0 (kill)
ab: HOS_AB: after 0 s of warm-up, HOS_COLLECT_WIDE alternates every 3.0 s between its normal value (side 0, first) and 0
"""

def handles_log(pipes, block, fps_max="1000"):
    return ("longshot v0.9.1-12-gabc\nvk: device 0: NVIDIA GeForce RTX 5080, Vulkan 1.4, driver 0x9b118180\n"
            "[hos host] vk: switches set (6): HOS_CONTROL=longshot-control-9b25eba300fb4e2a9e5213b73993... (diag), "
            "HOS_FPS_MAX=%s (player), LONGSHOT_BUILDER_PIPES=%s (diag), LONGSHOT_BUILD_NAME=A: main @ 7bc53f84 · market "
            "(diag), LONGSHOT_CRASH_BLOCK=%s (diag), RX_VK_FRAME_TRACE=1 (diag)\n" % (fps_max, pipes, block))

class Facts(unittest.TestCase):
    def test_log(self):
        f = ab.log_facts(LOG)
        self.assertEqual(f["version"], "v0.9.1-12-gabc")
        self.assertIn("RX 580", f["gpu"])
        self.assertEqual(f["switches"], {"HOS_FPS_MAX": "1000", "RX_VK_FRAME_TRACE": "1", "HOS_COLLECT_WIDE": "0"})
        self.assertTrue(f["switches_line"].startswith("[main] vk: switches set (3)"))
        self.assertEqual(len(f["ab_lines"]), 1)
        self.assertEqual(ab.log_facts("longshot v1\nvk: switches set: none\n")["switches"], {})

    def test_dlss_evidence(self):
        load = "[main] vk: programs are loaded before the title (start): RX_VK_LOAD=start"
        feature = "vk: NVIDIA DLSS: feature 1 made (the first; frame 31), mode 2, preset K"
        memory = "vk: status: 600 frames, the slowest 8.0 ms; 7.0 GB; NVIDIA DLSS: its images 50 MB, its own 86 MB"
        dlaa = memory.replace("NVIDIA DLSS", "NVIDIA DLAA")
        f = ab.log_facts("\n".join((LOG, load, feature, memory, dlaa, "vk: status: unrelated")))
        self.assertEqual(f["run_metadata_lines"], [load, feature])
        self.assertEqual(f["whole_run_status_lines"], [memory, dlaa])

    def test_same_or_not(self):
        status = {"renderer": "Vulkan: RX 580", "window": {"width": 1280, "height": 720}}
        opts = [{"key": "upscaler", "text": "FSR 3.1"}, {"key": "resolution", "text": "67%"}]
        facts = ab.log_facts(LOG)
        a = dict(ab.what_ran(status, opts, facts, skip={"HOS_COLLECT_WIDE"}), version="v1")
        b = dict(ab.what_ran(status, opts, dict(facts, switches=dict(facts["switches"], HOS_COLLECT_WIDE="1")),
                             skip={"HOS_COLLECT_WIDE"}), version="v2")
        self.assertEqual(ab.differences({("A", 1): a, ("B", 1): b}), [])          # (the compared switch, the version)
        self.assertEqual(len(ab.differences({("A", 1): a, ("B", 1): b}, version_counts=True)), 1)
        c = dict(b, options={"upscaler": "DLSS", "resolution": "67%"})
        diff = ab.differences({("A", 1): a, ("B", 1): c})
        self.assertEqual(len(diff), 1)
        self.assertIn("options upscaler", diff[0])
        allowed = ab.what_ran(status, [{"key": "upscaler", "text": "DLSS"}] + opts[1:], facts, skip={"upscaler"})
        self.assertNotIn("upscaler", allowed["options"])

    def test_run_only_switches_not_compared(self):
        status = {"renderer": "r", "window": None}
        facts = ab.log_facts(LOG)
        runs = {}
        for k, extra in ((1, {"LONGSHOT_BUILD_NAME": "rt-base", "LONGSHOT_JOB_ID": "7", "LONGSHOT_JOB_MODE": "timing",
                               "HOS_CONTROL": "longshot-control-1b711fd0be644c0c"}),
                         (2, {"LONGSHOT_BUILD_NAME": "rt-x", "LONGSHOT_JOB_ID": "8", "LONGSHOT_JOBS": "4",
                               "HOS_CONTROL": "longshot-control-5d72e30ed2e04850"})):
            runs[("A", k)] = dict(ab.what_ran(status, [], dict(facts, switches=dict(facts["switches"], **extra))), version="v")
        self.assertEqual(ab.differences(runs), [])
        self.assertNotIn("LONGSHOT_BUILD_NAME", runs[("A", 1)]["switches"])
        self.assertEqual(runs[("A", 1)]["switches"]["HOS_CONTROL"], "on")   # (its name each run is no setting: on or off is)
        without = {k: v for k, v in runs[("A", 2)]["switches"].items() if k != "HOS_CONTROL"}
        off = {("A", 1): runs[("A", 1)], ("A", 2): dict(runs[("A", 2)], switches=without)}
        self.assertEqual(len(ab.differences(off)), 1)   # (a run with the bridge against one without it: review of #2797)
        mem = {k: dict(r, switches=dict(r["switches"], HOS_CONTROL_MEM="ro" if k[1] == 1 else "rw")) for k, r in runs.items()}
        self.assertEqual(len(ab.differences(mem)), 1)   # (what the bridge may do is compared)

    def test_builder_handles_compared_as_set_or_not(self):
        status = {"renderer": "r", "window": None}
        runs = {}
        for k, (pipes, block) in enumerate((("0x2b4", "0x278,0x27c,0x280"), ("0x2bc", "0x278,0x280,0x284")), 1):
            facts = ab.log_facts(handles_log(pipes, block))
            runs[("A", k)] = dict(ab.what_ran(status, [], facts), version="v")
        self.assertEqual(ab.differences(runs), [])
        gone = {k: v for k, v in runs[("A", 2)]["switches"].items() if k != "LONGSHOT_CRASH_BLOCK"}
        self.assertEqual(len(ab.differences({("A", 1): runs[("A", 1)], ("A", 2): dict(runs[("A", 2)], switches=gone)})), 1)
        other = dict(runs[("A", 2)], switches=dict(runs[("A", 2)]["switches"], HOS_FPS_MAX="500"))
        self.assertEqual(len(ab.differences({("A", 1): runs[("A", 1)], ("A", 2): other})), 1)
        sandbox = {k: dict(r, switches=dict(r["switches"], HOS_SANDBOX="1" if k[1] == 1 else "0")) for k, r in runs.items()}
        self.assertEqual(len(ab.differences(sandbox)), 1)   # (the builder's own, but a setting: compared by value)

    def test_builder_handles_from_source(self):
        import re
        with open(os.path.join(ROOT, "builder", "crates", "build-core", "src", "env_own.rs"), encoding="utf-8") as f:
            own = set(re.findall(r'"([A-Z0-9_]+)"', re.search(r"pub const OWN: \[&str; \d+\] = \[(.*?)\];", f.read(),
                                                               re.S).group(1)))
        with open(os.path.join(ROOT, "gpu", "vk", "switches.def"), encoding="utf-8") as f:
            by_builder = {m.group(1) for m in re.finditer(r'^SW\(([A-Z0-9_]+), \w+, \w+, "[^"]*", "Set by the builder',
                                                          f.read(), re.M)}
        self.assertIn("HOS_SANDBOX", own)
        self.assertEqual(set(ab.BUILDER_HANDLES), own & by_builder)
        self.assertTrue(set(ab.BUILDER_HANDLES) <= set(ab.ON_OR_OFF))

    def test_menu_rows_of_a_switch(self):
        self.assertIn("frame_rate_cap", ab.menu_rows({"HOS_FPS_MAX"}))
        self.assertIn("fullscreen", ab.menu_rows({"HOS_FULLSCREEN"}))
        self.assertEqual(ab.menu_rows({"HOS_COLLECT_WIDE"}), set())
        p = ab.make_plan({}, {"HOS_FPS_MAX": "60"}, False, ab.scene_of("market"), 60, 2, 10, {}, "separate", "", {},
                         {"A": "/rt", "B": "/rt"}, "/runs/x", ["upscaler"])
        self.assertEqual(p["allow"], ["frame_rate_cap", "upscaler"])

    def test_unready_area_rows_not_compared(self):
        status = {"renderer": "r", "window": None}
        facts = ab.log_facts(LOG)
        a1 = dict(ab.what_ran(status, [{"key": "sim_turf_density", "text": "Load an area", "fixed": True}], facts), version="v")
        a2 = dict(ab.what_ran(status, [{"key": "sim_turf_density", "text": "150", "fixed": False}], facts), version="v")
        b1 = dict(ab.what_ran(status, [{"key": "sim_turf_density", "text": "150", "fixed": False}], facts), version="v")
        b2 = dict(ab.what_ran(status, [{"key": "sim_turf_density", "text": "200", "fixed": False}], facts), version="v")
        self.assertEqual(ab.differences({("A", 1): a1, ("A", 2): a2, ("B", 1): b1}), [])
        self.assertEqual(ab.differences({("A", 1): a2, ("A", 2): a1}), [])
        diff = ab.differences({("A", 1): a1, ("A", 2): a2, ("B", 1): b2})
        self.assertEqual(len(diff), 1)
        self.assertIn("options sim_turf_density", diff[0])
        u_a = dict(ab.what_ran(status, [{"key": "upscaler", "text": "FSR 3.1", "fixed": False}], facts), version="v")
        u_b = dict(ab.what_ran(status, [{"key": "upscaler", "text": "Off", "fixed": True}], facts), version="v")
        u_diff = ab.differences({("A", 1): u_a, ("B", 1): u_b})
        self.assertEqual(len(u_diff), 1)
        self.assertIn("options upscaler", u_diff[0])

class Timing(unittest.TestCase):
    def test_lap(self):
        with mock.patch.object(ab.time, "monotonic", side_effect=[10, 12, 15, 20, 21]):
            clock = ab.new_clock()
            ab.lap(clock, "start")
            ab.lap(clock, "warm-up")
            ab.lap(clock, "warm-up")
            done = ab.lap(clock, None)
        self.assertEqual(done, {"start": 2, "warm-up": 8})

    def test_summary(self):
        runs = [{"timing": {"start": 60.0, "title and load": 30.0, "warm-up": 20.0, "measured": 63.0, "stop": 5.0}},
                {"timing": {"start": 70.0, "title and load": 32.0, "warm-up": 40.0, "measured": 63.0, "stop": 5.0}},
                {"error": "title timeout", "timing": {"start": 300.0, "title and load": 300.0, "cleanup": 15.0}}]
        t = ab.timing_summary(runs, 600.0)
        self.assertEqual(t["job_s"], 600.0)
        self.assertEqual(t["median_s"]["warm-up"], 30.0)
        self.assertEqual(t["median_s"]["start"], 70.0)          # (the failed run counts: its time was spent too)
        text = ab.timing_text(t)
        self.assertIn("10.0 min through analysis (3 runs", text)
        self.assertIn("warm-up 30 s", text)
        self.assertIn("cleanup 15 s", text)
        self.assertEqual(t["median_s"]["title and load"], 32.0)

    def test_batch_and_preparation(self):
        t = ab.timing_summary([{"timing": {"copy and analysis": 10.0}}], 600.0, 240.0, 350.0)
        self.assertIn("preparation 4.0 min, run batch 5.8 min", ab.timing_text(t))
        self.assertIn("copy and analysis 10 s", ab.timing_text(t))

class WriteUp(unittest.TestCase):
    def test_verdict(self):
        self.assertEqual(ab.verdict([60, 61, 62], [65, 66, 67])[0], "gain")
        self.assertEqual(ab.verdict([60, 61, 62], [55, 56, 57])[0], "loss")
        kind, text = ab.verdict([60, 61, 62], [61.5, 62.5, 63])
        self.assertEqual(kind, "within spread")
        self.assertIn("within the runs' spread", text)
        kind, text = ab.verdict([60], [66])   # (one run a side: no spread to tell a gain from noise)
        self.assertEqual(kind, "too few runs")
        self.assertIn("one run a side cannot tell", text)

    def test_measurements(self):
        p = plan()
        runs = []
        for side, fps in (("A", 60.0), ("B", 66.0), ("A", 61.0), ("B", 67.0)):
            st = ab.frame_stats([1000.0 / fps] * 100)
            r = {"side": side, "k": 1, "seconds": 60, "warm": True, "cold": 0, "stats": st,
                 "ran": {"options": {"upscaler": "FSR 3.1"}, "window": {"width": 1280, "height": 720}},
                 "log_lines": ["vk: switches set (1): HOS_FPS_MAX=1000 (player)"]}
            r["line"] = ab.run_line(r)
            runs.append(r)
        res = {"runs": runs, "ran": runs[0]["ran"], "gpu": "RX 580", "system": "Linux 7"}
        res["verdict"] = ab.verdict([60, 61], [66, 67])
        load = "vk: programs are loaded before the title (start): RX_VK_LOAD=start"
        feature = "vk: NVIDIA DLSS: feature 1 made (the first; frame 31), mode 2, preset K"
        memory = "vk: status: 600 frames, the slowest 100.0 ms; 7.0 GB; NVIDIA DLSS: its images 50 MB, its own 86 MB"
        runs[0]["run_metadata_lines"] = [load, feature]
        runs[1]["whole_run_status_lines"] = [memory]
        text = ab.measurements(p, res)
        self.assertIn("**Run metadata**\n\n```\nA1: %s\nA1: %s\n```" % (load, feature), text)
        self.assertIn("**Whole-run DLSS and DLAA status** (samples can include frames outside the FPS and p99 window)"
                      "\n\n```\nB1: %s\n```" % memory, text)
        self.assertTrue(text.startswith("**Verdict:** faster:"))
        self.assertIn("**Setup:** Linux 7, RX 580; Market", text)
        self.assertIn("(window 1280x720)", text)
        runs[0]["headless"] = True
        self.assertIn("(headless, window 1280x720)", ab.setup_line(p, res))
        self.assertIn("| | Before: main @ 1a2b3c4d | After: this PR @ 9f8e7d6c | Δ |", text)
        self.assertIn("60.0 / 61.0 (median 60.5)", text)
        self.assertIn("A1: 100 frames in 60 s, 60.0 fps", text)
        self.assertIn("vk: switches set (1)", text)
        self.assertIn("| frames of 50 ms or more (median) | 0 | 0 | +0 |", text)
        self.assertIn("**Spread:** observed fps ranges: A 60.0 to 61.0; B 66.0 to 67.0", text)
        one = dict(res, runs=runs[:2], verdict=ab.verdict([60], [66]))
        self.assertIn("**Spread:** fewer than 2 runs", ab.measurements(p, one))
        self.assertIn("FAILED: boom", ab.run_line({"side": "B", "k": 2, "error": "boom"}))
        self.assertNotIn("CPU (% of a core", text)

    def test_noisy_runs_said_to_run_again(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "noise.jsonl")
            with open(path, "w", encoding="utf-8") as f:
                for t, memory in ((5, 9.0), (10, 0.0), (12, 3.6), (14, 0.0), (30, 9.0)):
                    f.write(json.dumps({"t": t, "cpu": 2.0, "memory": memory, "io": 0.0, "swap_pages": 7, "strays": 0,
                                        "beside": []}) + "\n")
            self.assertEqual(ab.measured_noise(path, 10, 14)["memory_stall_max"], 3.6)
            self.assertEqual(ab.measured_noise(path, 14, 20)["memory_stall_max"], 0.0)
            self.assertEqual(ab.measured_noise(os.path.join(d, "none"), 10, 14), {})
        r = {"side": "B", "k": 2, "seconds": 60, "warm": True, "cold": 0, "stats": ab.frame_stats([10.0] * 100),
             "noisy": ["memory stalls 3.6%"]}
        self.assertIn("(NOISY: memory stalls 3.6%)", ab.run_line(r))
        self.assertIn("B2 (memory stalls 3.6%)", ab.noisy_line([r, dict(r, side="A", noisy=[])]))
        self.assertIsNone(ab.noisy_line([dict(r, noisy=[])]))

    def write_up(self, p, version="v0.9.1-12-g7afe6ae1"):
        runs = []
        for side, fps in (("A", 60.0), ("B", 66.0), ("A", 61.0), ("B", 67.0)):
            r = {"side": side, "k": 1, "seconds": 60, "warm": True, "cold": 0, "stats": ab.frame_stats([1000.0 / fps] * 100),
                 "ran": {"options": {}, "window": None, "version": version}, "log_lines": []}
            r["line"] = ab.run_line(r)
            runs.append(r)
        res = {"runs": runs, "ran": runs[0]["ran"], "gpu": "RX 580", "system": "Linux 7",
               "verdict": ab.verdict([60, 61], [66, 67])}
        return ab.measurements(p, res)

    def test_measurements_pass_the_pr_check(self):
        import check_pr_description
        change = self.write_up(plan())
        dirty = plan()
        dirty["sides"]["B"]["label"] = "this PR @ %s" % ab.short("9f8e7d6c" + "0" * 32 + "+uncommitted")
        switch = self.write_up(plan("separate", "switch"))
        self.assertIn("| | Before, HOS_COLLECT_WIDE unset: this PR @ 7afe6ae1 | After, HOS_COLLECT_WIDE=0: this PR @ "
                      "7afe6ae1 | Δ |", switch)
        self.assertIn("**Baseline:**", switch)
        self.assertIn("@ 9f8e7d6c (uncommitted files)", self.write_up(dirty))
        for what, text in (("change", change), ("--dirty", self.write_up(dirty)), ("switch", switch)):
            self.assertEqual(check_pr_description.measurement_problems(text, "perf"), [], what)

    def test_frames_of_50_ms(self):
        st = ab.frame_stats([16.0] * 97 + [50.0, 70.0, 49.9])
        self.assertEqual(st["n50"], 2)

    def test_spread(self):
        runs = [{"side": side, "stats": {"fps": fps}} for side, fps in
                (("A", 60), ("A", 60), ("B", 70), ("B", 70))]
        text = ab.spread_line({"runs": runs})
        self.assertIn("A 60.0 to 60.0; B 70.0 to 70.0", text)
        self.assertIn("do not predict", text)

    def test_in_run_hitches_per_minute(self):
        p = plan("in-run", "switch")
        sides = {str(s): {"fps": 60, "mean_ms": 16, "median_ms": 16, "p99_ms": 50} for s in (0, 1)}
        res = {"ran": {}, "pooled": {"sides": sides}, "runs": [{"periods": [
            {"side": 0, "ms": [50, 50]}, {"side": 1, "ms": [50, 150]}]}]}
        self.assertIn("| frames of 50 ms or more per minute | 1200.00 | 600.00 | -600.00 |", ab.table(p, res))

    def test_in_run_table_without_a_number(self):
        p = plan("in-run", "switch")
        res = {"ran": {"version": "v0.9.1-12-g7afe6ae1"}, "pooled": {"diff": {}, "sides": {
            "0": {"fps": 60.0, "mean_ms": 16.6, "median_ms": 16.5, "p99_ms": 20.0},
            "1": {"fps": 61.0, "mean_ms": 16.4, "median_ms": 16.3}}}}
        text = ab.table(p, res)
        self.assertIn("| p99 frame time | 20.00 ms | 0.00 ms |  |", text)
        self.assertIn("| median frame time | 16.50 ms | 16.30 ms | -0.20 ms |", text)

    def test_summarise_refuses(self):
        p = plan()
        ran = {"options": {"upscaler": "FSR"}, "switches": {}, "renderer": "r", "window": None, "version": "v"}
        st = ab.frame_stats([16.0] * 10)
        runs = [{"side": "A", "k": 1, "ran": ran, "stats": st, "line": "a"},
                {"side": "B", "k": 1, "ran": dict(ran, options={"upscaler": "DLSS"}), "stats": st, "line": "b"}]
        res = ab.summarise(p, runs)
        self.assertIsNone(res["verdict"])
        self.assertTrue(res["problems"])
        runs[1]["ran"] = ran
        self.assertEqual(ab.summarise(p, runs)["verdict"][0], "too few runs")   # (one run a side)
        runs[1]["error"] = "the game ended"
        self.assertIsNone(ab.summarise(p, runs)["verdict"])

    def test_summarise_refuses_an_in_run_side_never_measured(self):
        p = plan("in-run", "switch")
        ran = {"options": {}, "switches": {}, "renderer": "r", "window": None, "version": "v"}
        rows = [{"ms": "16", "ab_side": "-1", "at_ns": str(i * 16000000)} for i in range(500)]
        summary, periods, dropped, left_out = ab.in_run_stats(rows, "AB1")
        runs = [{"side": "AB", "k": 1, "ran": ran, "ab": summary, "periods": periods, "dropped": dropped,
                 "left_out": left_out, "line": "ab"}]
        res = ab.summarise(p, runs)
        self.assertIsNone(res["verdict"])
        self.assertTrue(any("no measured frames" in x for x in res["problems"]), res["problems"])

class CommandPath(unittest.TestCase):
    def test_rejects_warmup_outside_range_before_preparing_runs(self):
        parser = argparse.ArgumentParser()
        ab.add_commands(parser.add_subparsers())
        for warmup in (-1, ab.WARM_MAX_S, ab.WARM_MAX_S + 1):
            with self.subTest(warmup=warmup), mock.patch.object(ab, "scene_of") as scene:
                args = parser.parse_args(["ab", "--warmup", str(warmup)])
                with self.assertRaisesRegex(SystemExit, "--warmup must be from 0 through %d" % (ab.WARM_MAX_S - 1)):
                    args.func(args)
                scene.assert_not_called()

    def test_in_run_report_keeps_hitch_rates(self):
        with tempfile.TemporaryDirectory() as d:
            parser = argparse.ArgumentParser()
            ab.add_commands(parser.add_subparsers())
            args = parser.parse_args(["ab", "--env", "HOS_COLLECT_WIDE=0", "--runtime", d, "--runs", "1"])
            ran = {"options": {}, "switches": {}, "version": "v"}
            runs = [{"side": "AB", "k": 1, "ran": ran, "line": "AB1", "periods": [
                {"side": 0, "ms": [50, 50]}, {"side": 1, "ms": [50, 150]}], "dropped": 0, "left_out": [0, 0]}]
            sides = {str(s): {"fps": 60, "mean_ms": 16, "median_ms": 16, "p99_ms": 50} for s in (0, 1)}
            def summary(plan, actual):
                return {"runs": actual, "ran": ran, "pooled": {"sides": sides}, "verdict": ("within spread", "no difference")}
            with mock.patch.object(ab.common, "dev_path", return_value=d), mock.patch.object(ab, "run_one", return_value=runs[0]), \
                 mock.patch.object(ab, "summarise", side_effect=summary), mock.patch.object(ab, "pin_options"):
                self.assertEqual(ab.cmd_ab(args), 0)
            folder = os.path.join(d, "ab", os.listdir(os.path.join(d, "ab"))[0])
            with open(os.path.join(folder, "measurements.md"), encoding="utf-8") as f:
                self.assertIn("| frames of 50 ms or more per minute | 1200.00 | 600.00 | -600.00 |", f.read())
            with open(os.path.join(folder, "results.json"), encoding="utf-8") as f:
                self.assertNotIn("periods", json.load(f)["runs"][0])

    def test_windows_runs_write_their_measurements(self):
        handles = [("0x2b4", "0x278,0x27c,0x280"), ("0x2bc", "0x278,0x280,0x284"), ("0x2b4", "0x264,0x268,0x270"),
                   ("0x2bc", "0x278,0x27c,0x280"), ("0x2b4", "0x270,0x274,0x278"), ("0x2b4", "0x280,0xcc,0xc0")]
        for odd, code in ((None, 0), ("500", 3)):
            with tempfile.TemporaryDirectory() as d, self.subTest(odd=odd):
                parser = argparse.ArgumentParser()
                ab.add_commands(parser.add_subparsers())
                args = parser.parse_args(["ab", "--env", "RX_VK_ASYNC=0", "--separate", "--runtime", d, "--runs", "3"])
                made = []
                def one(plan, side, k, pinned):
                    pipes, block = handles[len(made)]
                    facts = ab.log_facts(handles_log(pipes, block, odd if (side, k) == ("B", 2) and odd else "1000"))
                    skip = set(plan["compared"]) | set(plan["allow"]) | {"HOS_AB"}
                    r = {"side": side, "k": k, "seconds": 60, "warm": True, "cold": 0, "gpu": facts["gpu"],
                         "stats": ab.frame_stats([16.0 if side == "A" else 15.5] * 600),
                         "ran": dict(ab.what_ran({"renderer": "r", "window": None}, [], facts, skip), version=facts["version"]),
                         "log_lines": [facts["switches_line"]]}
                    r["line"] = ab.run_line(r)
                    made.append(r)
                    return r
                with mock.patch.object(ab.common, "dev_path", return_value=d), mock.patch.object(ab, "run_one", side_effect=one), \
                     mock.patch.object(ab, "pin_options"), mock.patch.object(ab, "say"):
                    self.assertEqual(ab.cmd_ab(args), code)
                folder = os.path.join(d, "ab", os.listdir(os.path.join(d, "ab"))[0])
                self.assertEqual(os.path.exists(os.path.join(folder, "measurements.md")), code == 0)
                with open(os.path.join(folder, "results.json"), encoding="utf-8") as f:
                    problems = json.load(f)["problems"]
                self.assertEqual([p.split(":")[0] for p in problems], [] if code == 0 else ["switches HOS_FPS_MAX"])

    def test_run_does_not_read_live_log(self):
        import longshot_bridge
        from tours import drive
        with tempfile.TemporaryDirectory() as d:
            p = plan()
            p.update(folder=d, warmup=0, seconds=10)
            p["scene"].update(hour=None, age=None, dest=None)
            p["sides"]["A"]["runtime"] = d
            pinned = os.path.join(d, "pinned")
            log = os.path.join(d, "log")
            with open(pinned, "w") as f:
                f.write("")
            with open(log, "w") as f:
                f.write(LOG)
            session = mock.Mock()
            running = [True]
            session.info.return_value = {"state": "running"}
            def stop(**kwargs):
                running[0] = False
                return {"exit_code": 0, "log": log}
            session.stop.side_effect = stop
            session.log.side_effect = AssertionError("live log read")
            game = mock.Mock()
            warmed = [False]
            game.status.return_value = {"map": 1, "fresh": True, "event": False, "loading": False}
            def must(name, **kw):
                if name == "option_get":
                    self.assertTrue(warmed[0], "option_get read before warm-up settled")
                    return {"options": []}
                return {}
            game.must.side_effect = must
            rows = [{"at_ns": "0", "ms": "50"}, {"at_ns": "1000000000", "ms": "50"}, {"at_ns": "10500000000", "ms": "50"}]
            real_open = open
            real_copyfile = shutil.copyfile
            def guarded_open(path, *args, **kwargs):
                if os.fspath(path) == log and running[0]:
                    raise AssertionError("live log read")
                return real_open(path, *args, **kwargs)
            def on_settled(_rows):
                warmed[0] = True
                return True
            with mock.patch.object(longshot_bridge, "start_session", return_value=session), mock.patch.object(drive, "Game", return_value=game), \
                 mock.patch.object(ab.time, "sleep"), mock.patch.object(ab.time, "perf_counter_ns", return_value=500000000), \
                 mock.patch.object(ab, "read_trace", side_effect=[[rows[0]], [rows[0]], rows[:2], rows]), mock.patch.object(ab, "settled", side_effect=on_settled), \
                 mock.patch.object(ab.shutil, "copyfile") as copy, mock.patch("builtins.open", side_effect=guarded_open):
                copy.side_effect = lambda src, dst: None if src.endswith(ab.TRACE) else real_copyfile(src, dst)
                result = ab.run_one(p, "A", 1, pinned)
            self.assertNotIn("error", result)
            session.log.assert_not_called()
            self.assertIn("copy and analysis", result["timing"])

    def run_after_the_menu_read(self, reads, boundary_ns, hour=None, events=None, warm=True, settle_delay=0, sleep_delay=0):
        import longshot_bridge
        from tours import drive
        with tempfile.TemporaryDirectory() as d:
            p = plan()
            p.update(folder=os.path.join(d, "runs"), warmup=0, seconds=10)
            p["scene"].update(hour=hour, age=None, dest=None)
            p["sides"]["A"]["runtime"] = os.path.join(d, "rt")
            events = [] if events is None else events   # (the clock's actions, the warm-up's end and the menu's read, in order)
            os.makedirs(p["folder"])
            pinned, log = os.path.join(d, "pinned"), os.path.join(d, "log")
            for path, text in ((pinned, ""), (log, LOG)):
                with open(path, "w") as f:
                    f.write(text)
            session = mock.Mock()
            session.info.return_value = {"state": "running"}
            session.stop.return_value = {"exit_code": 0, "log": log}
            game = mock.Mock()
            game.status.return_value = {"map": 1, "fresh": True, "event": False, "loading": False}
            after = [None]   # (the trace's reads since the menu's)
            def must(name, **kw):
                if name == "option_get":
                    after[0] = 0
                    events.append("menu")
                    return {"options": []}
                return {}
            game.must.side_effect = must
            game.cheat.side_effect = lambda action: events.append(("cheat", action))
            clock = [0]
            def settled(_rows):
                events.append("settled")
                clock[0] += settle_delay
                return warm
            def read_trace(path):
                if after[0] is None:
                    self.assertLess(clock[0], ab.WARM_MAX_S, "warm-up trace read started at or after the deadline")
                    return [{"at_ns": "0", "ms": "50"}]
                after[0] += 1
                return reads(after[0])
            starts = []
            real_window = ab.window
            def window(rows, start, seconds):
                starts.append(start)
                return real_window(rows, start, seconds)
            def sleep(seconds):
                clock[0] += seconds + sleep_delay
            with mock.patch.object(longshot_bridge, "start_session", return_value=session), \
                 mock.patch.object(drive, "Game", return_value=game), \
                 mock.patch.object(ab.time, "sleep", side_effect=sleep), \
                 mock.patch.object(ab.time, "monotonic", side_effect=lambda: clock[0]), \
                 mock.patch.object(ab.time, "perf_counter_ns", return_value=boundary_ns), \
                 mock.patch.object(ab, "read_trace", side_effect=read_trace), mock.patch.object(ab, "settled", side_effect=settled), \
                 mock.patch.object(ab, "window", side_effect=window), mock.patch.object(ab.shutil, "copyfile"):
                result = ab.run_one(p, "A", 1, pinned)
            return starts, after[0], result

    def test_run_refuses_to_measure_when_warmup_times_out(self):
        rows = [{"at_ns": "6000000000", "ms": "50"}, {"at_ns": "15000000000", "ms": "50"}]
        starts, menu_reads, result = self.run_after_the_menu_read(lambda _n: rows, 5000000000, warm=False)
        self.assertIn("warm-up did not settle", result.get("error", ""))
        self.assertEqual(result["timing"]["warm-up"], ab.WARM_MAX_S)
        self.assertIsNone(menu_reads)
        self.assertEqual(starts, [])
        summary = ab.summarise(plan(), [result])
        self.assertIsNone(summary["verdict"])
        self.assertEqual(summary["problems"], [result["line"]])

    def test_run_refuses_warmup_that_settles_after_deadline(self):
        rows = [{"at_ns": "6000000000", "ms": "50"}, {"at_ns": "15000000000", "ms": "50"}]
        starts, _, result = self.run_after_the_menu_read(lambda _n: rows, 5000000000, settle_delay=ab.WARM_MAX_S)
        self.assertIn("warm-up did not settle", result.get("error", ""))
        self.assertEqual(starts, [])

    def test_run_skips_warmup_trace_read_after_sleep_crosses_deadline(self):
        starts, menu_reads, result = self.run_after_the_menu_read(lambda _n: [], 5000000000, warm=False, sleep_delay=0.75)
        self.assertIn("warm-up did not settle", result.get("error", ""))
        self.assertIsNone(menu_reads)
        self.assertEqual(starts, [])

    def test_run_measures_from_after_the_menu_read(self):
        def row(s):
            return {"at_ns": str(int(s * 1e9)), "ms": "50"}
        late = [row(0), row(1), row(4)]   # (frames of 1 s and 4 s, from before the read at 5 s, written after it)
        batches = [[row(0)], late, late + [row(6), row(14)]]
        starts, reads, result = self.run_after_the_menu_read(lambda n: batches[min(n, 3) - 1], 5000000000)
        self.assertNotIn("error", result)
        self.assertEqual(starts, [5000000000])   # (the read: not the late batch's last frame, 4 s)
        self.assertGreaterEqual(reads, 3)   # (it waited for the frame from after the read, 6 s)

    def test_run_sets_the_hour_again_after_the_warm_up(self):
        from tours import route
        def row(s):
            return {"at_ns": str(int(s * 1e9)), "ms": "50"}
        events = []
        _, _, result = self.run_after_the_menu_read(lambda n: [row(0), row(6), row(14)], 5000000000, hour=12, events=events)
        self.assertNotIn("error", result)
        time = ("cheat", route.TIME_ACTION + 12)
        self.assertEqual(events, [time, "settled", time, "menu"])
        events = []
        self.run_after_the_menu_read(lambda n: [row(0), row(6), row(14)], 5000000000, events=events)
        self.assertEqual(events, ["settled", "menu"])   # (a scene without an hour: no clock action)

    def test_run_refuses_a_trace_on_another_clock(self):
        rows = [{"at_ns": "0", "ms": "50"}, {"at_ns": "10000000000", "ms": "50"}]
        starts, _, result = self.run_after_the_menu_read(lambda n: rows, 10 ** 15)
        self.assertIn("clock", result.get("error", ""))
        self.assertEqual(starts, [])

    def test_run_reads_the_trace_where_the_game_writes_it(self):
        import longshot_bridge
        from tours import drive
        for organized in (True, False):
            with tempfile.TemporaryDirectory() as d:
                p = plan()
                p.update(folder=os.path.join(d, "runs"), warmup=0, seconds=10)
                p["scene"].update(hour=None, age=None, dest=None)
                rt = os.path.join(d, "rt")
                p["sides"]["A"]["runtime"] = rt
                if organized:
                    os.makedirs(os.path.join(rt, "data"))
                    with open(os.path.join(rt, "data", "image.bin"), "w") as f:
                        f.write("image")
                os.makedirs(p["folder"])
                pinned = os.path.join(d, "pinned")
                with open(pinned, "w") as f:
                    f.write("")
                session = mock.Mock()
                session.info.return_value = {"state": "running"}
                log = os.path.join(d, "log")
                with open(log, "w") as f:
                    f.write(LOG)
                session.stop.return_value = {"exit_code": 0, "log": log}
                game = mock.Mock()
                game.status.return_value = {"map": 1, "fresh": True, "event": False, "loading": False}
                game.must.side_effect = lambda name, **kw: {"options": []} if name == "option_get" else {}
                rows = [{"at_ns": "0", "ms": "50"}, {"at_ns": "10000000000", "ms": "50"}]
                read = []
                def read_trace(path):
                    read.append(os.path.normpath(path))
                    return [rows[0]] if len(read) < 3 else rows
                with mock.patch.object(longshot_bridge, "start_session", return_value=session), \
                     mock.patch.object(drive, "Game", return_value=game), mock.patch.object(ab.time, "sleep"), \
                     mock.patch.object(ab.time, "perf_counter_ns", return_value=500000000), \
                     mock.patch.object(ab, "read_trace", side_effect=read_trace), mock.patch.object(ab, "settled", return_value=True), \
                     mock.patch.object(ab.shutil, "copyfile"):
                    ab.run_one(p, "A", 1, pinned)
                want = os.path.normpath(os.path.join(rt, "diagnostics", "logs", "longshot_frames.csv") if organized else
                                        os.path.join(rt, "logs", "longshot_frames.csv"))
                self.assertTrue(read, "the trace was never read")
                self.assertEqual(set(read), {want}, "organized" if organized else "not organized")

class Files(unittest.TestCase):
    def setUp(self):
        self.d = str(tmpdir(self))

    def test_fresh_runtime(self):
        ran, current = [], {False: True, True: False}
        with mock.patch.object(ab.build, "cmd_rt", lambda a: ran.append(a.empty)), \
                mock.patch.object(ab.build, "runtime_current", lambda empty: current[empty]), \
                mock.patch.object(ab.build, "own_dir", return_value=self.d), \
                mock.patch.object(ab.build, "pack_name", return_value="me"):
            self.assertEqual(ab.fresh_runtime(False), os.path.join(self.d, "rt-me"))
            self.assertEqual(ab.fresh_runtime(True), os.path.join(self.d, "rt-base"))
        self.assertEqual(ran, [True])

    def test_pin_options(self):
        mine = os.path.join(self.d, "mine.ini")
        with open(mine, "w") as f:
            f.write("upscaler=3\nvsync=1\n")
        pinned = os.path.join(self.d, "pinned.ini")
        ab.pin_options(mine, pinned, framegen=False, vsync=False)
        with open(pinned) as f:
            lines = f.read().split()
        self.assertEqual(lines, ["upscaler=3", "vsync=2", "skip_title_screen=1", "frame_generation=0", "resolution=3"])
        with open(mine) as f:
            self.assertEqual(f.read(), "upscaler=3\nvsync=1\n")   # (the player's file left alone)
        fresh = os.path.join(self.d, "fresh.ini")
        ab.pin_options(None, fresh, framegen=True, vsync=True)
        with open(fresh) as f:
            self.assertEqual(f.read().split(), ["skip_title_screen=1", "resolution=3"])

    def test_pin_options_resolution(self):
        cases = (("resolution=0\n", False, "resolution=3"), ("resolution=4\n", False, "resolution=4"),
                 ("upscaler=1\n", False, "resolution=3"), ("resolution=0\n", True, "resolution=0"))
        for k, (text, dynamic, want) in enumerate(cases):
            src = os.path.join(self.d, "src%d.ini" % k)
            with open(src, "w") as f:
                f.write(text)
            out = os.path.join(self.d, "out%d.ini" % k)
            ab.pin_options(src, out, framegen=True, vsync=True, dynamic=dynamic)
            with open(out) as f:
                got = [l for l in f.read().split() if l.startswith("resolution=")]
            self.assertEqual(got, [want], text)
        self.assertTrue(ab.dynamic_resolution(None))
        fresh = os.path.join(self.d, "dyn.ini")
        ab.pin_options(None, fresh, framegen=True, vsync=True, dynamic=True)
        with open(fresh) as f:
            self.assertEqual(f.read().split(), ["skip_title_screen=1"])

    def test_dry_run(self):
        rt = os.path.join(self.d, "rt")
        os.makedirs(rt)
        env = {k: v for k, v in os.environ.items() if not k.startswith(("HOS_", "RX_"))}
        env["LONGSHOT_DEV_HOME"] = os.path.join(self.d, "dev")
        out = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", "dev.py"), "ab", "--env", "HOS_COLLECT_WIDE=0",
                              "--runtime", rt, "--scene", "deku-tree", "--dry-run"], env=env, capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertIn("in-run", out.stdout)
        self.assertIn("teleport", out.stdout)
        self.assertFalse(os.path.exists(os.path.join(self.d, "dev", "runs")))   # (nothing written)

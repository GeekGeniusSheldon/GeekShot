# scripts/perf.py cpu on a synthetic capture: owner and self views, guest subsystems, threads, blocked waits,
# candidates' pricing, no guest addresses without --guest-map; and profiling/cpu.py's helpers.
import json
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from tests.py.support import ROOT, tmpdir
from profiling import cpu as rep, cpu_categories

SCRIPT = ROOT / "scripts" / "perf.py"
PACKAGE = ROOT / "scripts" / "profiling"

EXE_MAP = """ longshot

 Preferred load address is 0000000140000000

 Start         Length     Name                   Class
 0001:00000000 00100000H .text                   CODE
 0001:00000000       f_80001000                 0000000140001000     code_hot_1.o
 0001:00001000       f_80900000                 0000000140002000     code_010.o
 0001:00002000       imp__ZN2nn2os9LockMutexEPNS0_9MutexTypeE 0000000140003000     host_nn_os_sync.o
 0001:00003000       a64_lookup                 0000000140004000     a64_rt.o
 0001:00004000       brand_new_function         0000000140005000     host_brand_new_file.o
 0001:00005000       mystery                    0000000140006000     zz_unknown.o
"""
# (the game's module as builds name it now: hos-sync's code is in the game's Rust library, under no host_ object)
GAME_MAP = """ longshot-game

 Preferred load address is 0000000140000000

 Start         Length     Name                   Class
 0001:00000000 00100000H .text                   CODE
 0001:00000000       hos_sync_mutex_lock        0000000140001000     longshot_game_rs.o
 0001:00001000       _ZN8hos_sync4prim10mutex_lock17h0123456789abcdefE 0000000140002000     longshot_game_rs.o
 0001:00002000       f_80001000                 0000000140003000     code_hot_1.o
"""
GAME_SAMPLES = ["0 sead::MainThread|longshot-game.exe+1010", "2 sead::MainThread|longshot-game.exe+2010",
                "4 sead::MainThread|longshot-game.exe+3010", "6 sead::MainThread|longshot-game.exe+3010"]
VK_MAP = """ longshot_vk

 Preferred load address is 0000000180000000

 Start         Length     Name                   Class
 0001:00000000 00100000H .text                   CODE
 0001:00000000       draw_one                   0000000180001000     vk_vk_draw.o
 0001:00001000       take_capture               0000000180002000     vk_vk_memory.o
"""
SAMPLES = [
    "0 sead::MainThread|longshot.exe+1010;longshot.exe+2020",         # f_80001000 (game: core), under f_80900000
    "0 Presentation_Thread|amdvlk64.dll+500;longshot_vk.dll+1010",    # driver leaf, owner draw_one (render)
    "2 sead::MainThread|longshot.exe+3010;longshot.exe+1010",         # LockMutex (os/sync), called from game
    "2 Presentation_Thread|longshot_vk.dll+2010",                     # take_capture (render/capture)
    "4 sead::MainThread|longshot.exe+1010",                           # game again
    "4 Presentation_Thread|longshot_vk.dll+1010",                     # draw_one
    "4 BaseProcExecutor3|longshot.exe+6010;longshot.exe+2020",        # zz_unknown.o: unclassified
    "6 sead::MainThread|longshot.exe+4010;longshot.exe+1010",         # a64_lookup: runtime/indirect-calls
    "6 Presentation_Thread|ntdll.dll+1010;longshot_vk.dll+1010",      # blocked in a wait: not CPU time
    "0 GpuWaiter|win32u.dll+1010;longshot_vk.dll+2010",              # NtGdiDdDDIWaitForSynchronizationObjectFromCpu
    "2 GpuWaiter|win32u.dll+2010",                                    # NtGdiDdDDISubmitCommandToHwQueue
]
NTDLL_MAP = """ ntdll

 Preferred load address is 0000000180000000

 Start         Length     Name                   Class
 0001:00000000       NtWaitForSingleObject      0000000180001000     ntdll.o
"""
WIN32U_MAP = """ win32u

 Preferred load address is 0000000180000000

 Start         Length     Name                   Class
 0001:00000000       NtGdiDdDDIWaitForSynchronizationObjectFromCpu 0000000180001000     win32u.o
 0001:00001000       NtGdiDdDDISubmitCommandToHwQueue 0000000180002000     win32u.o
"""
CANDIDATES = {"candidates": [{"id": "t", "title": "Test draw", "match": "^draw_one$", "what": "w", "fix": "f", "gain": [0.5, 0.5],
                              "risk": "r", "evidence": "e"}], "game_own": []}

def run(tmp, cats_text=None, extra=(), candidates=None, guest=True, samples=None):
    maps, rundir = tmp / "maps", tmp / "run1"
    maps.mkdir(exist_ok=True)
    rundir.mkdir(exist_ok=True)
    (maps / "longshot.map").write_text(EXE_MAP, encoding="utf-8")
    (maps / "longshot-game.map").write_text(GAME_MAP, encoding="utf-8")
    (maps / "longshot_vk.map").write_text(VK_MAP, encoding="utf-8")
    (maps / "ntdll.dll.map").write_text(NTDLL_MAP, encoding="utf-8")
    (maps / "win32u.dll.map").write_text(WIN32U_MAP, encoding="utf-8")
    (rundir / "all.txt").write_text("\n".join(samples or SAMPLES) + "\n", encoding="utf-8")
    scripts = tmp / "scripts"
    shutil.rmtree(scripts, ignore_errors=True)
    shutil.copytree(PACKAGE, scripts / "profiling", ignore=shutil.ignore_patterns("__pycache__"))
    shutil.copyfile(SCRIPT, scripts / "perf.py")
    if cats_text is not None:
        (scripts / "profiling" / "cpu_categories.py").write_text(cats_text, encoding="utf-8")
    (tmp / "guest_map.py").write_text("GUEST_MAP = [(0x80000000, 0x80800000, 'main', 'core', 'test'), "
                                      "(0x80800000, 0x81000000, 'main', 'actors', 'test')]\n", encoding="utf-8")
    if guest:
        extra = ("--guest-map", str(tmp / "guest_map.py")) + tuple(extra)
    (scripts / "profiling" / "cpu_functions.json").write_text(json.dumps({"draw_one": {"does": "translates one draw"}}),
                                                               encoding="utf-8")
    (scripts / "profiling" / "cpu_candidates.json").write_text(json.dumps(candidates or CANDIDATES), encoding="utf-8")
    out = tmp / "report.md"
    r = subprocess.run([sys.executable, "-I", "-B", str(scripts / "perf.py"), "cpu", str(rundir), "--maps", str(maps), "--out",
                        str(out), "--fps", "50", "--csv", str(tmp / "csv"), *extra], capture_output=True, text=True, timeout=120)
    if r.returncode:
        raise RuntimeError(r.stdout + r.stderr)
    return out.read_text(encoding="utf-8")

def row(md, label):
    return next((l for l in md.splitlines() if l.startswith("| ") and label in l.split("|")[1]), None)


def owner(md):
    return md.split("## By category: who executes it")[0]


def cand_row(text):
    return next((l for l in text.split("## What could be")[-1].splitlines() if "**Test draw**" in l), None)


class Report(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp(prefix="cpu-report-"))
        cls.addClassCleanup(shutil.rmtree, cls.tmp, True)
        cls.md = run(cls.tmp)

    def test_views(self):
        md, own = self.md, owner(self.md)
        for cat, pct in {"game/main/core": "50.0", "os/sync": "25.0", "runtime/indirect-calls": "25.0",
                         "render/draw-translation": "50.0", "render/capture": "25.0", "unclassified": "25.0"}.items():
            r = row(own, cat) or ""
            self.assertTrue(" %s " % pct in r or "**%s**" % pct in r, (cat, r))
        self.assertTrue(row(md.split("## By category: who executes it")[1].split("## Threads")[0], "**driver**"))
        self.assertIsNone(row(own, "**driver**"))
        self.assertIn("translates one draw", md)
        self.assertIn("zz_unknown.o", md.split("## Unclassified")[-1])
        self.assertIn("| 75.0 | 15.00 |", row(md.split("## Threads")[1], "Presentation_Thread") or "")
        self.assertIn("**15.00**", row(own, "**render**") or "")
        self.assertIn("| 10.00 |", row(own, "render/draw-translation") or "")
        blocked = md.split("## Blocked")[-1].splitlines()
        self.assertIn("`draw_one`", next(l for l in blocked if l.startswith("| Presentation_Thread")))
        self.assertIn("`take_capture`", next(l for l in blocked if l.startswith("| GpuWaiter")))
        self.assertIn("| 25.0 | 5.00 |", row(md.split("## Threads")[1], "GpuWaiter") or "")
        cand = cand_row(md) or ""
        self.assertIn("| 50.0 (10.00) |", cand)
        self.assertIn("| 5.00 to 5.00 |", cand)

    def test_controls(self):
        none = dict(CANDIDATES, candidates=[dict(CANDIDATES["candidates"][0], match="^nothing$")])
        self.assertIn("| 0.0 (0.00) |", cand_row(run(self.tmp, candidates=none)) or "")
        cats = (PACKAGE / "cpu_categories.py").read_text(encoding="utf-8")
        md2 = run(self.tmp, cats.replace("RULES = [", "RULES = [] and [", 1))
        self.assertTrue(row(owner(md2), "**unclassified**"))
        self.assertIsNone(row(md2, "os/sync"))

    def test_game_module_named_longshot_game(self):
        # (the game's module under its name now, longshot-game.exe: the ffi's function and a function of the crate's are
        # os/sync, the lifted code the game's, nothing unclassified; broken variant: the older name alone)
        def game_named(md):
            own = owner(md)
            return all(" 50.0 " in (row(own, cat) or "") for cat in ("os/sync", "game/main/core")) and not row(own, "**unclassified**")
        self.assertTrue(game_named(run(self.tmp, samples=GAME_SAMPLES)),
                        "longshot-game.exe's frames: os/sync (hos_sync) and the game's, half a core each, none unclassified")
        cats = (PACKAGE / "cpu_categories.py").read_text(encoding="utf-8")
        named = 'GAME_MODULES = r"^longshot(-game)?(\\.exe)?$"'
        self.assertEqual(cats.count(named), 1)
        older = cats.replace(named, 'GAME_MODULES = r"^(longshot\\.exe|longshot)$"')
        self.assertFalse(game_named(run(self.tmp, older, samples=GAME_SAMPLES)),
                         "CONTROL: with the game's module matched under its older name alone, its frames must be unclassified")

    def test_no_guest_map(self):
        pub = run(self.tmp, guest=False, samples=SAMPLES + ["6 Thread_8000abcd|longshot.exe+1010"])
        self.assertIsNone(re.search(r"Thread_[0-9a-fA-F]{8}|f_[0-9a-fA-F]{8}", pub))
        self.assertIn("unnamed thread", pub)
        self.assertNotIn("game/main", pub)
        self.assertTrue(row(pub, "lifted game code"))
        self.assertTrue(row(owner(pub), "game/lifted"))

    def test_a_linux_capture_is_refused(self):
        with self.assertRaisesRegex(RuntimeError, "Linux capture"):
            run(self.tmp, samples=["0 sead::MainThread|longshot+1010;longshot+2020"])


class Helpers(unittest.TestCase):
    def test_hle_calls_read_the_last_block(self):
        t = tmpdir(self)
        (t / "game.log").write_text(
            "[hos host] hle: 900 calls of 2 functions in 5 s\n[hos host] hle: 800 _ZN2nn2os9LockMutexEPNS0_9MutexTypeE;\n"
            "[hos host] hle: 100 nvnQueueSubmitCommands;\n[hos host] hle: 60 calls of 2 functions in 5 s\n"
            "[hos host] hle: 50 _ZN2nn2os9LockMutexEPNS0_9MutexTypeE;\n[hos host] hle: 10 nvnQueueSubmitCommands;\n"
            "[hos host] vk: something else\n", encoding="utf-8")
        cps, secs = rep.hle_calls(str(t), blocks=1)
        self.assertEqual(secs, 5.0)
        self.assertEqual((cps.get("_ZN2nn2os9LockMutexEPNS0_9MutexTypeE"), cps.get("nvnQueueSubmitCommands")), (10.0, 2.0))

    def test_machine_names_the_chosen_gpu(self):
        t = tmpdir(self)
        (t / "game.log").write_text(
            "[hos host] vk: device 0: Integrated GPU, Vulkan 1.3, driver 0x1, type 1\n"
            "[hos host] vk: device 1: Discrete GPU, Vulkan 1.4, driver 0x2, type 2\n"
            "[hos host] vk: Discrete GPU, Vulkan 1.4, driver 0x2; mesh shaders used, host memory import yes, "
            "pipeline libraries yes\n", encoding="utf-8")
        self.assertTrue(rep.machine(str(t)).get("gpu", "").startswith("Discrete GPU"))

    def test_names_and_rules(self):
        self.assertEqual(rep.calls_key("imp__ZN2nn2os9LockMutexEPNS0_9MutexTypeE"), "_ZN2nn2os9LockMutexEPNS0_9MutexTypeE")
        self.assertEqual(rep.calls_key("n_nvnQueueSubmitCommands"), "nvnQueueSubmitCommands")
        self.assertEqual(rep.nn_name("imp__ZN2nn2os14WaitLightEventEPNS0_14LightEventTypeE"), "nn::os::WaitLightEvent")
        for r in cpu_categories.RULES:
            self.assertTrue(len(r) == 4 and isinstance(r[3], str), r)

    def test_measurement_filter(self):
        for text, measured in (("About 740 a frame; the cost is the wake.", True), ("0.8 % of on-CPU.", True),
                               ("A third of all on-CPU samples are under it.", True), ("It runs 7,600 times a second.", True),
                               ("Havok navigation: a second avoidance kernel.", False),
                               ("Finds a draw that samples a target.", False),
                               ("Spins for up to 20 us (HOS_SPIN_US) on a flag.", False),
                               ("Three of four waits end inside the spin.", True),
                               ("What is left is two or three cache misses a lookup.", True),
                               ("A larger cache was measured worse.", True), ("Waits for one of the six cores.", False),
                               ("Selects one of two buffers and waits for its fence.", False),
                               ("Workers wait hundreds of times a frame.", True),
                               ("The game creates over a hundred command buffers a frame.", True),
                               ("Marks one bit for a few hundred pages.", False)):
            self.assertEqual(bool(rep.MEASURE.search(text)), measured, text)

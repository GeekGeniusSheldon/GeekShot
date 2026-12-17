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
from profiling import cpu as rep, cpu_categories, symbols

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
 0001:00003000       f_80002000.p2              0000000140004000     lifted_hot_80002000.o
 0001:00004000       site_call                  0000000140005000     lift_a64_rt.o
 0001:00005000       f_80003000__s1.cold.1      0000000140006000     zz_moved.o
 0001:00006000       blk_entry                  0000000140007000     lifted_cold_80004000.o
 0001:00007000       lifter.fp.add.f32.f32.i64  0000000140008000     lifted_hot_80002000.o
 0001:00008000       f_180005000.p1             0000000140009000     lifted_hot_80005000.o
"""
# (ld.lld's maps of a Linux build (-Map): VMA LMA Size Align Out In Symbol; an output section at no indent, an input object
# at 8, a symbol at 16; position-independent: offsets from the first segment's page, which the first row is in (as
# host/posix/prof.c's module base, dladdr's dli_fbase). The renderer's objects come from LTO, as longshot_vk.so.lto.<object>)
ELF_GAME_MAP = """             VMA              LMA     Size Align Out     In      Symbol
              2e0              2e0       1c     1 .interp
             1000             1000     3000    16 .text
             1000             1000      800    16         /b/lifted/code_hot_1.o:(.text.f_80001000)
             1000             1000      800     1                 f_80001000
             2000             2000      800    16         /b/host/hos_thread.o:(.text)
             2000             2000      800     1                 hos_cv_sleep
             2800             2800      400     1                 hos_posix_wake_atomic32
             2c00             2c00      400     1                 futex_wait
             3000             3000      400     1                 RwLock::wake_writer_or_readers
             4000             4000       40    16 .plt
             9000             9000      100    16 .data
             9000             9000      100     1                 not_code
"""
ELF_VK_MAP = """             VMA              LMA     Size Align Out     In      Symbol
             1000             1000     2000    16 .text
             1000             1000     2000    16         longshot_vk.so.lto.vk_vk_draw.o:(.text._ZN5mkwvk4drawEv)
             1000             1000     1000     1                 _ZN5mkwvk4drawEv
             2000             2000     1000     1                 _ZN5mkwvk5otherEv
"""   # (its first row a page in: a segment of headers alone before it, the image's base still 0)
# (the Rust builder's objects: a hot function's piece, the indirect-call helper of its runtime, a mod body's cold part by its name alone,
# a lifted unit's symbol by its object alone, a float helper emitted into a lifted unit)
PIECE_SAMPLES = ["0 sead::MainThread|longshot-game.exe+4010", "2 sead::MainThread|longshot-game.exe+5010",
                 "4 sead::MainThread|longshot-game.exe+6010", "6 sead::MainThread|longshot-game.exe+7010",
                 "8 sead::MainThread|longshot-game.exe+8010"]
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
        named = 'GAME_MODULES = r"^(longshot(-game)?(\\.exe)?|game\\.so)$"'
        self.assertEqual(cats.count(named), 1)
        older = cats.replace(named, 'GAME_MODULES = r"^(longshot\\.exe|longshot)$"')
        self.assertFalse(game_named(run(self.tmp, older, samples=GAME_SAMPLES)),
                         "CONTROL: with the game's module matched under its older name alone, its frames must be unclassified")

    def test_rust_builder_pieces(self):
        # (the Rust builder's objects: a piece, a cold part and a lifted unit's own symbol are game code, lift_a64_rt's
        # site_call an indirect call, a lifter.fp helper in a lifted unit float runtime; broken variants: each rule taken back)
        def pieces(text):
            view = owner(text)
            return (" 60.0 " in (row(view, "game/lifted") or "") and not row(view, "**unclassified**")
                    and all(" 20.0 " in (row(view, cat) or "") for cat in ("runtime/indirect-calls", "runtime/float")))
        self.assertTrue(pieces(run(self.tmp, guest=False, samples=PIECE_SAMPLES)),
                        "the piece, cold part and unit symbol game/lifted (60 %), site_call and lifter.fp runtime (20 % each)")
        cats = (PACKAGE / "cpu_categories.py").read_text(encoding="utf-8")
        for what, a, b in (("objects", 'r"^(code_|lifted_)"', 'r"^code_"'), ("suffixes", r'(__s\d+)?(\.\w+)*$"', '$"'),
                           ("runtime object", 'r"^(lift_)?a64_', 'r"^a64_'), ("lifter helpers", 'r"^lifter\\.fp\\."', 'r"^nothing"')):
            older = cats.replace(a, b)
            self.assertNotEqual(older, cats, what)
            self.assertFalse(pieces(run(self.tmp, older, guest=False, samples=PIECE_SAMPLES)),
                             f"CONTROL: with the {what} rule taken back, the Rust builder's frames must not all be named")
        # (with a guest map, a piece and a mod body's cold part go to their function's subsystem, as the function itself)
        sub = owner(run(self.tmp, samples=PIECE_SAMPLES[:1] + ["2 sead::MainThread|longshot-game.exe+9010"] + PIECE_SAMPLES[2:]))
        self.assertIn(" 60.0 ", row(sub, "game/main/core") or "", "f_<entry>.p2, f_<entry>__s1.cold.1, f_1<entry>.p1: main/core")
        self.assertIn(" 20.0 ", row(sub, "game/lifted") or "", "the unit's own symbol: game/lifted")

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
    def test_a_linux_capture_with_its_maps(self):
        # (a Steam Deck's capture: the build's ELF maps, the game's module named longshot there, glibc from an nm -D listing,
        # its futex entries waits and memcpy CPU time, a wake's syscall CPU time; without the listing, our frames decide)
        lm = tmpdir(self)
        (lm / "longshot-game.map").write_text(ELF_GAME_MAP, encoding="utf-8")
        (lm / "longshot_vk.so.map").write_text(ELF_VK_MAP, encoding="utf-8")
        (lm / "libc.so.6.nm").write_text("0000000000001000 T syscall@@GLIBC_2.2.5\n0000000000002000 i memcpy@@GLIBC_2.14\n"
                                         "0000000000003000 T __nptl_death_event@@GLIBC_PRIVATE\n"
                                         "0000000000004000 T __lll_lock_wait_private@@GLIBC_PRIVATE\n", encoding="utf-8")
        n = rep.Names(str(lm))
        got = {f: n.of(f)[4] for f in ("longshot+1010", "longshot-game+2010", "longshot_vk.so+1010", "libc.so.6+101b",
                                       "libc.so.6+2040", "libc.so.6+3045", "longshot+4010")}
        want = {"longshot+1010": "f_80001000", "longshot-game+2010": "hos_cv_sleep", "longshot_vk.so+1010": "_ZN5mkwvk4drawEv",
                "libc.so.6+101b": "syscall", "libc.so.6+2040": "memcpy", "libc.so.6+3045": "__nptl_death_event",
                "longshot+4010": "[longshot-game .plt]"}
        if got != want:
            self.fail("Linux capture: names %r, want %r" % (got, want))
        if n.of("longshot+1010")[3] != "game/lifted" or n.of("longshot_vk.so+1010")[1] != "vk_vk_draw.o":
            self.fail("Linux capture: the game's module or the renderer's LTO object: %r %r"
                            % (n.of("longshot+1010"), n.of("longshot_vk.so+1010")))
        stack = lambda *fr: [n.of(f) for f in fr]
        for fr, waits in ((("libc.so.6+101b", "longshot+1010"), True), (("libc.so.6+3045", "longshot+1010"), True),
                          (("libc.so.6+2040", "longshot+1010"), False), (("libc.so.6+101b", "longshot-game+2810"), False),
                          (("libc.so.6+4010", "longshot-game+2810"), True),   # (a futex wake; a lock taken in a wake still waits,
                          (("libc.so.6+101b", "longshot-game+2c10", "longshot-game+2810"), True),   # through the lock's own wait)
                          (("libc.so.6+101b", "longshot-game+3010"), False)):   # (a wake's word first in one name)
            if n.blocked(stack(*fr)[0], stack(*fr)) != waits:
                self.fail("Linux capture: %s %s" % (fr, "should wait" if waits else "is CPU time (memcpy, a futex wake)"))
        # (no exports listed: glibc unnamed, a wait only under a wait of ours; the same leaf under the game's code is CPU time)
        (lm / "libc.so.6.nm").unlink()
        n = rep.Names(str(lm))
        for fr, waits in ((("libc.so.6+101b", "longshot-game+2010", "longshot+1010"), True), (("libc.so.6+101b", "longshot+1010"), False),
                          (("libc.so.6+101b", "longshot-game+2c10", "longshot-game+2810"), True), (("libc.so.6+101b", "longshot-game+2810"), False)):
            if n.blocked(stack(*fr)[0], stack(*fr)) != waits:
                self.fail("Linux capture, glibc unnamed: %s should %s" % (fr[1], "wait" if waits else "be CPU time"))
        # (the lifted game linked apart, game.so (RX_GAME_MODULE): its own map, the game's code)
        (lm / "game.so.map").write_text(ELF_GAME_MAP, encoding="utf-8")
        if rep.Names(str(lm)).of("game.so+1010")[3] != "game/lifted":
            self.fail("Linux capture: game.so's lifted code is not the game's: %r" % (rep.Names(str(lm)).of("game.so+1010"),))
        (lm / "game.so.map").unlink()   # (without it: said, with the map's name, not counted as an unclassified module)
        with self.assertRaisesRegex(SystemExit, r"no game\.so\.map"):
            rep.Names(str(lm)).of("game.so+1010")
        # (an executable's map, not position-independent: its base is its first row's page, lld's 0x200000 or another)
        (lm / "exe.map").write_text(ELF_GAME_MAP.replace("              2e0              2e0", "           2032e0           2032e0")
                                    .replace("             1000             1000     3000", "           204000           204000     3000")
                                    .replace("             1000             1000      800", "           204000           204000      800"), encoding="utf-8")
        eb, er = symbols.read_map(str(lm / "exe.map"))
        if eb != 0x203000 or (0x204000, "f_80001000") not in [r[:2] for r in er]:
            self.fail("Linux capture: an executable's map based at %#x, first function %r" % (eb, er[:1]))
        # (Windows as before: ntdll without names is CPU time, whatever is under it)
        if n.blocked(n.of("ntdll.dll+10"), [n.of("ntdll.dll+10")]):
            self.fail("Windows: an unnamed ntdll sample with no frame of ours counted as a wait")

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

    def test_machine_has_no_paths(self):
        # (its settings go into reports to send: a switch or a line of the log that names a file here is left out)
        for path in (r"C:\Users\some one\Games (x)\a.dll", r"\\nas\some one\a.dll", "D:/some one/a.dll", "/home/some one/a.so", "/./opt/a.so", "~/some one/a",
                     "captures/presents.csv", r"captures\a.dll", "some one"):
            with self.subTest(path):
                t = tmpdir(self)
                (t / "game.log").write_text(
                    f"[hos host] vk: MFG Unlocker is loaded beside the game ({path}): the FPS counter says DLSS FG runs with it\n"
                    "[hos host] vk: swapchain 1280x800, 3 images, FIFO (V-Sync on)\n", encoding="utf-8")
                (t / "process.json").write_text(json.dumps({"env": {
                    "HOS_FPS_MAX": "240", "RX_VK_DLSS_DIR": path, "RX_VK_FSR_DIR": path, "RX_VK_DLSSG_LAYER_CSV": path, "RX_VK_DLSS": "1",
                    "LONGSHOT_SET": f"system/graphics:vsync=0, system/graphics : vsync = 1,system/graphics:custom_output_size={path},"
                                    f"system/discord:text=away\\, system/graphics:vsync=0,some_one/mod:file={path},system/discord:appId=12,system/fog:far=-0.5"}}),
                    encoding="utf-8")
                m = rep.machine(str(t))
                self.assertEqual(m["options"], "vk: swapchain 1280x800, 3 images, FIFO (V-Sync on)")
                self.assertEqual(m["switches"], "HOS_FPS_MAX=240 LONGSHOT_SET=system/graphics:vsync=1,system/fog:far=-0.5 RX_VK_DLSS=1")
        # (without the run's switches: a line about a library says its folder)
        t = tmpdir(self)
        (t / "game.log").write_text("[hos host] vk: NVIDIA DLSS: NGX started (DLSS's runtime: the newest nvngx_dlss.dll in some one)\n"
                                    "[hos host] vk: Streamline DLSS Frame Generation: its presents go to some on.csv\n"
                                    "[hos host] vk: NVIDIA DLSS: on\n", encoding="utf-8")
        self.assertEqual(rep.machine(str(t))["options"], "vk: NVIDIA DLSS: on")
        # (a new text switch there: one that takes a file or folder has a name that says so, as PATH_SWITCH wants, or is none)
        text = re.findall(r"^SW\((\w+), \w+, string,", (ROOT / "gpu/vk/switches.def").read_text(encoding="utf-8"), re.M)
        self.assertEqual({k for k in text if k.startswith(rep.RENDERING) and not rep.PATH_SWITCH.search(k)},
                         {"LONGSHOT_SET", "RX_VK_DLSS_CAPTURE", "RX_VK_DLSS_FAIL_CREATE", "RX_VK_DLSS_MESHCAP",
                          "RX_VK_DLSS_PRESET", "RX_VK_DLSS_TURF"})   # (CAPTURE, MESHCAP: program keys in hex; TURF: 0, a reach, "all" or "show")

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

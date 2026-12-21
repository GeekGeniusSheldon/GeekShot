# scripts/function_map/update_map.py, without the game: what it reads from a native pull request's diff and description
# (pr_targets: new or moved sites of this game build, in either TOML form, a hunk's site never named after an earlier
# hunk's, entry hooks in .c files, switches naming f_ addresses, description rows; not
# locations, other builds, headers, tests or a reworded switch), the rewrite risk (risk_of), the refusal to write into the
# checkout, and a whole --demo run (made-up data): map.json's arrays line up, map.html and REPORT.md are written, REPORT.md
# says the data is made up, lists the demo's next targets, and its totals per status are the map's; and sampled runs read
# through perf.py's reader (read_samples), with made-up maps and samples: time by layer, category, thread and function; what
# Export report saves of it (shareable: no game function in it); the verdict (limit_of); whose each block and instruction is
# (cpu_work, read_runs, code_of); and which of main's sites are rewrites (engine_sites, MAIN_SITES).
import collections
import ctypes
import importlib.util
import io
import json
import re
import shutil
import sqlite3
import struct
import subprocess
import sys
import tempfile
import tomllib
import unittest
import unittest.mock
from pathlib import Path

from tests.py.support import ROOT, load

NUMPY = importlib.util.find_spec("numpy")
um = load("scripts/function_map/update_map.py", "update_map") if NUMPY else None
mm = load("scripts/function_map/memory_map.py", "memory_map")

# memory_map.py on Windows looks at this process: 64 MB taken directly with 16 in RAM, a 24 MB malloc, and in the guest's window
# 5 MB from its heap's second MB on, 3 of them in RAM; a thread, whose stack has a guard page, and 1 MB nobody may touch
HOLDER = """
import ctypes, sys, threading
threading.Thread(target=threading.Event().wait, daemon=True).start()
M = 1 << 20
k = ctypes.WinDLL("kernel32")
k.VirtualAlloc.restype, k.VirtualAlloc.argtypes = ctypes.c_void_p, [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32, ctypes.c_uint32]
ctypes.memset(k.VirtualAlloc(None, 64 * M, 0x3000, 4), 1, 16 * M)
assert k.VirtualAlloc(None, M, 0x3000, 1)
ctypes.memset(k.VirtualAlloc(None, 33 * M, 0x3000, 0x404), 1, 5 * M)   # (PAGE_WRITECOMBINE, as a graphics driver's)
g = 0x100000000000
assert k.VirtualAlloc(g, 1 << 39, 0x2000, 1) == g
ctypes.memset(k.VirtualAlloc(g + 0x1000000000 + M, 5 * M, 0x1000, 4), 1, 3 * M)
u = ctypes.CDLL("ucrtbase")
u.malloc.restype, u.malloc.argtypes = ctypes.c_void_p, [ctypes.c_size_t]
ctypes.memset(u.malloc(24 * M), 1, 24 * M)
n = ctypes.WinDLL("ntdll")   # (a segment heap, as the game's: 80 MB in blocks of 100 KB)
n.RtlCreateHeap.restype, n.RtlCreateHeap.argtypes = ctypes.c_void_p, [ctypes.c_uint32] + [ctypes.c_void_p] * 5
n.RtlAllocateHeap.restype, n.RtlAllocateHeap.argtypes = ctypes.c_void_p, [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_size_t]
h = n.RtlCreateHeap(0x102, None, None, None, None, None)
for _ in range(800):
    ctypes.memset(n.RtlAllocateHeap(h, 0, 100 << 10), 1, 100 << 10)
print("ready", flush=True)
sys.stdin.read()
"""


def guards(pid):
    """The regions of a Windows process with a guard or that nobody may touch: {address: (size, protection)}"""
    S, D, P = ctypes.c_size_t, ctypes.c_uint32, ctypes.c_void_p

    class Info(ctypes.Structure):   # MEMORY_BASIC_INFORMATION
        _fields_ = [("base", S), ("alloc", S), ("alloc_protect", D), ("partition", D), ("size", S), ("state", D), ("protect", D), ("type", D)]
    k = ctypes.WinDLL("kernel32")
    k.OpenProcess.restype, k.CloseHandle.argtypes = P, [P]
    k.VirtualQueryEx.restype, k.VirtualQueryEx.argtypes = S, [P, P, ctypes.POINTER(Info), S]
    proc, at, i, out = k.OpenProcess(0x400, 0, pid), 0, Info(), {}
    while k.VirtualQueryEx(proc, at, ctypes.byref(i), ctypes.sizeof(i)):
        if i.state == 0x1000 and i.protect & 0x101:
            out[i.base] = i.size, i.protect
        at = i.base + i.size
    k.CloseHandle(proc)
    return out


# map.html's Memory view and report import, run by node on a page of nothing: the view's HTML from this PC's data, then from
# the report of it opened again
PAGE_PARTS = (("const LAYER_ORDER", "\n"), ("const esc", "\n"), ("  function squarify", "  const cv ="), ("  const dt =", "\n"),
              ("  // ---- Memory: what the process", "  // ---- Frames: each run"), ("  const pub =", '  $("exportbtn").onclick'))
PAGE = """
const els = {}, $ = id => els[id] ||= {innerHTML: "", querySelectorAll: () => []}, wire = () => {}, samplesReady = () => {}, setMode = () => {};
const data = JSON.parse(require("fs").readFileSync(process.argv[2], "utf8"));
let S = data.samples, OWN = S, marks = [], ownMarks = [], fr, fsel, hthr, hall, hquiet, pinned = null, mode = "mem";
%s
memView(); const own = els.mainview.innerHTML;
importReport({format: "longshot-perf-report", version: 2, samples: data.report});
memView(); console.log(JSON.stringify([own, els.mainview.innerHTML]));
"""

DIFF = """\
diff --git a/game/sites/sites.toml b/game/sites/sites.toml
--- a/game/sites/sites.toml
+++ b/game/sites/sites.toml
@@ -1,3 +1,12 @@
+[[site]]
+name = "demo.kernel"
+builds.0badf00d = { fn = "f_80001000", offset = 0x10 }
+builds.12345678 = { fn = "f_80009000", offset = 0x10 }
+[[site]]
+name = "demo.inner"
+builds.0badf00d = { fn = "f_80002000", within = "f_80001000" }
+[[location]]
+name = "demo.call"
+builds.0badf00d = { fn = "f_8000a000" }
 [[site]]
 name = "demo.moved"
-builds.0badf00d = { fn = "f_8000b000" }
+builds.0badf00d = { fn = "f_8000c000" }
@@ -40,3 +49,3 @@
 offset = 0x20
-builds.0badf00d = { fn = "f_8000e000" }
+builds.0badf00d = { fn = "f_8000f000" }
@@ -60,1 +69,4 @@
+[[site]]
+name = "demo.sub"
+[site.builds.0badf00d]
+fn = "f_80010000"
+++ b/host/demo.c
+ENTRY_HOOK_SYM(memcpy, demo_memcpy)
+++ b/host/demo.h
+ENTRY_HOOK_SYM(strlen, demo_strlen)
+++ b/tests/test_demo.c
+ENTRY_HOOK_SYM(memset, demo_memset)
+++ b/gpu/vk/switches.def
+SW(HOS_NATIVE_DEMO, "rewrites f_80003000 natively")
-SW(HOS_NATIVE_OLD, "f_8000d000 old words")
+SW(HOS_NATIVE_OLD, "f_8000d000 new words")
"""
BODY = """\
The kernels:
| f_80004000 | wired |
- f_80005000 kept unwired: slower than the lift
Prose naming f_80006000 is not a row.
"""


@unittest.skipUnless(NUMPY, "update_map.py needs numpy (requirements.txt)")
class FunctionMap(unittest.TestCase):
    def test_pr_targets(self):
        # (pr_targets reads sites, entry hooks, switches and description rows, and only this build's sites)
        got = um.pr_targets(DIFF, BODY, "0badf00ddeadbeef")
        by = {t.get("fn") or t.get("sym"): t for t in got}
        assert set(by) == {"f_80001000", "f_8000c000", "f_8000f000", "f_80010000", "memcpy", "f_80003000", "f_80004000",
                           "f_80005000"}, sorted(by)
        assert by["f_80001000"]["site"] == "demo.kernel" and by["f_8000c000"]["site"] == "demo.moved", got
        assert by["f_8000f000"]["site"] is None and by["f_80010000"]["site"] == "demo.sub", got   # (a hunk resets the name)
        assert by["f_80004000"]["how"] == "described" and by["f_80005000"]["how"] == "described, unwired", got
        # (negative control: the sites of another game build are not this one's)
        assert [t["fn"] for t in um.pr_targets(DIFF, "", "12345678") if t.get("site")] == ["f_80009000"], "another build's sites"

    def test_risk_of(self):
        # (risk_of: a small plain function 0, atomics +20, a big float function with system calls medium)

        feat = {k: um.np.zeros(3, dtype=um.np.int64) for k in um.FEATS}
        feat["sync"][1] = 1
        feat["svc"][2] = 1
        feat["fp"][2] = 400
        r = um.risk_of([10, 10, 2000], feat).tolist()
        assert r == [0, 20, 43], r   # (2000 instructions: size 20, 20 % float 8, system calls 15)

    def test_demo_run(self):
        # (--demo writes map.json, map.data.js, map.html and REPORT.md: its 10 targets listed, its totals the map's)

        with tempfile.TemporaryDirectory() as t:
            o = um.demo()
            um.write(o, Path(t), 0)
            m = json.loads((Path(t) / "map.json").read_text(encoding="utf-8"))
            n = m["meta"]["functions"]
            for k in ("addr", "size", "csize", "cpu", "risk", "kind", "ksrc", "lib", "module", "unit", *("f_" + f for f in um.FEATS)):
                assert len(m[k]) == n, (k, len(m[k]), n)
            assert all(0 <= int(i) < n for i in m["status"]), "a status names no function"
            assert (Path(t) / "map.data.js").read_text(encoding="utf-8").startswith("window.MAP={")
            assert (Path(t) / "map.html").read_bytes() == (ROOT / "scripts/function_map/map.html").read_bytes()
            rep = (Path(t) / "REPORT.md").read_text(encoding="utf-8")
            assert "Synthetic demo data" in rep and "Local only" not in rep and "## Code sizes" in rep, rep[:300]
            assert m["samples"]["threads"] and m["samples"]["frames"] and m["samples"]["specs"] and "## Measured time: game code" in rep
            targets = [s for s in m["status"].values() if s["status"] == "target"]
            listed = rep.split("## Next targets")[1].split("## What the map")[0].count("| yes |")
            assert len(targets) == 10 and listed == 10, (len(targets), listed)
            tot = sum(m["cpu"]) or 1
            for st, row in (("open", r"^\| open \|  \|  \| (\d+) \| [\d.]+ KB \| ([\d.]+) %"),
                            ("done", r"^\| done \| dev-a \| #90001 \| (\d+) \| [\d.]+ KB \| ([\d.]+) %")):
                mine = [int(i) for i, s in m["status"].items() if s["status"] in ((st, "target") if st == "open" else (st,))]
                idx = set(range(n)) - set(int(i) for i in m["status"]) | set(mine) if st == "open" else set(mine)
                got_ = re.search(row, rep, re.M)
                assert got_, (st, rep[:1500])
                want = (len(idx), round(100 * sum(m["cpu"][i] for i in idx) / tot, 2))
                assert (int(got_.group(1)), float(got_.group(2))) == want, (st, got_.groups(), want)

    def test_code_sizes(self):
        # (code_sizes: a lifted function's bodies and cold parts add up, its wrapped body f_1<entry> counts for it, a rewrite's
        # whole lift_direct_<entry>.o counts as rewritten; host symbols and an object for no function count for nothing)
        rows = [("f_80001000", "lifted_hot_1.o", 0x100), ("f_180001000", "lifted_hot_1.o", 0x40), ("a64_lookup", "a64_rt.o", 0x80),
                ("f_80001000.cold.1", "lifted_80001000.o", 0x20), ("f_80002000", "lift_direct_80002000.o", 0x30),
                ("helper", "lift_direct_80002000.o", 0x10), ("f_90000000", "lift_direct_90000000.o", 0x10), ("end", "x.o", 0)]
        with tempfile.TemporaryDirectory() as t:
            at, lines = 0x140001000, []
            for k, (sym, obj, size) in enumerate(rows):
                lines.append(f" 0001:{at - 0x140001000:08x}       {sym:26} {at:016x}     {obj}\n")
                at += size
            (Path(t) / "longshot-game.map").write_text(" longshot-game\n\n Preferred load address is 0000000140000000\n\n Start Length Name Class\n"
                                                       + "".join(lines), encoding="utf-8")
            comp, rew = um.code_sizes(t, {0x80001000: 7, 0x80002000: 9}.get)
            assert comp == {7: 0x100 + 0x40 + 0x20} and rew == {9: 0x30 + 0x10}, (comp, rew)
            # (an older build's map left beside it adds nothing; alone, it is read)
            old = Path(t) / "longshot.map"
            old.write_bytes((Path(t) / "longshot-game.map").read_bytes())
            assert um.code_sizes(t, {0x80001000: 7, 0x80002000: 9}.get) == (comp, rew), "two maps: the first with lifted code"
            (Path(t) / "longshot-game.map").unlink()
            assert um.code_sizes(t, {0x80001000: 7, 0x80002000: 9}.get) == (comp, rew), "the older name alone"
            # (the lifted code linked apart, the first map with rewrites alone: both count, the older build's still not)
            full = old.read_text(encoding="utf-8")
            without = lambda what: re.sub(rf"(?m)^.* {what}.*\n", "", full)
            (Path(t) / "longshot-game.map").write_text(without("f_1?80001000"), encoding="utf-8")
            (Path(t) / "game.so.map").write_text(without(r"\S+ .*lift_direct_").replace("f_80001000.cold.1", "host_cold"), encoding="utf-8")
            apart = um.code_sizes(t, {0x80001000: 7, 0x80002000: 9}.get)
            assert apart[0] == {7: 0x100 + 0x40} and apart[1][9] > 0, apart
            (Path(t) / "game.so.map").unlink()
            old.unlink()
            assert um.code_sizes(Path(t) / "none", {}.get) == ({}, {}), "no maps: no sizes"
            # (the last symbol of a COFF section has no size: the gap to the next section's first symbol is not its code)
            (Path(t) / "longshot-game.map").write_text(" longshot-game\n\n Preferred load address is 0000000140000000\n\n Start Length Name Class\n"
                                                       " 0001:00000000       f_80001000                 0000000140001000     a.o\n"
                                                       " 0002:00000000       data                       0000000140002000     a.o\n", encoding="utf-8")
            assert um.code_sizes(t, {0x80001000: 7}.get) == ({}, {}), "last of its section: left out"
            (Path(t) / "longshot-game.map").write_text("             VMA              LMA     Size Align Out     In      Symbol\n"
                                                       "             1000             1000       20    16 .text\n"
                                                       "             1000             1000       20    16         /b/lifted/code_hot_1.o:(.text.f_80001000)\n"
                                                       "             1000             1000       20     1                 f_80001000\n"
                                                       "             2000             2000       40    16 .plt\n", encoding="utf-8")
            assert um.code_sizes(t, {0x80001000: 7}.get) == ({7: 0x20}, {}), "an ELF map's last of .text: up to the section's end"

    def test_hot_code_per_thread(self):
        # (a thread's code that runs counts its own sampled lines, not every thread's: two threads in one host function)
        k = ("helper", "os/other")
        H = um.hot_code({"A": {k: {("m", 1)}}, "B": {k: {("m", n) for n in range(2, 101)}}}, {"A": collections.Counter(), "B": collections.Counter()},
                        {k: {0: 10000}}, lambda v: v, lambda k: k[0], lambda name: -1)
        ran = {t[0]: t[6] for t in H["threads"]}
        assert ran == {None: 100 * um.LINE, "A": um.LINE, "B": 99 * um.LINE}, ran
        # (two functions in one cache line: the line counts once in the thread's sum)
        k2 = ("other", "os/other")
        H2 = um.hot_code({"A": {k: {("m", 1)}, k2: {("m", 1)}}}, {"A": collections.Counter()}, {k: {0: 64}, k2: {0: 64}},
                         lambda v: v, lambda k: k[0], lambda name: -1)
        assert [t[6] for t in H2["threads"]] == [um.LINE, um.LINE], H2["threads"]
        # (two game functions sharing a line, each run whole by the play profile: both whole, 256 bytes; the exported report's
        # game row as the thread's sum)
        g1, g2 = ("f_80001000", "game/lifted"), ("f_80002000", "game/lifted")
        H3 = um.hot_code({"A": {g1: {("m", 1)}, g2: {("m", 1)}}}, {"A": collections.Counter()}, {g1: {0: 128}, g2: {0: 128}},
                         lambda v: v, lambda k: k, {"f_80001000": 0, "f_80002000": 1}.get, part=[1.0, 1.0])
        assert [t[6] for t in H3["threads"]] == [256, 256], H3["threads"]
        # (more samples, each function's estimate now just its lines: still both whole)
        H3 = um.hot_code({"A": {g1: {("m", 1), ("m", 0)}, g2: {("m", 1), ("m", 2)}}}, {"A": collections.Counter()},
                         {g1: {0: 128}, g2: {0: 128}}, lambda v: v, lambda k: k, {"f_80001000": 0, "f_80002000": 1}.get, part=[1.0, 1.0])
        assert [t[6] for t in H3["threads"]] == [256, 256], H3["threads"]
        # (more samples never lower it: a 96- and a 32-byte function run whole, then a sample on the first's second line)
        tot = lambda a: um.hot_code({"A": {g1: a, g2: {("m", 1)}}}, {"A": collections.Counter()}, {g1: {0: 96}, g2: {0: 32}},
                                    lambda v: v, lambda k: k, {"f_80001000": 0, "f_80002000": 1}.get, part=[1.0, 1.0])["threads"][0][6]
        assert tot({("m", 0)}) <= tot({("m", 0), ("m", 1)}), (tot({("m", 0)}), tot({("m", 0), ("m", 1)}))
        # (two functions the game row takes by their names, not by their layer, sharing a line: one line in the export)
        h1, h2 = ("f_80001000", "os/other"), ("f_80002000", "os/other")
        H5 = um.hot_code({"A": {h1: {("m", 1)}, h2: {("m", 1)}}}, {"A": collections.Counter()}, {h1: {0: 128}, h2: {0: 128}},
                         lambda v: v, lambda k: k, lambda k: -1)
        out = um.shareable({"hot": H5, "runs": [], "cats": [], "threads": [], "frames": [], "fps": None, "gpu_ms": None,
                            "gpu_share": None, "specs": {}})["hot"]
        assert [r[1] for t in out["threads"] for r in t[5]] == [1, 1], out["threads"]
        # (a map's load base where it names none: a DLL's by its image's name, an executable's otherwise)
        from profiling import cpu as pcpu
        assert [pcpu.image_base(p, None) for p in ("ntdll.dll.map", "KERNEL32.DLL.map", "longshot-game.exe.map", "longshot_vk.map")] == [
            0x180000000, 0x180000000, 0x140000000, 0x140000000]
        assert pcpu.image_base("longshot_vk.map", None, "longshot_vk.dll") == 0x180000000
        assert pcpu.image_base("x.dll.map", 0x10000) == 0x10000
        H4 = um.hot_code({"A": {g1: {("m", 1)}, g2: {("m", 1)}}}, {"A": collections.Counter()}, {g1: {0: 128}, g2: {0: 128}},
                         lambda v: v, lambda k: k, {"f_80001000": 0, "f_80002000": 1}.get, part=[0.0, 0.0])
        out = um.shareable({"hot": H4, "runs": [], "cats": [], "threads": [], "frames": [], "fps": None, "gpu_ms": None,
                            "gpu_share": None, "specs": {}})["hot"]
        assert [t[6] for t in H4["threads"]] == [64, 64] and [f[4] for f in out["fns"]] == [64, 64], (H4["threads"], out["fns"])
        assert H["fns"][0][4:] == [100 * um.LINE, 0], H["fns"]   # (all threads' lines; no play-profile estimate for a host function)
        # (a game function's size is its whole compiled code, a cold part no sample landed in with it; without it, the sampled bodies)
        g = ("f_80001000", "game/lifted")
        size = lambda whole: um.hot_code({"A": {g: {("m", 1)}}}, {"A": collections.Counter()}, {g: {0: 0x1000}}, lambda v: v, lambda k: k[0],
                                        {"f_80001000": 7}.get, part=[0.5] * 8, whole=whole)["fns"][0][3:5]
        assert size({7: 0x3000}) == [0x3000, 0x1800] and size({}) == size(None) == [0x1000, 0x800], (size({7: 0x3000}), size({}))

    def test_read_samples(self):
        # (read_samples: each sample in its frame (presents and samples on one clock), the frames sampled whole, by thread, layer and function; frames in a pause of the sampler left out; the run's PC specs without paths)

        # sampled runs through perf.py's own reader and categories, with made-up maps: per layer, category, thread, function
        maps = {"longshot-game.map": ("longshot-game", "0000000140000000", [("f_80001000", "code_hot_1.o"),
                ("nvnQueueSubmit", "host_nvn_native.o"), ("a64_lookup", "a64_rt.o"),
                ("f_180002000", "code_hot_1.o"), ("f_80001000__s0", "code_hot_1.o"), ("f_80001000__s0.cold.1", "lifted_80001000.o")]),
                "longshot_vk.map": ("longshot_vk", "0000000180000000", [("_ZN5mkwvk4drawEi", "vk_vk_draw.o")]),
                "ntdll.dll.map": ("ntdll", "0000000180000000", [("NtWaitForSingleObject", "ntdll.o")])}
        with tempfile.TemporaryDirectory() as t:
            for f, (mod, base, rows) in maps.items():
                (Path(t) / f).write_text(f" {mod}\n\n Preferred load address is {base}\n\n Start Length Name Class\n" + "".join(
                    f" 0001:{k:08x}       {sym:26} {int(base, 16) + 0x1000 * (k + 1):016x}     {obj}\n" for k, (sym, obj) in enumerate(rows)),
                    encoding="utf-8")
            run = Path(t) / "run"
            run.mkdir()
            (run / "all.txt").write_text("\n".join([
                "# t0_ns 100",
                "0 sead::MainThread|longshot-game.exe+1010",                     # f_80001000: game
                "0 Presentation_Thread|longshot_vk.dll+1010",                   # draw_one: render
                "2 sead::MainThread|longshot-game.exe+2010;longshot-game.exe+1010",   # the NVN bridge: the render layer
                "2 Presentation_Thread|amdvlk64.dll+500;longshot_vk.dll+1010",  # the driver
                "4 sead::MainThread|longshot-game.exe+3010",                     # a64_lookup: runtime
                "4 Presentation_Thread|ntdll.dll+1010;longshot_vk.dll+1010",    # waiting: off the CPU
                "4 Sleeper|ntdll.dll+1010",                                     # a thread that only waits
                "# t0_ns 900",                                                  # resumed: its ms start again
                "0 sead::MainThread|longshot-game.exe+6010",                     # f_80001000__s0.cold.1: LLVM's cold part of a mod body
                "0 Worker|longshot-game.exe+4010",                               # f_180002000: the wrapped body of f_80002000
                "2 Worker|longshot-game.exe+5010"]) + "\n", encoding="utf-8")   # f_80001000__s0: a mod's switched-off body
            gaps = []
            S = um.read_samples([str(run)], t, None, {0x80001000: 7, 0x80002000: 9}.get, gaps)
            # (hot code: the cache lines the samples on the CPU landed in, once each however many samples, and the 4 KB pages they
            # are in; a sample's callers and a waiting one add none; a function's bodies together)
            hc = Path(t) / "hc"
            hc.mkdir()
            (hc / "all.txt").write_text("\n".join([
                "0 A|longshot-game.exe+1000", "1 A|longshot-game.exe+103f", "2 A|longshot-game.exe+1040;longshot-game.exe+3000",
                "3 A|longshot-game.exe+5010", "4 A|longshot_vk.dll+1010", "5 A|ntdll.dll+1010;longshot-game.exe+4010",
                "6 B|longshot-game.exe+1000", "7 B|amdvlk64.dll+2fc0", "8 B|amdvlk64.dll+3000"]) + "\n", encoding="utf-8")
            part = um.np.array([0.0] * 7 + [0.25, 0.0, 0.5])
            H = um.read_samples([str(hc)], t, None, {0x80001000: 7, 0x80002000: 9}.get, [], part=part)["hot"]
            label = ["draw" if "draw" in f[0] else f[0] for f in H["fns"]]   # (demangled only where llvm-cxxfilt is)
            named = {r[0]: {label[j]: (n, v) for j, n, v in r[5]} for r in H["threads"]}
            assert [r[:5] for r in H["threads"]] == [[None, 6, 5, 3, 2], ["A", 4, 3, 3, 2], ["B", 3, 3, 1, 1]], H["threads"]
            assert named["A"] == {"f_80001000": (3, 44.4444), "draw": (1, 11.1111)}, named
            assert named["B"] == {"f_80001000": (1, 11.1111), "amdvlk64.dll": (2, 22.2222)}, named
            assert named[None]["f_80001000"] == (3, 55.5556), named   # (a line two threads ran counts once)
            # (compiled: the bodies that ran, each up to the next symbol; none for a module without names)
            # (what runs: a quarter of it in the profile; only the sampled lines of a function no profile counts, or that ran less in it)
            assert {k: f[2:] for k, f in zip(label, H["fns"])} == {"f_80001000": [7, 0x2000, 0x800, 0x800], "draw": [-1, None, 64, 0], "amdvlk64.dll": [-1, None, 128, 0]}, H["fns"]
            assert [r[6:8] for r in H["threads"]] == [[0x800 + 192, 0x2000], [0x800 + 64, 0x2000], [0x800 + 128, 0x2000]], H["threads"]
            # (an ELF map's last function of .text: up to the section's end, not the gap to .plt; an older build's map beside
            # it names nothing: its function at 1000 would be a row of its own)
            el = Path(t) / "el"
            (el / "run").mkdir(parents=True)
            (el / "longshot-game.map").write_text("             VMA              LMA     Size Align Out     In      Symbol\n"
                                                  "             1000             1000       40    16 .text\n"
                                                  "             1000             1000       40    16         /b/lifted/lifted_hot_1.o:(.text.f_80001000)\n"
                                                  "             1000             1000       20     1                 f_80001000\n"
                                                  "             1020             1020       20     1                 f_80002000\n"
                                                  "             2000             2000       40    16 .plt\n", encoding="utf-8")
            (el / "longshot.map").write_text("             VMA              LMA     Size Align Out     In      Symbol\n"
                                             "             1000             1000       40    16 .text\n"
                                             "             1000             1000       40    16         /b/old.o:(.text.old)\n"
                                             "             1000             1000       40     1                 old_function\n", encoding="utf-8")
            (el / "run" / "all.txt").write_text("0 A|longshot+1008\n1 A|longshot+1028\n", encoding="utf-8")   # (a Steam Deck's: the game runs as longshot)
            E = um.read_samples([str(el / "run")], el, None, {0x80001000: 7, 0x80002000: 9}.get, [])["hot"]["fns"]
            assert {f[2]: f[3] for f in E} == {7: 0x20, 9: 0x20}, E
            # (a COFF map's last function of section 0001: no size, the gap to section 0002 is not its code)
            co = Path(t) / "co"
            (co / "run").mkdir(parents=True)
            (co / "longshot-game.map").write_text(" longshot-game\n\n Preferred load address is 0000000140000000\n\n Start Length Name Class\n"
                                                  " 0001:00000000       f_80001000                 0000000140001000     a.o\n"
                                                  " 0001:00000020       f_80002000                 0000000140001020     a.o\n"
                                                  " 0002:00000000       data                       0000000140002000     a.o\n", encoding="utf-8")
            (co / "run" / "all.txt").write_text("0 A|longshot-game.exe+1008\n1 A|longshot-game.exe+1028\n", encoding="utf-8")
            C = um.read_samples([str(co / "run")], co, None, {0x80001000: 7, 0x80002000: 9}.get, [])["hot"]["fns"]
            assert {f[2]: f[3] for f in C} == {7: 0x20, 9: None}, C
            # (a map without a load address: Names' base for an .exe, and the bodies' sizes with it)
            mp = co / "longshot-game.map"
            mp.write_text(mp.read_text(encoding="utf-8").replace(" Preferred load address is 0000000140000000\n", ""), encoding="utf-8")
            C = um.read_samples([str(co / "run")], co, None, {0x80001000: 7, 0x80002000: 9}.get, [])["hot"]["fns"]
            assert {f[2]: f[3] for f in C} == {7: 0x20, 9: None}, C
            part[7] = 0.001
            low = um.read_samples([str(hc)], t, None, {0x80001000: 7, 0x80002000: 9}.get, [], part=part)["hot"]
            assert max(f[4] for f in low["fns"]) == 192 and low["threads"][0][6] == 6 * 64, low
            # (two overloads shown: each keeps its parameters, so their rows stay apart; one name alone loses them, as above)
            ov = Path(t) / "ov"
            (ov / "run").mkdir(parents=True)
            for f in ("longshot-game.map", "ntdll.dll.map"):
                (ov / f).write_bytes((Path(t) / f).read_bytes())
            (ov / "longshot_vk.map").write_text((Path(t) / "longshot_vk.map").read_text(encoding="utf-8")
                                                + " 0001:00000001       _ZN5mkwvk4drawEf           0000000180002000     vk_vk_draw.o\n",
                                                encoding="utf-8")
            (ov / "run" / "all.txt").write_text("0 A|longshot_vk.dll+1010\n0 B|longshot_vk.dll+2010\n", encoding="utf-8")
            O = um.read_samples([str(ov / "run")], ov, None, {}.get, [])
            # (every place a thread waits is kept, to add up in a shared report those that are one there)
            wt = Path(t) / "wt"
            wt.mkdir()
            (wt / "all.txt").write_text("".join(f"{k} A|ntdll.dll+1010;longshot-game.exe+{k}010\n" for k in range(1, 7)), encoding="utf-8")
            W = um.read_samples([str(wt)], t, None, {}.get, [])["threads"][0]["waits"]
            assert len(W) > 4 and abs(sum(v for _, v in W) - 100) < 0.01, W
            # (frames: presents at 0.5, 4.5, 8.5 and 13 ms after the sampler's t0, on the same clock; samples every ms or so)
            fr = Path(t) / "fr"
            fr.mkdir()
            (fr / "all.txt").write_text("\n".join([
                "# t0_ns 1000000000",
                "0 sead::MainThread|longshot-game.exe+1010",    # before the first whole frame: left out
                "1 sead::MainThread|longshot-game.exe+1010",    # frame 1 (0.5 to 4.5 ms)
                "2 sead::MainThread|longshot-game.exe+1010",
                "3 sead::MainThread|ntdll.dll+1010",            # waiting: an instant, not on the CPU
                "6 sead::MainThread|longshot-game.exe+1010",    # frame 2 (4.5 to 8.5 ms)
                "7 Worker|longshot-game.exe+4010",              # f_180002000: f_80002000's wrapped body
                "7 Worker|longshot-game.exe+1010",              # another thread named Worker: a pool of 2
                "7 sead::MainThread|ntdll.dll+1010",
                "12 sead::MainThread|longshot-game.exe+1010",   # frame 3 (8.5 to 13 ms)
                "14 sead::MainThread|ntdll.dll+1010",           # after frame 3: the sampler pauses until 30 ms
                "# t0_ns 1030000000",
                "0 sead::MainThread|ntdll.dll+1010",            # in the frame from 20 to 31 ms, which began in the pause: left out
                "3 sead::MainThread|longshot-game.exe+1010",    # frame 31 to 35 ms
                "9 sead::MainThread|ntdll.dll+1010"]) + "\n", encoding="utf-8")   # frame 35 to 39 ms
            ends = (1000500000, 1004500000, 1008500000, 1013000000, 1020000000, 1031000000, 1035000000, 1039000000)
            # (the first row has no interval; the fifth's isn't a number, the sixth's is below 0: frames still end there)
            odd = {4: "x", 5: -11000000}
            (fr / "presents.csv").write_text("frame,return_ns,interval_ns\n" + "".join(
                f"{k},{e},{odd.get(k, e - ends[k - 1] if k else 0)}\n" for k, e in enumerate(ends)) + "8,1043000000,4", encoding="utf-8")   # (a killed run: its last row cut short in its interval)
            (fr / "game.log").write_text("[hos host] longshot 983d4e30d-dirty (source a05a96ee)\n[hos host] boot: 16384 MB of memory, 0 MB of swap\n"
                                         "[hos host] vk: device 0: Test GPU, Vulkan 1.3, driver 0x1, type 2, id 1:2\n"
                                         "[hos host] vk: device 1: Chosen GPU, Vulkan 1.3, driver 0x2, type 1, id 3:4\n"
                                         "[hos host] vk: Chosen GPU, Vulkan 1.3, driver 0x2; mesh shaders 0\n"
                                         "[hos host] report: cpu Test CPU (4 threads), 8 GB\n[hos host] report: os Test OS 1\n", encoding="utf-8")
            (fr / "load.json").write_text('{"window_present_s": [0, 0.05]}', encoding="utf-8")
            fps, _, times = sys.modules["profiling.cpu"].window_of(str(fr))   # (the cut row left out here too)
            assert abs(fps - 7 / 0.05) < 1e-6 and times == [4.0, 4.0, 4.0, 4.0, 4.5], (fps, times)
            P = um.read_samples([str(fr)], t, None, {0x80001000: 7, 0x80002000: 9}.get, [])
            pl = Path(t) / "pool"
            pl.mkdir()
            (pl / "all.txt").write_text("".join(f"{ms} WorkerN|longshot-game.exe+1010\n" for ms in (0, 2, 4, 4)), encoding="utf-8")
            W_ = um.read_samples([str(pl)], t, None, {0x80001000: 7}.get, [])
            W = W_["threads"][0]
        lay = {}
        for c, l, v, top in S["cats"]:
            lay[l] = lay.get(l, 0) + v
        assert S["instants"] == 5 and lay == {"game": 80.0, "render": 40.0, "runtime": 20.0, "driver": 20.0}, (S["instants"], lay)
        assert ["os/nvn-bridge", "render", 20.0, [["nvnQueueSubmit", 20.0, -1]]] in S["cats"], S["cats"]
        assert S["fn"] == {"7": 60.0, "9": 20.0}, S["fn"]
        th = {x["name"]: x for x in S["threads"]}
        assert th["Presentation_Thread"]["cpu"] == 40.0 and th["Presentation_Thread"]["busy"] == 66.7, th["Presentation_Thread"]
        assert th["sead::MainThread"]["lay"] == {"game": 40.0, "render": 20.0, "runtime": 20.0}, th["sead::MainThread"]
        assert th["sead::MainThread"]["fns"] == {"7": 40.0} and th["Worker"]["fns"] == {"9": 20.0, "7": 20.0}, th
        assert th["Sleeper"]["cpu"] == 0 and th["Sleeper"]["busy"] == 0, th["Sleeper"]
        assert ["f_80002000", "game/lifted", 20.0, 9] in th["Worker"]["top"], th["Worker"]["top"]   # (the wrapped body, by its function)
        assert not gaps, gaps
        # (a C++ name shown demangled, without its parameters, when a demangler is on this PC; as it is without one)
        shown = "mkwvk::draw" if sys.modules["profiling.symbols"].demangler() else "_ZN5mkwvk4drawEi"
        assert ["render/draw-translation", "render", 20.0, [[shown, 20.0, -1]]] in S["cats"], S["cats"]
        both = sorted(k for c in O["cats"] for k, _, _ in c[3])
        assert both == (["mkwvk::draw(float)", "mkwvk::draw(int)"] if shown != "_ZN5mkwvk4drawEi" else ["_ZN5mkwvk4drawEf", "_ZN5mkwvk4drawEi"]), both
        F = P["frames"][0]
        assert (F["end"], F["ms"], F["inst"]) == ([4.0, 8.0, 12.5, 34.5, 38.5], [4.0, 4.0, 4.5, 4.0, 4.0], [3, 2, 1, 1, 1]), F
        assert F["threads"] == [["sead::MainThread", 1, [2, 1, 1, 1, 0]], ["Worker", 2, [0, 2, 0, 0, 0]]], F["threads"]
        assert F["lay"] == {"game": [2, 3, 1, 1, 0]} and F["keys"] == [["f_80001000", 7], ["f_80002000", 9]], (F["lay"], F["keys"])
        assert F["fns"] == [[[0, 2]], [[0, 2], [1, 1]], [[0, 1]], [[0, 1]], []], F["fns"]
        # (two threads named Worker sampled in one instant: a pool of 2, its time per thread)
        pw = {x["name"]: x for x in P["threads"]}["Worker"]
        assert pw["pool"] and pw["n"] == 2 and abs(pw["cpu"] - 200 / P["instants"]) < 1e-3, pw
        sp = P["specs"]
        # (the run's own CPU and OS, from its log: a map made on another PC from these runs names their machine, not its own)
        assert sp["gpu"] == "Chosen GPU" and sp["ram_mb"] == "16384" and sp["cpu"] == "Test CPU (4 threads)" and sp["os"] == "Test OS 1"
        assert sp["version"] == "983d4e30d-dirty (source a05a96ee)", sp   # (an untagged build's commit, with local changes)
        assert not any(t in str(v) for v in sp.values()), sp   # (no paths of this PC)
        # (a pool of 1 in one run and 2 in another, as long, every worker always busy: saturated, not 75 %)
        th = [{"name": "WorkerN", "pool": True, "n": 2, "w": 1.5, "serial": False, "cpu": 150.0, "busy": 100.0, "waits": []}]
        assert um.limit_of(None, None, th)["kind"] == "full", um.limit_of(None, None, th)
        # (a pool at its full width only in the run's last instant: three instants of 1, 1 and 2 workers, 2 the run's width)
        assert W["w"] == 2 and W["n"] == 2 and W["pool"], W
        # (what Export report saves: the same time, all game code one row, and nothing that names a game function)
        for samples in (S, P, um.demo()["samples"]):
            R = um.shareable(samples)
            assert not re.search(r"f_[0-9a-f]{8}|8000[12]000", json.dumps(R)), json.dumps(R)[:2000]
            assert "f_" in json.dumps(samples)   # (the control: the local data does name them)
            assert R["fn"] == {} and all(t["fns"] == {} for t in R["threads"])
            assert [c[:3] for c in R["cats"]] == [c[:3] for c in samples["cats"]]
            for a, b in zip(samples["threads"], R["threads"]):
                assert (a["name"], a["cpu"], a["lay"], a.get("w"), a["n"]) == (b["name"], b["cpu"], b["lay"], b.get("w"), b["n"])
                game = [r for r in b["top"] if r[0] == "game code"]
                assert [r[2] for r in game] == ([a["lay"]["game"]] if a["lay"].get("game") else []), (a["lay"], game)
            for a, b in zip(samples["hot"]["threads"], R["hot"]["threads"], strict=True):
                assert a[:5] == b[:5] and a[6:8] == b[6:8] and abs(sum(r[2] for r in a[5]) - sum(r[2] for r in b[5])) < 0.01, (a, b)
                gr = [r for r in b[5] if R["hot"]["fns"][r[0]][0] == "game code"]   # (a thread's own game row: its game functions' sizes)
                assert [r[1] for r in gr] == ([a[3]] if a[3] else []), (a[3], b[5])
                mine = [(samples["hot"]["fns"][j], m) for j, m, _ in a[5] if samples["hot"]["fns"][j][1].startswith("game")]
                r = sum(max(um.LINE * m, f[5]) for f, m in mine)   # (the thread's own lines, or the play profile's estimate)
                assert not gr or R["hot"]["fns"][gr[0][0]][3:] == ([sum(f[3] or 0 for f, _ in mine), r, r] if a[0] is not None else R["hot"]["fns"][0][3:]), (gr, mine)
            game = [f for f in samples["hot"]["fns"] if f[1].startswith("game")]
            assert R["hot"]["fns"][0] == ["game code", "game/lifted", -1, sum(f[3] or 0 for f in game), sum(f[4] for f in game), sum(f[4] for f in game)], R["hot"]["fns"][0]
            assert all(f[2] == -1 for f in R["hot"]["fns"])
            assert all(f[0] == "game code" for f in R["hot"]["fns"] if f[1].startswith("game")), R["hot"]["fns"]   # (game code: only as rows of its own)
            for a, b in zip(samples["frames"], R["frames"]):
                assert [sum(n for _, n in f) for f in a["fns"]] == [sum(n for _, n in f) for f in b["fns"]]
                assert all(i == -1 for _, i in b["keys"]) and len({k for k, _ in b["keys"]}) == len(b["keys"])
        assert um.shareable({**S, "threads": [dict(th[0], lay={}, top=[], n=1, waits=[["nn::os::Wait from f_80001000", 30.0],
                             ["nn::os::Wait from f_80002000.cold.1", 12.5]])]})["threads"][0]["waits"] == [["nn::os::Wait from game code", 42.5]]
        # (the verdict's text from the merged waits; a run's name and a switch's value that hold an address)
        two = dict(th[0], name="sead::MainThread", pool=False, n=1, w=1, cpu=50.0, serial=True, lay={}, top=[],
                   waits=[["nn::os::Wait from f_80001000", 30.0], ["nn::os::Wait from f_80002000", 20.0]])
        R = um.shareable({**P, "threads": [two], "limit": um.limit_of(None, None, [two]), "runs": ["run-f_80001000"],
                          "frames": [{**P["frames"][0], "run": "run-f_80001000"}], "specs": {"switches": "HOS_X=0x80001000 HOS_Y=1"}})
        assert "nn::os::Wait from game code (50.0 %)" in R["limit"]["text"] and "30.0" not in json.dumps(R["limit"]), R["limit"]
        # (host labels that end in a guest address: an unnamed thread, a kernel named after the function it replaces)
        F = {**P["frames"][0], "threads": [["Thread_80001000", 1, [1]]], "keys": [["cloth_bones_80001000", -1]], "fns": []}
        Q = um.shareable({**P, "threads": [dict(two, name="Thread_80001000", top=[["cloth_bones_80001000", "game", 5.0, -1],
                                                                               ["tick_80001000", "driver", 5.0, -1]])], "frames": [F]})
        assert "80001000" not in json.dumps(Q), json.dumps(Q)
        assert Q["threads"][0]["name"] == Q["frames"][0]["threads"][0][0] == "Thread" and Q["frames"][0]["keys"] == [["cloth_bones", -1]], Q
        assert R["runs"] == [R["frames"][0]["run"]] == ["run-game code"] and R["specs"] == {"switches": "HOS_X=game code HOS_Y=1"}, R["specs"]
        assert "| 200.00 | 66.7" not in um.measured(W_) and "| 133.33 | 66.7 % |" in um.measured(W_), um.measured(W_)   # (the bars' share)
        # (one API's callers, seven of them: their whole share, not that of the first few)
        many = dict(two, waits=[[f"nn::os::Wait from f_8000{k}000", 5.0] for k in range(7)] + [["a", 6.0], ["b", 5.5]])
        W7 = um.shareable({**P, "threads": [many], "limit": None})["threads"][0]["waits"]
        assert W7[0] == ["nn::os::Wait from game code", 35.0], W7
        # (addresses on their own, after a dash, short offsets; not a size, a date or a version)
        assert [um.pub(x) for x in ("profile-80001000", "profile-0000000080001000", "X=0x1000", "a f_00001000.cold b", "X=0X1000 m.80001000 f_80001000é", "run-20261212 4096 4.1.0")] == \
            ["profile-game code", "profile-game code", "X=game code", "a game code b", "X=game code m.game code game codeé", "run-20261212 4096 4.1.0"]
        rep = um.measured(S)
        assert "## Hot code" in rep and "| f_80001000 | " in rep.split("## Hot code")[1], rep
        assert "## Measured time by thread" in rep and "| render | 40.00 |" in rep and "| layer |" in rep and "| Sleeper | 0.00 |" in rep, rep

    def test_memory_map(self):
        # (memory_map.py: each range under what it is. Linux's smaps, made up: the guest's window by where
        # pagemap has its pages, one mapping or many; what is in swap held but not in RAM, a program's data with its code, a data file apart)
        at = lambda a, b, perm, path, rss, swap=0: f"{a:x}-{b:x} {perm} 00000000 00:00 0    {path}\nSize: 1 kB\nRss: {rss} kB\nPss: 1 kB\nSwap: {swap} kB\n"
        G, M, K = mm.GUEST_BASE, 1 << 20, 1024

        class Pages:   # (pagemap: 3 pages in RAM at the program's start, 1 at the end of the heap's second block, no others; this process's alone)
            live = {G + 0x80000000 + k * 4096: 1 << 63 | 1 << 56 for k in range(3)} | {G + 0x1000000000 + 4 * M - 4096: 1 << 63 | 1 << 56}

            def __init__(self, more=()):
                self.live = {**self.live, **dict(more)}

            def seek(self, off):
                self.page = off // 8

            def read(self, n):
                b = bytearray(n)
                for a, v in self.live.items():
                    if 0 <= (k := a // 4096 - self.page) * 8 < n:
                        b[8 * k:8 * k + 8] = (v | 5).to_bytes(8, "little")
                return bytes(b)
        assert mm.present(Pages(), G + 0x80000000 + 4096, G + 0x1000000000 + 4 * M - 4096) == {G + 0x80000000: [8192, 0, 0]}   # (its ends cut inside a block)
        with self.assertRaises(OSError):   # (ended halfway: its pages read short)
            mm.present(io.BytesIO(bytes(4096)), 0, 4 * M)
        # (the whole window in one mapping, as the host makes it; in the test only 80 GB of it)
        one = mm.from_smaps(at(G, G + (80 << 30), "rw-s", "/memfd:guest (deleted)", 12, 12), lambda lo, hi: mm.present(Pages(), lo, hi))
        assert one["guest"] == [[0x400, 12 * K, 12 * K], [0x8001, 4 * K, 4 * K]] and one["rows"] == [["guest", "in swap, place not known", 8 * K, 0]], one
        # (a mapping merged with its neighbour below the window: its pages in the window the game's, in RAM or in swap, the rest the
        # host's; of smaps' swap the page that pagemap has nowhere is neither's)
        mine, swapped = 1 << 63 | 1 << 56, 1 << 62
        near = [(G - 4 * M + k * 4096, mine) for k in range(5)] + [(G - 4096, swapped)] + [(G + 0x80000000 + k * 4096, swapped) for k in (5, 6)]
        edge = mm.from_smaps(at(G - 4 * M, G + 0x80000000 + 4 * M, "rw-p", "", 32, 16), lambda lo, hi: mm.present(Pages(near), lo, hi))
        assert edge["guest"] == [[0x400, 20 * K, 12 * K]] and edge["rows"] == [["direct", "memory with no name", 24 * K, 20 * K], ["direct", mm.EDGE, 4 * K, 0]], edge
        # (4 pages read but never written, the kernel's page of zeros: in pagemap, not in Rss. With 2 of the 4 the process's (shared
        # with a child), they are in RAM and which isn't known; with all 4, or in a file's mapping whatever its Rss, they are in their places)
        zeros = [(G + 0x80000000 + k * 4096, 1 << 63) for k in range(8, 12)]
        anon = lambda rss, path="": mm.from_smaps(at(G + 0x80000000, G + 0x80000000 + 4 * M, "rw-p", path, rss), lambda lo, hi: mm.present(Pages(zeros), lo, hi))
        assert (z := anon(12))["guest"] == [[0x400, 12 * K, 12 * K]] and z["rows"] == [], z
        assert (z := anon(20))["guest"] == [[0x400, 12 * K, 12 * K]] and z["rows"] == [["guest", "in RAM, place not known", 8 * K, 8 * K]], z
        assert anon(28)["guest"] == anon(20, "/memfd:guest (deleted)")["guest"] == [[0x400, 28 * K, 28 * K]] and anon(28)["rows"] == anon(20, "/memfd:guest (deleted)")["rows"] == []
        # (pages freed between the two reads are not in swap)
        gone = mm.from_smaps(at(G, G + (80 << 30), "rw-s", "/memfd:guest (deleted)", 100), lambda lo, hi: mm.present(Pages(), lo, hi))
        assert gone["rows"] == [] and len(gone["guest"]) == 2, gone
        m = mm.from_smaps(at(G + 0x80000000, G + 0x80000000 + 4 * M, "rw-s", "/memfd:guest (deleted)", 1024, 1024) + at(0x1000, 0x2000, "r--p", "/opt/game/longshot-game", 100)
                          + at(0x2000, 0x3000, "r-xp", "/opt/game/longshot-game", 200) + at(0x3000, 0x4000, "rw-p", "", 300, 50) + at(0x5000, 0x6000, "r--s", "/home/x/programs.song", 400) + at(0x6000, 0x7000, "r--p", "/lib/libc.so.6", 7)
                          + at(0x7000, 0x8000, "rw-p", "[heap]", 500) + at(0x9000, 0xa000, "rw-p", "[stack]", 60) + at(0xb000, 0xc000, "rw-s", "/dev/dri/renderD128", 6))
        assert m["guest"] == [] and m["rows"][:2] == [["guest", "in RAM, place not known", M, M], ["guest", "in swap, place not known", M, 0]], m   # (no pagemap)
        assert m["rows"][2:] == [["heap", "the C heap's first part", 500 * K, 500 * K], ["files", "programs.song", 400 * K, 400 * K], ["direct", "memory with no name", 350 * K, 300 * K],
                             ["code", "longshot-game", 300 * K, 300 * K], ["stacks", "thread stacks", 60 * K, 60 * K], ["code", "libc.so.6", 7 * K, 7 * K], ["gpu", mm.GPU, 6 * K, 6 * K]], m["rows"]
        large = struct.pack("<6Q", 0x1000, 0x2000, 0, 0, 0x201000, 0x205000)
        assert mm.heap_part(large, 0x205000).startswith("large") and mm.heap_part(large, 0x206000) is None
        assert mm.heap_part(bytes(16) + struct.pack("<I", 0xFFEEFFEE) + bytes(44), 5) == "small blocks" and mm.heap_part(bytes(64), 64) is None
        assert mm.heap_part(b"", 5) is None
        S, seg = mm.SEGMENT, lambda base, links=(8, 16): struct.pack("<3Q", *links, base ^ 0x1234)
        assert mm.segment_key(S, S, seg(S)) == mm.segment_key(5 * S, S, seg(5 * S)) == 0x1234
        assert mm.segment_key(S + 4096, S, seg(S)) is None and mm.segment_key(S, 2 * S, seg(S)) is None and mm.segment_key(S, S, seg(S, (0, 8))) is None

    @unittest.skipUnless(sys.platform == "win32", "Windows' own calls")
    def test_memory_map_of_a_process(self):
        p = subprocess.Popen([sys.executable, "-I", "-c", HOLDER], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        try:
            assert p.stdout.readline().strip() == "ready"
            before, reads, dll = guards(p.pid), [], ctypes.WinDLL

            def spied(name, **kw):   # (kernel32 with the addresses read from the process kept)
                d = dll(name, **kw)
                if name == "kernel32":
                    read = d.ReadProcessMemory
                    d.ReadProcessMemory = unittest.mock.Mock(side_effect=lambda h, at, buf, n, got: reads.append(at) or read(ctypes.c_void_p(h), ctypes.c_void_p(at), buf, ctypes.c_size_t(n), got))
                return d
            with unittest.mock.patch.object(ctypes, "WinDLL", spied):
                m = mm.from_windows(p.pid)
            assert sum(v >> 8 & 1 for _, v in before.values()) >= 2 and guards(p.pid) == before, before   # (its two threads' stacks can still grow)
            assert (1 << 20, 1) in before.values() and reads
            assert not [hex(a) for a in reads for b, (n, _) in before.items() if b <= a < b + n], "a page with a guard, or that nobody may touch, was read"
        finally:
            p.stdin.close()
            p.wait(30)
            p.stdout.close()
        with self.assertRaises(OSError):   # (ended, its handle still open here: no half of a process passed off as the whole)
            mm.from_windows(p.pid)
        M, rows = 1 << 20, {(g, n): (h, r) for g, n, h, r in m["rows"]}
        h, r = rows[("direct", "blocks of 16 to 256 MB each")]
        assert 64 * M <= h < 70 * M and 16 * M <= r < 20 * M, rows
        assert rows[("gpu", mm.GPU)] == (33 * M, 5 * M), rows
        assert 24 * M <= rows[("heap", "large blocks (about 1 MB and more)")][1] < 32 * M and rows[("heap", "small blocks")][1] >= 78 * M, rows
        assert m["guest"] == [[0x8000, M, M], [0x8001, 2 * M, 2 * M], [0x8002, 2 * M, 0]], m["guest"]
        assert ("code", "ntdll.dll") in {(g, n.lower()) for g, n in rows}, rows

    def test_memory(self):
        # (the Memory view's figures of a run: the log's last budget line with each pool's highest, the process's line, the guest's
        # blocks by the part of the game they are in, small rows folded; no figures: no view)
        line = "[hos host] vk: budget: VRAM {} of 7802 MB ({} MB by the driver, {}): textures {}, staging 128, others 1; RAM 700 MB (the process's private memory 900 MB): imports 600, captures 100\n"
        M = 1 << 20
        with tempfile.TemporaryDirectory() as t:
            run = Path(t)
            assert um.memory(t) is None and um.memory(Path(t, "none")) is None
            # (a run with no budget line: the totals of its load.json or its log are figures too)
            (run / "load.json").write_text(json.dumps({"window_memory": {"rss_mb": 5}}), encoding="utf-8")
            assert (m := um.memory(t))["sys"] == {"rss_mb": 5.0} and m["gpu"] is None and "rss 5" in um.memory_md(m) and 'no "vk: budget:"' in um.memory_md(m), m
            (run / "load.json").unlink()
            (run / "game.log").write_text("[hos host] vk: memory: working set 2000 MB (peak 2100), private 3000 MB, staging 1 MB\n", encoding="utf-8")
            assert (m := um.memory(t))["proc"] == [2000, 2100, 3000] and "2000 in RAM (at most 2100), 3000 private" in um.memory_md(m) and m["specs"] == {}, m   # (not this PC's)
            (run / "game.log").write_text("[hos a] mem: the game's mapped pages 360 MB (peak 360); heap 2 MB; the console's total 9 MB\n", encoding="utf-8")
            assert "360 of pages it maps itself, and a heap of up to 2." in um.memory_md(um.memory(t))
            (run / "game.log").write_text("[hos a] mem: the game's mapped pages 360 MB (peak 360); heap 2 MB; the console's total 9 MB\n[hos b] heap: 4 MB at 0x1000000000\n" + line.format(4129, 4500, "371 MB unaccounted", "4000, target pool 512")
                                          + "[hos host] vk: memory: working set 2000 MB (peak 2100), private 3000 MB, staging 1 MB\n"
                                          + line.format(3129, 3500, "unaccounted n/a", 3000) + "vk: budget: gave back 3 MB from staging at 9% of the allowance\n", encoding="utf-8")
            m = um.memory(t)
            assert m["gpu"] == {"allowed": 7802, "used": 3500, "left": None, "rows": [["textures", 3000, 4000], ["staging", 128, 128], ["others", 1, 1], ["target pool", 0, 512]]}, m["gpu"]   # (a pool empty by then: its peak)
            assert m["ram"]["rows"] == [["imports", 600, 600], ["captures", 100, 100]] and m["proc"] == [2000, 2100, 3000] and m["map"] is None and m["own"] and m["sys"] is None, m
            assert "no memory.json" in um.memory_md(m) and um.memory_md(None) == ""
            (run / "memory.json").write_text(json.dumps({"system": "windows", "rows": [["code", "a.exe", 20 * M, 10 * M], ["code", "b.dll", 3 * M, 2 * M], ["code", "c.dll", M, M],
                                                         ["files", "a-name.txt", 9 * M, 9 * M], ["files", "x.bin", 10 * M, M],
                                                         ["shared", "a-name-shm", 8 * M, 8 * M], ["stacks", "thread stacks", M // 2, 0]],
                                                         "guest": [[0x400, M, M], [0x8000, 2 * M, M], [0x8001, 2 * M, 0], [0x8002, 2 * M, 2 * M]]}), encoding="utf-8")
            (run / "load.json").write_text(json.dumps({"window_memory": {"rss_mb": 5, "avail_mb": None, "swap_mb": 3}}), encoding="utf-8")
            m = um.memory(t)
            assert m["sys"] == {"rss_mb": 5.0} and m["specs"] == {"os": "Windows"}, m   # (memory.json's system, and nothing of this PC)
            assert m["map"]["rows"] == [["code", "a.exe", 20.0, 10.0], ["files", "x.bin", 10.0, 1.0], ["files", "a-name.txt", 9.0, 9.0], ["shared", "a-name-shm", 8.0, 8.0], ["guest", "its heap", 4.0, 1.0],
                                        ["code", "smaller ones", 4.0, 3.0], ["guest", "pages it maps itself", 2.0, 2.0], ["guest", "the program and its data", 1.0, 1.0], ["stacks", "thread stacks", 0.5, 0.0]], m["map"]
            assert "| Programs and libraries | a.exe | 20 | 10 |" in um.memory_md(m)
            # (the heap's size: the last line that says it, with or without a line of mapped pages)
            log = (run / "game.log").read_text(encoding="utf-8")
            parts = lambda: {n: h for g, n, h, _ in um.memory(t)["map"]["rows"] if g == "guest"}
            (run / "game.log").write_text(log + "[hos a] mem: the game's mapped pages 620 MB (peak 620); heap 2 MB; the console's total 9 MB\n", encoding="utf-8")
            assert parts() == {"its heap": 2.0, "pages it maps itself": 4.0, "the program and its data": 1.0}, parts()
            (run / "game.log").write_text("[hos b] heap: 4 MB at 0x1000000000\n", encoding="utf-8")
            assert parts()["its heap"] == 4.0 and um.memory(t)["game"] is None, parts()
            # (the pools count more than the driver: the sign stays, and it is no pool of its own)
            (run / "game.log").write_text(line.format(4129, 4000, "-129 MB unaccounted", 4000), encoding="utf-8")
            assert (n := um.memory(t))["gpu"]["left"] == -129 and "count 129 MB more" in um.memory_md(n) and "| not the" not in um.memory_md(n), n["gpu"]
            # (an exported report: no file's name in it, their sizes in one row)
            D = um.demo()["samples"]
            R = um.shareable({**D, "mem": m})["mem"]
            assert "a-name" not in json.dumps(R) and ["files", "all of it", 19.0, 10.0] in R["map"]["rows"] and "a-name" in json.dumps(m), R["map"]
            assert um.shareable({**D, "mem": None})["mem"] is None
            assert um.shareable({**D, "mem": {**m, "specs": {"switches": "HOS_X=0x80001000"}}})["mem"]["specs"] == {"switches": "HOS_X=game code"}
            # (code from a file that is not a program or a library: its name stays too; a.exe, a library, goes)
            m2 = {**m, "map": {**m["map"], "rows": m["map"]["rows"] + [["code", "private-project.bin", 16.0, 8.0], ["code", "[Private Project]", 1.0, 1.0], ["code", "[vdso]", 0.1, 0.1],
                                                                           ["direct", "Private Project", 16.0, 16.0], ["direct", "blocks of 16 to 256 MB each", 2.0, 1.0]]}}
            R2 = um.shareable({**D, "mem": m2})["mem"]["map"]["rows"]
            assert "rivate" not in json.dumps(R2) and "a.exe" not in json.dumps(R2) and ["code", "all of it", 41.1, 22.1] in R2, R2
            assert ["direct", "named by a program", 16.0, 16.0] in R2 and ["direct", "blocks of 16 to 256 MB each", 2.0, 1.0] in R2, R2
            m3 = {**m2, "map": {**m2["map"], "system": "linux", "rows": m2["map"]["rows"] + [["direct", "blocks Private Project", 1.0, 1.0]]}}
            R3 = um.shareable({**D, "mem": m3})["mem"]["map"]["rows"]   # (on Linux a "blocks ..." name is a program's too)
            assert "rivate" not in json.dumps(R3) and ["direct", "named by a program", 19.0, 18.0] in R3, R3
            m3["map"]["rows"].append(["direct", mm.EDGE, 9.0, 0.0])
            assert ["direct", mm.EDGE, 9.0, 0.0] in um.shareable({**D, "mem": m3})["mem"]["map"]["rows"]
            # (what couldn't be placed is a row of its own however small)
            small = um.mapped({"system": "linux", "rows": [["direct", n, M, M] for n in ("a", "b", mm.EDGE)], "guest": []}, None)["rows"]
            assert ["direct", mm.EDGE, 1.0, 1.0] in small and ["direct", "smaller ones", 2.0, 2.0] in small, small

    @unittest.skipUnless(shutil.which("node"), "needs node")
    def test_memory_view(self):
        # (map.html's Memory view, of this PC's data and of the report exported from it: the memory's run was on another PC than the
        # samples; what of the pools the process's RAM has, as REPORT.md says it; pools over the driver's count apart from the boxes;
        # a run with no budget line)
        html = (ROOT / "scripts/function_map/map.html").read_text(encoding="utf-8")
        parts = "".join(html[(a := html.index(first)):html.index(end, a) + (end == "\n")] for first, end in PAGE_PARTS)
        D = um.demo()["samples"]
        with tempfile.TemporaryDirectory() as t:
            def view(mem):
                (Path(t) / "data.json").write_text(json.dumps({"samples": {**D, "mem": mem}, "report": um.shareable({**D, "mem": mem})}), encoding="utf-8")
                (Path(t) / "page.js").write_text(PAGE % parts, encoding="utf-8")
                r = subprocess.run([shutil.which("node"), str(Path(t) / "page.js"), str(Path(t) / "data.json")], capture_output=True, text=True, encoding="utf-8")
                assert r.returncode == 0, r.stderr
                return json.loads(r.stdout)
            run = Path(t) / "run"
            run.mkdir()
            (run / "game.log").write_text("[hos host] report: cpu Other CPU\n[hos host] report: os Other OS\n[hos host] vk: textures: an integrated GPU\n"
                                          "[hos host] vk: budget: VRAM 4129 of 7802 MB (4000 MB by the driver, -129 MB unaccounted): textures 4129; "
                                          "RAM 700 MB (the process's private memory 900 MB): imports 600, captures 100\n", encoding="utf-8")
            (run / "memory.json").write_text(json.dumps({"system": "linux", "rows": [["code", "a", 9 << 20, 9 << 20]], "guest": []}), encoding="utf-8")
            (run / "process.json").write_text(json.dumps({"env": {"HOS_FPS_MAX": "77"}}), encoding="utf-8")
            (run / "longshot_options.ini").write_text("quality_preset=5\n", encoding="utf-8")
            m = um.memory(run)
            assert m["note"] == um.RAM_NOTE["linux"] and m["note"] in um.memory_md(m) and not m["own"], m
            for h, whose in zip(view(m), ("", "their PC: "), strict=True):
                assert f"Measured on {whose}Other CPU, " in h and "Other OS" in h and "Demo CPU" not in h, h[:600]
                assert "<dd>HOS_FPS_MAX=77</dd>" in h and "<dd>quality_preset=5</dd>" in h, h[:900]
                assert m["note"] in h and "don't add" not in h, h
                assert re.search(r'count <b class="num">129 MB</b> more', h) and "not the renderer's pools" not in h, h
            (run / "game.log").write_text("[hos host] vk: memory: working set 2000 MB (peak 2100), private 3000 MB, staging 1 MB\n", encoding="utf-8")
            assert "Measured on Linux<" in view(um.memory(run))[0]
            (run / "memory.json").unlink()
            for h, whose in zip(view(um.memory(run)), ("a PC the run doesn't name", "their PC"), strict=True):
                assert f"Measured on {whose}<" in h and "HOS_FPS_MAX=77" in h and "2.0 GB" in h and 'no "vk: budget:" line' in h and "no memory.json" in h, h
            for h in view(D["mem"]):   # (figures the driver counts past the pools: a box of their own)
                assert "not the renderer's pools" in h and "more than the driver" not in h and "Demo CPU" in h, h

    def test_limit_of(self):
        # (only a thread every frame passes through is said to set the frame time; else what was seen, and that it isn't known)
        def thread(name, cpu, serial=False, pool=False):
            return {"name": name, "pool": pool, "n": 1, "serial": serial, "cpu": cpu, "busy": cpu, "waits": [["demo_wait", 5.0]]}
        main = thread("sead::MainThread", 40.0, serial=True)
        busy = um.limit_of(100, 2.0, [main, thread("Background", 99.0)])
        assert busy["kind"] == "full" and busy["thread"] == "Background" and "don't show whether" in busy["text"], busy
        both = um.limit_of(100, 2.0, [dict(main, cpu=95.0), thread("Background", 99.0)])
        assert both["kind"] == "thread" and both["thread"] == "sead::MainThread" and "sets the frame time" in both["text"], both
        # (a worker there for a tenth of the window, always busy then: not full; a pool busier than the main thread is the busiest)
        brief = {"name": "Brief", "pool": False, "n": 1, "w": 0.1, "serial": False, "cpu": 10.0, "waits": []}
        crew = {"name": "Crew", "pool": True, "n": 2, "w": 2, "serial": False, "cpu": 150.0, "waits": []}
        L = um.limit_of(None, None, [thread("sead::MainThread", 30.0, True), brief, crew])
        assert L["kind"] == "none" and L["thread"] == "Crew" and "75.0 % of the time (per thread)" in L["text"], L
        # (a run at its frame rate cap: the GPU and every thread with time left)
        capped = um.limit_of(60, 3.0, [main, thread("Background", 20.0)])
        assert capped["kind"] == "none" and "cap" in capped["text"] and "most likely" not in capped["text"], capped
        assert um.limit_of(100, 9.0, [main])["kind"] == "gpu"

    def test_code_index(self):
        # (the lift's own ranges of each function, from re.py's index: the first function has a piece after the second, whose
        # last instruction the third runs into; the index knows a function this build doesn't have)
        with tempfile.TemporaryDirectory() as t:
            db = sqlite3.connect(Path(t) / "index 1.sqlite")
            db.executescript("CREATE TABLE meta(key TEXT, value TEXT); CREATE TABLE functions(entry INTEGER, insns INTEGER, labels INTEGER, module TEXT, runs TEXT);"
                             "INSERT INTO meta VALUES ('image_sha256', '0badf00d');")
            db.executemany("INSERT INTO functions VALUES (?, ?, 0, 'main', ?)", [(0x1000, 5, "1000-100c,1024-102c"), (0x100c, 3, "100c-1018"),
                           (0x1020, 2, "1014-1018,1020-1024"), (0x9000, 1, "9000-9004")])
            db.commit()
            db.close()
            f, addr, n = Path(t) / "index 1.sqlite", [0x1000, 0x100c, 0x1020], [5, 3, 2]
            texts = [(0x1000, 0x102c), (0x2000, 0x2008)]
            runs, odd = um.read_runs(f, "0badf00d", addr, n, texts)
            with self.assertRaises(ValueError):   # (made from another image)
                um.read_runs(f, "12345678", addr, n, texts)
            # (a function with another count, up to the next one; one it doesn't have, up to the end of its .text; one outside every .text)
            other = um.read_runs(f, "0badf00d", [*addr, 0x2000, 0x3000], [5, 9, 2, 3, 4], texts)
        assert odd == 0 and other[1] == 3 and [r.tolist() for r in other[0]] == [
            [0, 0, 1, 2, 2, 3, 4], [0x1000, 0x1024, 0x100c, 0x1014, 0x1020, 0x2000, 0x3000], [0x100c, 0x102c, 0x1020, 0x1018, 0x1024, 0x2008, 0x3000]], other
        assert [r.tolist() for r in runs] == [[0, 0, 1, 2, 2], [0x1000, 0x1024, 0x100c, 0x1014, 0x1020], [0x100c, 0x102c, 0x1018, 0x1018, 0x1024]], runs
        own, at = um.code_of(runs, 0x1000, 0x2c)
        assert own.tolist() == [0] * 5 + [1] * 3 + [2] * 2 and at.tolist() == [0, 1, 2, 9, 10, 3, 4, 5, 5, 8], (own, at)
        own, at = um.code_of(runs, 0x100c, 0x10)   # (another module's .text: the functions there only)
        assert own.tolist() == [1, 1, 1, 2] and at.tolist() == [0, 1, 2, 2], (own, at)

    def test_cpu_work(self):
        # (three functions at 0x1000, 0x1020 and 0x1040; the first has a piece past the third)
        A = lambda *x: um.np.array(x, dtype=um.np.int64)
        fa, term = A(0x1000, 0x1020, 0x1040), A(0x1008, 0x104c, 0x1064)
        runs = A(0, 0, 1, 2), A(0x1000, 0x1060, 0x1020, 0x1040), A(0x1010, 0x1070, 0x1038, 0x1050)
        blocks = {0x1000: [(0x1000, 10), (0x1060, 5), (0x1068, 2)], 0x1020: [(0x1020, 2)], 0x1040: [(0x1040, 1), (0x1048, 3), (0x1060, 9), (0x1010, 9)],
                  0x9000: [(0x9000, 7)]}
        # 0x1000: 3 instructions to its branch, in its piece 2 to the branch and 2 to the piece's end; 0x1020: no branch, 6 to
        # its end (not 8, to the next entry); 0x1040: 2 to its next block and that one's 2, and nothing for blocks outside its code
        assert (got := (cpu := um.cpu_work(fa, blocks, term, runs))[0].tolist()) == [10 * 3 + 5 * 2 + 2 * 2, 2 * 6, 2 + 3 * 2] and cpu[1] == 3, (got, cpu[1])
        # (two functions that share a tail, the second entering it later: the first's block keeps its whole length)
        runs = A(0, 0, 1, 1), A(0x1000, 0x1050, 0x1020, 0x1058), A(0x1010, 0x1068, 0x1038, 0x1068)
        shared = {0x1000: [(0x1050, 10)], 0x1020: [(0x1058, 1)]}
        assert (got := (cpu := um.cpu_work(fa, shared, term, runs))[0].tolist()) == [60, 4, 0] and cpu[1] == 0, (got, cpu[1])
        B, RET, BRK, NOP = 0x14000001, 0xD65F03C0, 0xD4200000, 0xD503201F
        w = A(B, RET, 0xD61F0000, 0xD65F0BFF, 0xD61F081F, BRK, 0xD4400000, 0, 0x94000001, 0xD63F0000, 0xD4000021, NOP)
        assert um.ends_run(w).tolist() == [True] * 8 + [False] * 4

    def test_native_sites_are_the_kernels_own(self):
        # (the ENGINE table's sites, not its check mode's ends nor the crate's other names; main's own table has the kernels
        # and leaves out the sites the high frame rate owns)
        rs = 'const ENGINE: &[(&str, SiteFn)] = &[\n    ("demo.a", x::on_a),\n    ("demo.b", x::on_b),\n];\n' \
             'const ENDS: &[(&str, SiteFn)] = &[\n    ("demo.aEnd", x::on_a_end),\n];\n'
        assert um.engine_sites(rs) == ["demo.a", "demo.b"] and um.engine_sites("") == []
        # (a site a merged pull request added counts when its doc says the host can do the work)
        docs = {s["name"]: s.get("doc", "") for s in tomllib.loads((ROOT / "game/sites/sites.toml").read_text(encoding="utf-8"))["site"]}
        assert all(um.replaces(docs[s]) for s in (*um.engine_sites((ROOT / um.CLOTH_RS).read_text(encoding="utf-8")), *um.MAIN_SITES))
        assert not any(um.replaces(docs[s]) for s in ("cloth.time", "cloth.solve", "cloth.linksEnd", "movie.frameCount"))
        cloth = um.engine_sites((ROOT / um.CLOTH_RS).read_text(encoding="utf-8"))
        assert "cloth.bend" in cloth and not {"cloth.time", "cloth.solve"} & set(cloth), cloth
        names = set(re.findall(r'^name = "([^"]+)"', (ROOT / "game/sites/sites.toml").read_text(encoding="utf-8"), re.M))
        assert {*cloth, *um.MAIN_SITES} <= names, {*cloth, *um.MAIN_SITES} - names

    def test_out_inside_the_checkout_is_refused(self):
        # (an --out inside the checkout is refused before anything is written)
        bad = ROOT / "scripts" / "function_map" / "out-in-checkout"
        r = subprocess.run([sys.executable, "-I", str(ROOT / "scripts/function_map/update_map.py"), "--demo", "--out", str(bad)],
                           capture_output=True, text=True)
        assert r.returncode and "inside the checkout" in r.stderr and not bad.exists(), (r.returncode, r.stderr)

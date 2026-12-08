"""The replay bench (tests/replay_bench.cpp): the real renderer, loaded as the game loads it, replaying synthetic NVN work on
the real Vulkan device, timed per draw and per dispatch, with a census of the Vulkan commands it records. No game.

In run_all (no GPU): the bench is built with the real vk_api.h, rx_nvn.h, host/nvn_layout.c and vk_loader.h's function
lists, and its --selftest runs: the scenes' op streams walk from NOP_BEGIN to NOP_END as replay() reads them with the draws,
dispatches and binds asked for, broken streams (a record size off by 4, no NOP_END, no NOP_BEGIN) are refused, the programs'
packages carry what vk_shader.cpp reads, and the census numbers handles as first submitted and hashes what each kind
carries.
compare() is checked on census pairs: equal ones agree, and a changed count, kind hash, picture, storage buffers, order
or a kind missing must each be named. Benches built from a stream writer that leaves the NOP_END out, or that gives the
indexed draws no index buffer, or that draws every draw from one place of the geometry pools, or that leaves their
pages unmarked, must fail their self-test. --env names the bench cannot set (switches.def's SETTING and
GONE rows) are refused.

By hand, on a PC with a Vulkan GPU (Windows; Linux without the census), against built renderers:
    python -I tests/test_replay_bench.py --dll A/longshot_vk.dll [--dll-b B/longshot_vk.dll]
        [--env-a K=V ...] [--env-b K=V ...] [--runs N] [--census] [--cxx C] [--headers H] [-- <bench options>]
Each run is its own process from an empty folder; A and B alternate. It prints each run's JSON line, then the medians:
the scene's and the empty frame's replay time, and the replay's time per draw or dispatch: of the fastest frames
(us_each_min, the steadier from run to run) and of the medians (us_each). With --census it also
says how many of the scene's draws and dispatches reached Vulkan, and (A/B) whether the two record the same Vulkan
commands (by kind: count and hash) and the same picture. --cxx and --headers default to what tests/run_all.py finds.
Bench options: --scene draws|dispatches|mixed, --draws N, --dispatches N, --programs N, --textures N, --ubos N,
--change-every N, --arrays, --geom-mb N, --frames N, --warmup N (tests/replay_bench.cpp). The bench's environment is
this one's without its RX_, HOS_, LONGSHOT_ and GAME_ variables: a switch comes from --env-a and --env-b alone. How-to: docs/dev/developing.md, "Benchmark
the replay without the game".
"""
import argparse
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "{cc}", "--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
import srccut  # noqa: E402
from compiler_command import parse_compiler  # noqa: E402   (CC as run_all reads it: a path, or a command with flags)

VK = ROOT / "gpu" / "vk"
WINDOWS = sys.platform == "win32"


def lists_inc():
    """vk_loader.h's VKX_DEVICE, VKX_DEVICE2 and VKX_DEVICE3: the device functions the renderer loads"""
    text = (VK / "vk_loader.h").read_text(encoding="utf-8")
    return srccut.between(text, "#define VKX_DEVICE(X)", "\nnamespace vkx {") + "\n"


def build(cc, cxx, headers, out, source=None):
    """The bench, built into out; its path. host/nvn_layout.c with cc (default: cxx as C)"""
    out.mkdir(parents=True, exist_ok=True)
    (out / "vkx_lists.inc").write_text(lists_inc(), encoding="utf-8")
    src = out / "replay_bench.cpp"
    src.write_text(source if source is not None else (ROOT / "tests" / "replay_bench.cpp").read_text(encoding="utf-8"),
                   encoding="utf-8")
    layout = out / "nvn_layout.o"
    exe = out / ("replay_bench.exe" if WINDOWS else "replay_bench")
    steps = [
        (parse_compiler(cc) if cc else [cxx, "-x", "c"]) + ["-O2", "-c", str(ROOT / "host" / "nvn_layout.c"), "-o",
                                                            str(layout)],
        [cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
         "-Wno-unused-parameter", "-I" + str(out), "-I" + str(VK), "-I" + str(headers), str(src), str(layout),
         "-o", str(exe)] + (["-static", "-lshell32"] if WINDOWS else ["-ldl", "-lpthread"]),   # (Windows: no compiler runtime DLLs beside it)
    ]
    for cmd in steps:
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if r.returncode:
            raise SystemExit("replay bench: the build failed:\n%s\n%s" % (" ".join(cmd), r.stdout))
    return exe


def compare(a, b):
    """What differs between two runs' census (their JSON objects): a list of lines, empty when they record the same"""
    diffs = []
    if a.get("pixels") != b.get("pixels"):
        diffs.append("the picture: %s vs %s" % (a.get("pixels"), b.get("pixels")))
    if a.get("storage") != b.get("storage"):
        diffs.append("the storage buffers the dispatches wrote: %s vs %s" % (a.get("storage"), b.get("storage")))
    ca, cb = a.get("census", {}), b.get("census", {})
    kinds = len(diffs)
    for k in sorted(set(ca) | set(cb)):
        x, y = ca.get(k), cb.get(k)
        if x is None or y is None:
            diffs.append("%s: only in %s (%s calls)" % (k, "A" if y is None else "B", (x or y)[0]))
        elif x[0] != y[0]:
            diffs.append("%s: %d calls vs %d" % (k, x[0], y[0]))
        elif x[1] != y[1]:
            diffs.append("%s: %d calls each, with other arguments" % (k, x[0]))
    if len(diffs) == kinds and a.get("stream") != b.get("stream"):
        diffs.append("the same commands in another order")
    return diffs


def check_compare():
    failures = []
    base = {"pixels": "1", "storage": "s", "stream": "o", "census": {"vkCmdDraw": [10, "a"], "vkCmdPushConstants": [5, "b"]}}
    same = json.loads(json.dumps(base))
    if compare(base, same):
        failures.append("compare: equal runs differ: %s" % compare(base, same))
    broken = {
        "a count changed": ({"vkCmdDraw": [11, "a"]}, "vkCmdDraw: 10 calls vs 11"),
        "a kind's hash changed": ({"vkCmdPushConstants": [5, "c"]}, "vkCmdPushConstants: 5 calls each, with other arguments"),
        "a kind missing": ({"vkCmdDraw": None}, "vkCmdDraw: only in A (10 calls)"),
        "a kind added": ({"vkCmdBindPipeline": [1, "d"]}, "vkCmdBindPipeline: only in B (1 calls)"),
    }
    for what, (change, want) in broken.items():
        other = json.loads(json.dumps(base))
        for k, v in change.items():
            if v is None:
                del other["census"][k]
            else:
                other["census"][k] = v
        got = compare(base, other)
        if got != [want]:
            failures.append("compare: %s: got %s, want [%r]" % (what, got, want))
    other = dict(base, pixels="2")
    if compare(base, other) != ["the picture: 1 vs 2"]:
        failures.append("compare: a changed picture is not named: %s" % compare(base, other))
    other = dict(base, storage="t")
    if compare(base, other) != ["the storage buffers the dispatches wrote: s vs t"]:
        failures.append("compare: changed storage buffers are not named: %s" % compare(base, other))
    other = dict(base, stream="p")
    if compare(base, other) != ["the same commands in another order"]:
        failures.append("compare: another order is not named: %s" % compare(base, other))
    other = dict(base, stream="p", census=dict(base["census"], vkCmdDraw=[11, "a"]))
    if compare(base, other) != ["vkCmdDraw: 10 calls vs 11"]:
        failures.append("compare: another order named beside a changed count: %s" % compare(base, other))
    return failures


def selftest(cc, cxx, headers):
    failures = check_compare() + check_recorded() + check_child_env()
    if (not env_refused(["RX_VK_PART_MAX=1024"]) or not env_refused(["LONGSHOT_SET=a:b=1"])
            or env_refused(["RX_VK_ASYNC=1"])):   # (a SETTING row, the mods' settings, a switch)
        failures.append("env_refused: RX_VK_PART_MAX or LONGSHOT_SET (settings) not refused, or RX_VK_ASYNC (a switch) refused")
    with tempfile.TemporaryDirectory() as t:
        exe = build(cc, cxx, headers, Path(t) / "real")
        r = subprocess.run([str(exe), "--selftest"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=120)
        print(r.stdout, end="")
        if r.returncode or "selftest passed" not in r.stdout:
            failures.append("the bench's self-test failed (exit %d)" % r.returncode)
        # (teeth: a stream writer that leaves the NOP_END out, draws without their index buffer, every draw from the
        # first place of the geometry pools, or the geometry's pages left unmarked must fail it)
        src = (ROOT / "tests" / "replay_bench.cpp").read_text(encoding="utf-8")
        broken = [
            ("no-end", "streams without their NOP_END", "    s.bare(NOP_END);\n    return sc;", "    return sc;",
             "FAIL: scene draws walks"),
            ("no-ibuf", "indexed draws without their index buffer",
             "w.ibufs[static_cast<size_t>(i) % w.ibufs.size()]});", "0});", "FAIL: scene draws walks"),
            ("one-place", "every draw from the first geometry place",
             "w.ibufs[static_cast<size_t>(i) % w.ibufs.size()]});", "w.ibufs[0]});",
             "FAIL: --geom-mb 72: the scene draws"),
            ("unmarked", "the geometry's pages unmarked",
             "for (uint64_t page : geom_pages) g_written.push_back(static_cast<uint32_t>(page));", "",
             "FAIL: --geom-mb 72: every page"),
        ]
        for name, what, anchor, instead, want in broken:
            if src.count(anchor) != 1:
                failures.append("replay_bench.cpp: the anchor %r of the broken variant is gone: update the test" % anchor)
                continue
            exe = build(cc, cxx, headers, Path(t) / name, src.replace(anchor, instead))
            r = subprocess.run([str(exe), "--selftest"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                               timeout=120)
            if r.returncode == 0 or want not in r.stdout:
                failures.append("broken variant (%s): the self-test passed:\n%s" % (what, r.stdout))
            else:
                print("PASS: a bench with %s fails its self-test" % what)
    for f in failures:
        print("FAIL:", f)
    return 1 if failures else 0


def recorded(res):
    """(census runs) the Vulkan draws and dispatches of a scene frame against the scene's: a line, and whether all were
    recorded (the census counts the measured frames, scene and empty alternated; an empty frame draws nothing)"""
    c, frames = res.get("census", {}), res["frames"]
    draws = sum(n for k, (n, _) in c.items() if k.startswith("vkCmdDraw")) / frames
    disp = sum(n for k, (n, _) in c.items() if k.startswith("vkCmdDispatch")) / frames
    ok = draws == res["draws"] and disp == res["dispatches"]   # (more: the renderer's own, a write-back's dispatch)
    return "%s%g of %d draws and %g of %d dispatches a frame reached Vulkan" % (
        "" if ok else "WARNING: ", draws, res["draws"], disp, res["dispatches"]), ok


def check_recorded():
    failures = []
    res = {"frames": 4, "draws": 10, "dispatches": 2,
           "census": {"vkCmdDrawIndexed": [40, "a"], "vkCmdDispatch": [8, "b"], "vkCmdBindPipeline": [3, "c"]}}
    if not recorded(res)[1]:
        failures.append("recorded: every draw and dispatch recorded, yet: %s" % recorded(res)[0])
    res["census"]["vkCmdDrawIndexed"] = [36, "a"]
    if recorded(res)[1] or "9 of 10 draws" not in recorded(res)[0]:
        failures.append("recorded: a skipped draw is not named: %s" % recorded(res)[0])
    res["census"]["vkCmdDrawIndexed"], res["census"]["vkCmdDispatch"] = [40, "a"], [12, "b"]
    if recorded(res)[1]:
        failures.append("recorded: an extra dispatch is not named: %s" % recorded(res)[0])
    return failures


def env_refused(pairs):
    """the --env-a/--env-b names the bench cannot set: switches.def's SETTING rows (read from a system mod's settings,
    which this host has none of), LONGSHOT_SET (the mods' settings for a run) and GONE rows. A line each"""
    text = (VK / "switches.def").read_text(encoding="utf-8")
    rows = {name: kind for kind, name in re.findall(r"^(SETTING|GONE)\((\w+),", text, re.M)}
    out = []
    for pair in pairs:
        name = pair.partition("=")[0]
        if name == "LONGSHOT_SET":
            out.append("LONGSHOT_SET sets mods' settings: the bench's host has none, it would change nothing")
        elif rows.get(name) == "SETTING":
            out.append("%s is a setting (switches.def SETTING): the bench's host has no settings, it would change nothing" % name)
        elif rows.get(name) == "GONE":
            out.append("%s is gone (switches.def GONE)" % name)
    return out


SWITCH_PREFIXES = ("RX_", "HOS_", "LONGSHOT_", "GAME_")


def child_env(base, pairs):
    """A side's environment: base without the renderer's and the game's switches (RX_, HOS_, LONGSHOT_, GAME_), then the
    side's K=V pairs: a switch left in this shell reaches neither side"""
    env = {k: v for k, v in base.items() if not k.upper().startswith(SWITCH_PREFIXES)}
    for pair in pairs:
        k, _, v = pair.partition("=")
        env[k] = v
    return env


def check_child_env():
    failures = []
    if child_env({"RX_VK_X": "0", "PATH": "p"}, ["RX_VK_X=1"]) != {"PATH": "p", "RX_VK_X": "1"}:
        failures.append("child_env: a side's switch does not replace the shell's")
    if child_env({"RX_VK_X": "0", "hos_fps_max": "60"}, []) != {}:
        failures.append("child_env: a switch left in the shell reaches the bench")
    return failures


def run_bench(exe, dll, env_pairs, bench_args, timeout=600, keep_log=None):
    env = child_env(os.environ, env_pairs)
    with tempfile.TemporaryDirectory() as d:   # (the renderer's game folder: empty, its caches thrown away)
        exe_here = Path(d) / exe.name
        shutil.copy2(exe, exe_here)   # (with its mode: executable on Linux)
        log = Path(d) / "replay_bench.log"
        try:
            r = subprocess.run([str(exe_here), "--dll", str(Path(dll).resolve()), *bench_args], cwd=d, env=env,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8",
                               errors="replace", timeout=timeout)
        finally:   # (kept on a timeout too: where it hung)
            if keep_log and log.exists():
                shutil.copy2(log, keep_log)
        tail = log.read_text(encoding="utf-8", errors="replace").splitlines()[-30:] if log.exists() else []
    if r.returncode:
        raise SystemExit("the bench failed (exit %d): %s\n%s" % (r.returncode, r.stderr.strip(), "\n".join(tail)))
    return json.loads(r.stdout)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--cxx", help="the C++ compiler (default: tests/run_all.py's)")
    ap.add_argument("--cc", help="the C compiler, for host/nvn_layout.c (default: tests/run_all.py's with its C++ one, "
                                 "else the C++ one as C)")
    ap.add_argument("--headers", help="Vulkan-Headers' include folder")
    ap.add_argument("--dll", help="the renderer to measure (A)")
    ap.add_argument("--dll-b", help="a second renderer (B); default: A again, with --env-b")
    ap.add_argument("--env-a", action="append", default=[], metavar="K=V")
    ap.add_argument("--env-b", action="append", default=[], metavar="K=V")
    ap.add_argument("--runs", type=int, default=5, help="processes per side, alternated (default 5)")
    ap.add_argument("--census", action="store_true", help="also compare the Vulkan commands recorded and the picture")
    ap.add_argument("--keep-logs", metavar="DIR", help="keep each run's renderer log there (A-1.log, census-B.log, ...)")
    a, rest = ap.parse_known_args()
    bench_args = [x for x in rest if x != "--"]
    if not a.headers or not a.cxx:
        import run_all
        tools = run_all.find_tools()
        if not a.cxx:
            a.cc = a.cc or tools.get("cc")
        a.headers, a.cxx = a.headers or tools["vulkan_headers"], a.cxx or tools["cxx"]
        if not a.headers or not a.cxx:
            sys.exit("--headers <Vulkan-Headers/include> and --cxx <C++ compiler>: tests/run_all.py found %s and %s"
                     % (a.headers, a.cxx))
    if not a.dll:
        sys.exit(selftest(a.cc, a.cxx, a.headers))
    if a.runs < 1:
        sys.exit("--runs: 1 or more")
    refused = env_refused(a.env_a + a.env_b)
    if refused:
        sys.exit("\n".join(refused))
    dropped = sorted(k for k in os.environ if k.upper().startswith(SWITCH_PREFIXES))
    if dropped:
        print("left out of both sides (set them with --env-a and --env-b): " + ", ".join(dropped))
    ab = bool(a.dll_b or a.env_b)
    logs = Path(a.keep_logs) if a.keep_logs else None
    if logs:
        logs.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as t:
        exe = build(a.cc, a.cxx, a.headers, Path(t))
        sides = {"A": (a.dll, a.env_a)}
        if ab:
            sides["B"] = (a.dll_b or a.dll, a.env_b)
        results = {s: [] for s in sides}
        for i in range(a.runs):
            for side, (dll, env) in sides.items():
                res = run_bench(exe, dll, env, bench_args, keep_log=logs and logs / ("%s-%d.log" % (side, i + 1)))
                results[side].append(res)
                print(side, json.dumps(res))
                if res.get("validation_errors"):
                    print("%s: %d validation errors in the renderer's log" % (side, res["validation_errors"]))
        if a.census and ab:   # (one census run each: the timing runs above leave the census off)
            ca = run_bench(exe, sides["A"][0], sides["A"][1], bench_args + ["--census", "--frames", "4"],
                           keep_log=logs and logs / "census-A.log")
            cb = run_bench(exe, sides["B"][0], sides["B"][1], bench_args + ["--census", "--frames", "4"],
                           keep_log=logs and logs / "census-B.log")
            print("census A:", recorded(ca)[0])
            print("census B:", recorded(cb)[0])
            diffs = compare(ca, cb)
            print("census: A and B record the same commands and picture" if not diffs else
                  "census: A and B differ:\n  " + "\n  ".join(diffs))
        elif a.census:
            c = run_bench(exe, a.dll, a.env_a, bench_args + ["--census", "--frames", "4"],
                          keep_log=logs and logs / "census-A.log")
            print("census", json.dumps(c))
            print("census:", recorded(c)[0])
    first = results["A"][0]
    work = first["draws"] + first["dispatches"]   # (a frame's: us each x work = us a frame, what the game's frame sees)
    print("scene %s: %d draws (%s), %d dispatches, %d programs, %d textures, %d ubos, changes every %d, geometry over %s; "
          "%d runs a side" % (
              first["scene"], first["draws"], "indexed" if first["indexed"] else "arrays", first["dispatches"],
              first["programs"], first["textures"], first["ubos"], first["change_every"],
              "%d MB" % first["geom_mb"] if first["geom_mb"] else "8 meshes", a.runs))
    med = {}
    for side, rs in results.items():
        med[side] = {k: statistics.median(r[k] for r in rs) for k in ("us_each_min", "us_each")}
        print("%s: scene %.3f ms, empty %.3f ms; us each: fastest frames %.3f (%.0f us a frame; runs: %s), medians %.3f "
              "(%.0f us a frame; runs: %s)" % (
                  side, statistics.median(r["scene_ms"]["median"] for r in rs),
                  statistics.median(r["empty_ms"]["median"] for r in rs), med[side]["us_each_min"],
                  med[side]["us_each_min"] * work, ", ".join("%.3f" % r["us_each_min"] for r in rs),
                  med[side]["us_each"], med[side]["us_each"] * work, ", ".join("%.3f" % r["us_each"] for r in rs)))
    if ab:
        for k, what in (("us_each_min", "fastest frames"), ("us_each", "medians")):
            a_, b_ = med["A"][k], med["B"][k]
            if a_:
                print("B - A, %s: %+.3f us each (%+.1f %%), %+.0f us a frame of %d draws and dispatches" % (
                    what, b_ - a_, 100.0 * (b_ - a_) / a_, (b_ - a_) * work, work))
    return 0


if __name__ == "__main__":
    sys.exit(main())

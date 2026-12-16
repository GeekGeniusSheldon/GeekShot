"""Run the replay bench (gpu/vk/tests/replay/replay_bench.cpp) by hand, on a PC with a Vulkan GPU (Windows; Linux without
the census), against built renderers: the real renderer, loaded as the game loads it, replaying synthetic NVN work on the
real Vulkan device, timed per draw and per dispatch, with a census of the Vulkan commands it records. No game. Its
self-test is a check (`mise run test -- -R replay_bench`). How-to: docs/dev/developing.md, "Benchmark the replay without
the game".

    python -I scripts/replay_bench.py --dll A/longshot_vk.dll [--dll-b B/longshot_vk.dll]
        [--src-a TREE] [--src-b TREE] [--env-a K=V ...] [--env-b K=V ...] [--runs N] [--census] [--cxx C] [--headers H]
        [-- <bench options>]

Each side's bench is built from the source tree its renderer was (--src-a, --src-b; default this checkout): a renderer
takes a host of its own interface only, MKWVK_API_VERSION, the hash of gpu/vk/vk_api.h and the headers it includes.

Each run is its own process from an empty folder; A and B alternate. It prints each run's JSON line, then the medians:
the scene's and the empty frame's replay time, and the replay's time per draw or dispatch: of the fastest frames
(us_each_min, the steadier) and of the medians (us_each). With --census it also says how many of the scene's draws and
dispatches reached Vulkan, and (A/B) whether the two record the same Vulkan commands (by kind: count and hash) and the
same picture. Bench options: --scene draws|dispatches|mixed, --draws N, --dispatches N, --programs N, --textures N,
--ubos N, --change-every N, --arrays, --geom-mb N, --frames N, --warmup N. The bench's environment is this one's without
its RX_, HOS_, LONGSHOT_ and GAME_ variables: a switch comes from --env-a and --env-b alone; switches.def's SETTING and
GONE rows are refused.
"""
import argparse
import hashlib
import importlib.util
import json
import os
import re
import shlex
import shutil
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BENCH = ROOT / "gpu" / "vk" / "tests" / "replay" / "replay_bench.cpp"
_spec = importlib.util.spec_from_file_location("ls_suite", ROOT / "tests" / "test.py")
suite = importlib.util.module_from_spec(_spec)   # (tests/test.py: the headers and compilers it finds)
_spec.loader.exec_module(suite)

VK = ROOT / "gpu" / "vk"
WINDOWS = sys.platform == "win32"


def lists_inc(root=ROOT):
    """vk_loader.h's VKX_DEVICE, VKX_DEVICE2 and VKX_DEVICE3: the device functions the renderer loads"""
    text = (root / "gpu" / "vk" / "vk_loader.h").read_text(encoding="utf-8")
    start = text.index("#define VKX_DEVICE(X)")
    return text[start:text.index("\nnamespace vkx {", start)] + "\n"


def api_headers(root):
    """gpu/vk/vk_api.h and every header of the tree it reaches by #include "...", each beside the file that names it:
    paths from root with /, sorted (builder/crates/build-compile/src/generated/version.rs, api_headers)"""
    seen, todo = set(), ["gpu/vk/vk_api.h"]
    while todo:
        rel = todo.pop()
        if rel in seen:
            continue
        seen.add(rel)
        folder = rel.rsplit("/", 1)[0] if "/" in rel else ""
        for line in (Path(root) / rel).read_bytes().decode("utf-8", "replace").splitlines():
            m = re.match(r'\s*#include "([^"]*)"', line)
            if not m:
                continue
            parts = folder.split("/") if folder else []
            for part in m.group(1).split("/"):
                if part == "..":
                    if parts:
                        parts.pop()
                elif part not in (".", ""):
                    parts.append(part)
            if (Path(root) / "/".join(parts)).is_file():
                todo.append("/".join(parts))
    return sorted(seen)


def api_define(root):
    """MKWVK_API_VERSION for the tree at root, as the builder gives it to the game and the renderer
    (builder/crates/build-compile/src/generated/version.rs, api_define): the first 32 bits of the SHA-256 of
    api_headers' paths and texts, line ends aside, 0 made 1. A bench pairs only with a renderer of the same headers.
    None for a tree from before the hash, whose vk_api.h writes its version as a number and has no #ifndef for the
    builder's define (this tree's has one, round its 0u fallback): its bench takes that number"""
    api = (Path(root) / "gpu" / "vk" / "vk_api.h").read_text(encoding="utf-8", errors="replace")
    if not re.search(r"(?m)^#ifndef MKWVK_API_VERSION\b", api):
        return None
    h = hashlib.sha256()
    for rel in api_headers(root):
        h.update(rel.encode() + b"\0" + (Path(root) / rel).read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return "-DMKWVK_API_VERSION=0x%08xu" % max(1, int.from_bytes(h.digest()[:4], "big"))


def build(cc, cxx, headers, out, source=None, root=ROOT):
    """The bench of the tree at root (this checkout by default), built into out; its path. host/nvn_layout.c with cc
    (default: cxx as C)"""
    root = Path(root)
    out.mkdir(parents=True, exist_ok=True)
    (out / "cut").mkdir(exist_ok=True)
    (out / "cut" / "vkx_lists.inc").write_text(lists_inc(root), encoding="utf-8")
    src = out / "replay_bench.cpp"
    bench = root / BENCH.relative_to(ROOT)
    src.write_text(source if source is not None else bench.read_text(encoding="utf-8"),
                   encoding="utf-8")
    layout = out / "nvn_layout.o"
    exe = out / ("replay_bench.exe" if WINDOWS else "replay_bench")
    api = api_define(root)   # (None: an older tree writes its version in vk_api.h)
    steps = [
        (shlex.split(cc) if cc else [cxx, "-x", "c"]) + ["-O2", "-c", str(root / "host" / "nvn_layout.c"), "-o",
                                                            str(layout)],
        [cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
         "-Wno-unused-parameter"] + ([api] if api else []) + [
            "-I" + str(out), "-I" + str(root / "gpu" / "vk"), "-I" + str(headers), str(src), str(layout),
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


def recorded(res):
    """(census runs) the Vulkan draws and dispatches of a scene frame against the scene's: a line, and whether all were
    recorded (the census counts the measured frames, scene and empty alternated; an empty frame draws nothing)"""
    c, frames = res.get("census", {}), res["frames"]
    draws = sum(n for k, (n, _) in c.items() if k.startswith("vkCmdDraw")) / frames
    disp = sum(n for k, (n, _) in c.items() if k.startswith("vkCmdDispatch")) / frames
    ok = draws == res["draws"] and disp == res["dispatches"]   # (more: the renderer's own, a write-back's dispatch)
    return "%s%g of %d draws and %g of %d dispatches a frame reached Vulkan" % (
        "" if ok else "WARNING: ", draws, res["draws"], disp, res["dispatches"]), ok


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
    ap.add_argument("--cxx", help="the C++ compiler (default: $CXX, else clang++ or g++)")
    ap.add_argument("--cc", help="the C compiler, for host/nvn_layout.c (default: $CC, else clang or gcc)")
    ap.add_argument("--headers", help="Vulkan-Headers' include folder")
    ap.add_argument("--dll", help="the renderer to measure (A)")
    ap.add_argument("--dll-b", help="a second renderer (B); default: A again, with --env-b")
    ap.add_argument("--src-a", default=str(ROOT), metavar="TREE",
                    help="the source tree A's renderer was built from: its bench is built from it (default: this checkout)")
    ap.add_argument("--src-b", metavar="TREE", help="B's source tree (default: --src-a); a renderer of other interface "
                    "headers (gpu/vk/vk_api.h and what it includes) refuses a bench of A's")
    ap.add_argument("--env-a", action="append", default=[], metavar="K=V")
    ap.add_argument("--env-b", action="append", default=[], metavar="K=V")
    ap.add_argument("--runs", type=int, default=5, help="processes per side, alternated (default 5)")
    ap.add_argument("--census", action="store_true", help="also compare the Vulkan commands recorded and the picture")
    ap.add_argument("--keep-logs", metavar="DIR", help="keep each run's renderer log there (A-1.log, census-B.log, ...)")
    a, rest = ap.parse_known_args()
    bench_args = [x for x in rest if x != "--"]
    a.cxx = a.cxx or os.environ.get("CXX") or suite.which("clang++", "g++")
    a.cc = a.cc or os.environ.get("CC") or suite.which("clang", "gcc")
    a.headers = a.headers or suite.tools()["LS_VULKAN_HEADERS"]
    if not a.headers or not a.cxx:
        sys.exit("--headers <Vulkan-Headers/include> and --cxx <C++ compiler>: found %s and %s" % (a.headers, a.cxx))
    if not a.dll:
        sys.exit("--dll <longshot_vk.dll>: the renderer to measure (the bench's self-test is mise run test -- -R replay_bench)")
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
        exes = {}   # (one bench for each source tree: the renderer takes a host of its own interface only)
        for src in {a.src_a, a.src_b or a.src_a}:
            exes[src] = build(a.cc, a.cxx, a.headers, Path(t) / ("bench-%d" % len(exes)), root=src)
        sides = {"A": (a.dll, a.env_a, exes[a.src_a])}
        if ab:
            sides["B"] = (a.dll_b or a.dll, a.env_b, exes[a.src_b or a.src_a])
        results = {s: [] for s in sides}
        for i in range(a.runs):
            for side, (dll, env, exe) in sides.items():
                res = run_bench(exe, dll, env, bench_args, keep_log=logs and logs / ("%s-%d.log" % (side, i + 1)))
                results[side].append(res)
                print(side, json.dumps(res))
                if res.get("validation_errors"):
                    print("%s: %d validation errors in the renderer's log" % (side, res["validation_errors"]))
        if a.census and ab:   # (one census run each: the timing runs above leave the census off)
            ca = run_bench(sides["A"][2], sides["A"][0], sides["A"][1], bench_args + ["--census", "--frames", "4"],
                           keep_log=logs and logs / "census-A.log")
            cb = run_bench(sides["B"][2], sides["B"][0], sides["B"][1], bench_args + ["--census", "--frames", "4"],
                           keep_log=logs and logs / "census-B.log")
            print("census A:", recorded(ca)[0])
            print("census B:", recorded(cb)[0])
            diffs = compare(ca, cb)
            print("census: A and B record the same commands and picture" if not diffs else
                  "census: A and B differ:\n  " + "\n  ".join(diffs))
        elif a.census:
            c = run_bench(sides["A"][2], a.dll, a.env_a, bench_args + ["--census", "--frames", "4"],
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

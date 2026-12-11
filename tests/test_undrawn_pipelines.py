# SPDX-License-Identifier: GPL-3.0-or-later
"""The pipelines made ahead of their first draw that no draw takes are let go after a while (gpu/vk/vk_draw.cpp kept_ready,
pipelines_undrawn_tick_at), and the key of each is left deferred, so a draw that comes for it later makes it again.

A start builds every noted pipeline before the title (RX_VK_LOAD=start), and a load at a create call builds every noted
state of the program it read: about three in four are never drawn in a session (RTX 5080, ~60 KB of the driver's memory
each), and nothing let them go. Checked here without a GPU or game, on pipeline_keep_ready, pipeline_defer and the
release cut out of vk_draw.cpp, with a clock the check moves:
- nothing goes before a period has passed since the first recording, nor at the first pass (it only notes what waits);
- at the next pass, every pipeline that waited through a whole period with the same handle is destroyed, its key left
  deferred (VK_NULL_HANDLE) and noted as let go; one a draw took, one kept since the last pass, and one replaced by a new
  handle are not destroyed then; the one kept since goes at the pass after;
- each is destroyed once, and the queue of those let go empties over the recordings;
- once nothing waits and no pipeline was kept since the last scan, a pass scans nothing (after a start that kept only the
  drawn ones, ~38000 deferred keys: 3.9-4.1 ms of the recording thread each period on a 16 GB laptop), and scans again
  once one is kept;
- RX_VK_UNDRAWN_RELEASE_S=0 keeps them for the session, and a --prepare-shaders run (LONGSHOT_PREPARE_ONLY) lets none go;
- a key whose pipeline a start made and destroyed at once (pipeline_let_go, a start that keeps only the drawn ones) is
  deferred and counted as let go, as one the pass let go; one that waits made keeps its pipeline;
- a session that loads programs at their create calls (RX_VK_LOAD=create) lets none go: its late draws would build at
  area arrivals for ~0.5 GB, so only a start that loaded every listed program before the title does.
The draw's side (a key let go made again from the caches, not counted as a load the caches lacked) is in
tests/test_saveload_warm_cache.py.

python -I -B tests/test_undrawn_pipelines.py [--cxx clang++]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import between   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "compat/longshot_env.h"

#define VK_NULL_HANDLE nullptr
using VkPipeline = void*;
using VkDevice = void*;
struct { VkDevice device = nullptr; } dev;
static std::vector<VkPipeline> destroyed;
inline void vkDestroyPipeline(VkDevice, VkPipeline pl, const void*) { destroyed.push_back(pl); }
inline void logf(const char*, ...) {}

std::mutex kept_ready_mu;
std::unordered_map<uint64_t, VkPipeline> kept_ready;
std::atomic<size_t> kept_ready_n{0};
uint64_t kept_ready_made = 0;
std::unordered_set<uint64_t> kept_released;
std::atomic<int64_t> kept_rebuilt{0}, kept_rebuilt_cold{0};
static bool stub_load_at_create = false;
bool programs_load_at_create() { return stub_load_at_create; }

#include "cut.inc"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static VkPipeline handle(uintptr_t n) { return reinterpret_cast<VkPipeline>(n); }
static bool gone(VkPipeline pl) { return std::count(destroyed.begin(), destroyed.end(), pl) == 1; }
static bool deferred(uint64_t key) {
    std::lock_guard lk(kept_ready_mu);
    const auto it = kept_ready.find(key);
    return it != kept_ready.end() && !it->second && kept_released.count(key);
}
static void take(uint64_t key) {   // (a draw's take, as graphics_pipeline's: the entry out under the lock)
    std::lock_guard lk(kept_ready_mu);
    kept_ready.erase(key);
    kept_ready_n.store(kept_ready.size(), std::memory_order_release);
}

int main(int argc, char** argv) {
    const bool keeps = argc > 1;   // (run with a switch that keeps them, or in create mode: nothing may go)
    stub_load_at_create = keeps && std::string(argv[1]) == "create";
    using namespace std::chrono;
    const auto t0 = steady_clock::time_point{} + hours(1);
    const auto at = [&](int s) {   // (a few recordings at that second: the queue empties)
        for (int i = 0; i < 64; i++) pipelines_undrawn_tick_at(t0 + seconds(s));
    };
    CHECK(pipeline_keep_ready(1, handle(0x10)));
    CHECK(pipeline_keep_ready(2, handle(0x20)));
    CHECK(pipeline_keep_ready(3, handle(0x30)));
    CHECK(pipeline_keep_ready(5, handle(0x50)));
    pipeline_defer(6);
    pipeline_let_go(7);   // (made and destroyed at once by a start that keeps only the drawn ones: deferred and let go)
    CHECK(deferred(7));
    CHECK(pipeline_keep_ready(8, handle(0x80)));
    pipeline_let_go(8);   // (one that waits made keeps its pipeline)
    take(8);
    CHECK(!kept_released.count(8));
    for (uint64_t k = 100; k < 400; k++) CHECK(pipeline_keep_ready(k, handle(0x1000 + k * 16)));
    at(0);       // (the first recording: the clock starts)
    take(1);     // (drawn)
    at(59);
    CHECK(destroyed.empty());
    at(60);      // (the first pass: what waits is noted, nothing goes)
    CHECK(destroyed.empty());
    pipeline_keep_ready(4, handle(0x40));   // (kept since the first pass)
    {   // (one replaced by a new handle since: a load made it again)
        std::lock_guard lk(kept_ready_mu);
        kept_ready[5] = handle(0x51);
    }
    at(119);
    CHECK(destroyed.empty());
    at(120);
    if (keeps) {
        at(180);
        at(240);
        CHECK(destroyed.empty());
        CHECK(!deferred(2) && !deferred(3));
    } else {
        CHECK(gone(handle(0x20)) && gone(handle(0x30)));
        CHECK(deferred(2) && deferred(3));
        for (uint64_t k = 100; k < 400; k++) CHECK(gone(handle(0x1000 + k * 16)) && deferred(k));
        CHECK(!gone(handle(0x10)) && !gone(handle(0x40)) && !gone(handle(0x50)) && !gone(handle(0x51)));
        CHECK(!deferred(4) && !deferred(5) && !kept_released.count(6) && deferred(7));
        CHECK(destroyed.size() == 302);
        at(180);   // (the one kept since the first pass, and the replaced one, have now waited a whole period)
        CHECK(gone(handle(0x40)) && deferred(4) && gone(handle(0x51)) && deferred(5));
        CHECK(destroyed.size() == 304);
        const int64_t scans = undrawn.scans;
        at(240);
        CHECK(destroyed.size() == 304);   // (each destroyed once)
        at(300);   // (nothing waits, nothing kept since: every entry a deferred key, and no pass scans them again)
        CHECK(undrawn.scans == scans);
        CHECK(pipeline_keep_ready(2, handle(0x21)));   // (a deferred key takes a new pipeline, as a load's)
        at(360);   // (one kept since: scanned again, noted as waiting, let go at the pass after)
        CHECK(undrawn.scans == scans + 1 && !gone(handle(0x21)));
        at(420);
        CHECK(gone(handle(0x21)) && deferred(2) && destroyed.size() == 305);
    }
    if (fails) {
        std::fprintf(stderr, "FAIL: %d checks failed\n", fails);
        return 1;
    }
    std::printf("PASS: %s\n", keeps ? "kept for the session" : "the undrawn pipelines let go after two passes, their keys deferred");
    return 0;
}
"""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default=os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++") or "g++")
    p.add_argument("--source-dir", type=Path, default=ROOT, help="repo root to cut gpu/vk/vk_draw.cpp from")
    args = p.parse_args()

    draw = (args.source_dir / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    cut = between(draw, "void pipeline_defer(uint64_t key) {", "std::string load_fallback_path() {")
    if "void pipelines_undrawn_tick_at(" not in cut:
        print("FAIL: vk_draw.cpp lets go of no pipeline kept ready (no pipelines_undrawn_tick_at beside pipeline_keep_ready): "
              "the ones no draw takes stay for the session")
        return 1
    if "void pipeline_let_go(" not in cut:
        print("FAIL: vk_draw.cpp has no pipeline_let_go: a key a start destroys at once is not counted as let go, and its "
              "first draw counts as a load the caches lacked")
        return 1

    with tempfile.TemporaryDirectory(prefix="undrawn-pipelines-") as tmp:
        tmp = Path(tmp)
        (tmp / "cut.inc").write_text(cut + "\n", encoding="utf-8")
        cpp = tmp / "fixture.cpp"
        exe = tmp / ("fixture.exe" if os.name == "nt" else "fixture")
        cpp.write_text(FIXTURE, encoding="utf-8")
        cmd = [args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-pthread",
               "-I", str(tmp), "-I", str(args.source_dir / "gpu/vk"), str(cpp), "-o", str(exe)]
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        if res.returncode != 0:
            sys.stderr.write(res.stdout + res.stderr)
            return 1
        base = {k: v for k, v in os.environ.items() if k not in ("RX_VK_UNDRAWN_RELEASE_S", "LONGSHOT_PREPARE_ONLY")}
        if os.name == "nt":
            cxx_dir = str(Path(args.cxx).resolve().parent)
            if Path(cxx_dir).is_dir():
                base["PATH"] = cxx_dir + os.pathsep + base.get("PATH", "")
        for extra, argv in (({}, []), ({"RX_VK_UNDRAWN_RELEASE_S": "0"}, ["keeps"]), ({"LONGSHOT_PREPARE_ONLY": "1"}, ["keeps"]),
                            ({}, ["create"])):
            run = subprocess.run([str(exe)] + argv, capture_output=True, text=True, timeout=60, env={**base, **extra})
            sys.stdout.write(run.stdout)
            if run.returncode != 0:
                sys.stderr.write(run.stderr)
                print("FAIL: with", extra or "the defaults", *argv)
                return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

"""The start's check of the driver's shader cache (notes_lost_by_driver, gpu/vk/vk_draw.cpp) asks the cache the load at create
calls is made from: ours (pcache), with the driver's own behind it. It asked an empty scratch cache, which tells what the
driver's own disk cache holds, and that is the whole answer only on NVIDIA, where our cache refers to the driver's. On AMD's
Windows driver and Intel's, our pipeline cache holds the built pipelines itself: an RX 580 (AMD 25.8.1 and 26.11.2) read
"0 of 60 ... it lost them" at every start, a run after a clean close included, and each start then ran the warm pass again
for 70-90 s, which found every noted pipeline in our cache and compiled none ("the pipeline cache not written: nothing new
since it was read"). The same on a Radeon 780M, an RX 7600 and an Arc B580 in the forge's issues.

notes_lost_by_driver is cut from the source and run with stand-ins for the notes and the driver, build_graphics's choice of
cache cut from the source too:
- our cache holds the pipelines, the driver's own cache not (AMD's Windows driver): not lost;
- neither holds them (NVIDIA with its cache emptied, our cache referring to it): lost, as before;
- the driver's own cache holds them: not lost, as before;
- every ask is one that compiles nothing (the cold flag given), and the thread's asking is put back after.
No game or GPU required.

python -I -B tests/test_cold_check_asks_our_cache.py [--cxx g++]   (default: $CXX, else g++, else clang++)
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import block, between  # noqa: E402

DRIVER = r'''#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
static int fails;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

// (Vulkan's names, as far as the check reads them)
typedef struct VkDevice_T* VkDevice;
typedef struct VkPipelineCache_T* VkPipelineCache;
typedef struct VkPipeline_T* VkPipeline;
#define VK_NULL_HANDLE nullptr
enum VkResult { VK_SUCCESS = 0 };
enum VkStructureType { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO = 16 };
enum VkPrimitiveTopology { VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST = 3 };
struct VkPipelineCacheCreateInfo { VkStructureType sType; const void* pNext = nullptr; unsigned flags = 0; size_t initialDataSize = 0; const void* pInitialData = nullptr; };

namespace stub {
// (the PC: whether the driver's own disk cache holds the noted pipelines, and whether ours (pcache, read from its file)
// answers them itself, as AMD's and Intel's do; on NVIDIA ours refers to the driver's, so it answers nothing alone)
static bool driver_has, ours_answers;
static VkPipelineCache const ours = reinterpret_cast<VkPipelineCache>(0x9c);
static VkPipelineCache pcache = ours;
static int scratch_made, scratch_let_go, made, let_go, asked_compiling;
static std::vector<VkPipelineCache> asked_with;
static std::string logged;

struct { struct { bool pipelineCreationCacheControl = true; } vk13; VkDevice device = nullptr; } dev;
thread_local bool driver_cache_only = false;
thread_local VkPipelineCache driver_ask_cache = VK_NULL_HANDLE;

static VkResult vkCreatePipelineCache(VkDevice, const VkPipelineCacheCreateInfo*, const void*, VkPipelineCache* c) {
    scratch_made++;
    *c = reinterpret_cast<VkPipelineCache>(0x5c + scratch_made);
    return VK_SUCCESS;
}
static void vkDestroyPipelineCache(VkDevice, VkPipelineCache c, const void*) { scratch_let_go += c != VK_NULL_HANDLE; }
static void vkDestroyPipeline(VkDevice, VkPipeline, const void*) { let_go++; }
static void logf(const char* fmt, ...) {
    char buf[512];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    logged = buf;
}

struct NoteRef { uint64_t at; };
struct NvnState {};
struct Targets {};
struct PipeNote { uint64_t prog = 0; uint32_t variant = 0; NvnState s; uint32_t topo = 3; };
struct Program { uint32_t variant = 7; };
struct BorrowTplGuard { explicit BorrowTplGuard(Program&) {} ~BorrowTplGuard() {} };
static std::vector<NoteRef> start_note_refs(bool) { return std::vector<NoteRef>(300, NoteRef{0}); }
static std::string pipe_notes_path() { return __FILE__; }   // (a file that is there: the notes' file is opened and closed)
static bool pipe_note_at(FILE*, uint64_t, PipeNote* n) { n->prog = 1, n->variant = 7; return true; }
template <class F> static void program_cache_borrow(uint64_t, F fn) { Program p; fn(p); }
static void ensure_layout(Program&) {}
static Targets note_targets(const PipeNote&) { return {}; }
static VkPrimitiveTopology pipeline_topology(Program&, VkPrimitiveTopology t) { return t; }

// (build_graphics: its choice of cache, cut from the source, for a whole pipeline (part -1) built in no other way; asked with
// the cold flag (FAIL_ON_PIPELINE_COMPILE_REQUIRED) the driver answers from its own disk cache, or from the cache it is
// handed when that one holds the pipeline itself)
static VkPipeline build_graphics(Program&, const NvnState&, Targets, VkPrimitiveTopology, int part, bool* cold) {
    const bool quick_build = false, lib_cached = false;
    /* CACHE */;
    asked_with.push_back(cache);
    if (!cold) asked_compiling++;
    if (driver_has || (cache && cache == pcache && ours_answers)) return made++, reinterpret_cast<VkPipeline>(0x1000 + made);
    if (cold) *cold = true;
    return VK_NULL_HANDLE;
}

/* CHECK */
}  // namespace stub
using namespace stub;

static bool ask(bool driver, bool ours_holds) {
    driver_has = driver, ours_answers = ours_holds;
    asked_with.clear(), logged.clear();
    scratch_made = scratch_let_go = made = let_go = asked_compiling = 0;
    const bool lost = notes_lost_by_driver();
    CHECK(!asked_with.empty());
    CHECK(asked_compiling == 0);                                       // (the cold flag on every ask: nothing compiled)
    CHECK(!driver_cache_only && driver_ask_cache == VK_NULL_HANDLE);   // (the thread's asking put back)
    CHECK(scratch_made == scratch_let_go);                             // (any cache it made, let go)
    CHECK(made == let_go);                                             // (every pipeline it got, let go)
    CHECK(logged.find("noted pipelines asked") != std::string::npos);
    return lost;
}

int main() {
    // (AMD's Windows driver: its own cache answers none of them, ours holds every one: nothing lost, nothing built again.
    // On main the sample was asked of an empty scratch cache: "0 of 48 ... it lost them", and the warm pass at every start)
    CHECK(!ask(false, true));
    CHECK(logged.find("lost them") == std::string::npos);
    size_t asked_ours = 0;
    for (VkPipelineCache c : asked_with) asked_ours += c == ours;
    CHECK(asked_ours == asked_with.size());   // (each ask handed our cache)
    // (NVIDIA with its cache emptied (a driver update, or evicted): ours refers to it and answers nothing: lost, as before)
    CHECK(ask(false, false));
    CHECK(logged.find("lost them") != std::string::npos);
    // (the driver's own cache warm: not lost, as before)
    CHECK(!ask(true, false));
    CHECK(!ask(true, true));
    // (no pipeline cache of ours made at this start: the driver alone answers)
    pcache = VK_NULL_HANDLE;
    CHECK(ask(false, true));
    CHECK(!ask(true, true));
    pcache = ours;
    return fails ? 1 : 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    # (run by hand: CXX when it is set, else g++, else clang++ where only it is there; the runner passes its own)
    p.add_argument("--cxx", default=os.environ.get("CXX") or ("clang++" if shutil.which("clang++") and not shutil.which("g++")
                                                             else "g++"))
    a = p.parse_args()
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    check = block(draw, "bool notes_lost_by_driver() {")
    build = block(draw, "int part, bool* cold) {")
    cache = between(build, "const VkPipelineCache cache = quick_build ? VK_NULL_HANDLE", ";")
    code = DRIVER.replace("/* CACHE */", cache).replace("/* CHECK */", check)
    with tempfile.TemporaryDirectory(prefix="cold-check-") as tmp:
        cpp, exe = Path(tmp) / "cold.cpp", Path(tmp) / ("cold.exe" if sys.platform == "win32" else "cold")
        cpp.write_text(code, encoding="utf-8")
        r = subprocess.run([a.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                            "-Wno-unused-variable", "-Wno-unused-parameter", str(cpp), "-o", str(exe)],
                           capture_output=True, text=True)
        if r.returncode:
            raise SystemExit("FAIL: the cold check's fixture does not build:\n" + r.stdout + r.stderr)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode:
            raise SystemExit("FAIL: the start's check of the driver's shader cache:\n" + r.stdout + r.stderr)
    print("PASS: the cold check asks the cache the load at create is made from: ours, with the driver's own behind it")


if __name__ == "__main__":
    main()

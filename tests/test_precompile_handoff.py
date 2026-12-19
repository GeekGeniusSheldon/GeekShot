"""The precompile where Metal's compiler service compiles (gpu/vk/precompile_handoff.h; vk_draw.cpp precompile_run, create_watched,
compile_again; device_policy.h compiler_service: MoltenVK only).

On the Mac's start 12 every precompile worker was held by a compile of minutes while 37,600 of 42,234 items were still to hand
out, so the stall rule as it was (the game goes on only once every item has been handed out) could not apply and the title never
came. It runs:
- tests/precompile_handoff_test.cpp: workers whose create blocks, with the real header's wait, slots and share behind the game: the
  rule as it was does not hand off in that shape, the compiler service's does, every item is still built once, at most the share
  of workers take items behind the game, each straggler is named; the slow-compile watch, the slow list and the order; the giant
  compiles (start 14: 13 of them at once), at most RX_VK_GIANT_COMPILES in flight before the game and behind it, the others
  deferred while the small items go on, each named once with its count, and every one built; behind the game no giant
  starting until the game has shown its first frame (run 17: the game thread's first submit waited about four minutes for a
  driver blit program queued behind giants on Metal's compiler connections), or until the hold's time when it shows none; every
  giant and everything behind the game built below the game's QoS class (ThreadQos), the rest at the thread's own;
- (macOS) vk_draw.cpp's own compile_qos_apply on a pthread_create thread: the class it sets, and the class MoltenVK's compile
  block dispatched from that thread to the default global queue runs at (MVKSync.mm MVKMetalCompiler::compile);
- vk_draw.cpp's own create_watched and compile_again against a made-up driver that, as MoltenVK 1.4.2 does
  (MVKShaderModule.mm MVKShaderLibraryCache::addShaderLibrary), keeps a failed library in the pipeline cache it was compiled with:
  a compile that failed once (the compiler service ended under it) is made by the second try with a new cache; one that always
  fails is tried twice and said not made; an ask alone and a driver without compiler_service are as before; and a made-up
  KosmicKrisp (Mesa 269a955c kk_shader.c, vk_pipeline.c), whose failed compile is VK_ERROR_INVALID_SHADER_NV and whose cache keeps
  none: read as MoltenVK's code there alone (service_failed), so the same tries again apply, said once;
- (MtlCrash) with vk_draw.cpp's own service_reach, service_defer and service_noted around them, the made-up driver's compiler
  service out of reach (every compile failing at once, as in run N3): 8 fast failures say it is lost, then play's thread asks the
  driver nothing (kServiceOutOfReach, service_skipped), a background compile thread waits until the probe finds the service back
  and is made, a deferred build runs then, and a module that failed in the shared cache meanwhile is made by its new cache;
- device_policy.h: compiler_service on MoltenVK's and KosmicKrisp's drivers alone, RX_VK_COMPILER_SERVICE over it;
- the source's wiring: the classic worker and log line as they were, the other worker and the wait under compiler_service, the
  compiles named where they are made, the SPIR-V words noted where the program cache writes and reads them; on main's code
  (#190's guarded_*_held, #252's Intel gate and quick compute builds, the worker caches' create_cached under the gate in
  prepare_run's warm): cached_* and that warm go through create_watched inside the gate where compiles are watched
  (compiles_watched) and through main's create_cached elsewhere, and the other worker builds a compute pipeline as the
  classic one does.
No GPU or game. python -I -B tests/test_precompile_handoff.py --headers <Vulkan-Headers/include> [--cxx clang++] [--arch x86_64]
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def block(text, marker, start=0):
    """From marker to the end of the braces it opens"""
    at = text.index(marker, start)
    end = text.index("{", at) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[at:end]


RETRY = r"""
#include <vulkan/vulkan_core.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include "precompile_handoff.h"
#include "device_policy.h"

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); fails++; } } while (0)

// (stand-ins for what vk_draw.cpp has around the two functions)
static bool service = true;
static double slow = 0;
bool compiler_service_on() { return service; }
double slow_compile_s() { return slow; }
thread_local precompile_handoff::Tag compile_tag;
thread_local precompile_handoff::Retry compile_retry = precompile_handoff::Retry::Now;
thread_local bool compile_failed_later = false;
// (MtlCrash: what vk_draw.cpp has around its real service_reach, service_defer and service_noted, below)
constexpr VkResult kServiceOutOfReach = (VkResult)-78;
thread_local bool service_waits = false, service_skipped = false;
std::mutex service_deferred_mu;
std::vector<std::function<void()>> service_deferred;
int64_t service_lost_ns = 0;
static std::atomic<bool> stopped{false};
bool prepare_stopped() { return stopped.load(); }
void Sleep(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static std::atomic<bool> down{false};   // (the made-up driver's service out of reach: every compile fails at once, as in run N3)
struct { VkDriverId driver_id = VK_DRIVER_ID_MOLTENVK; } dev;   // (service_failed reads the device's driver)
static int begun = 0, ended = 0;
uint64_t compile_watch_begin() { return (uint64_t)++begun; }
void compile_watch_end(uint64_t, VkResult) { ended++; }
static std::string logged;
void logf(const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    logged += line;
    logged += "\n";
}
// (the made-up driver: a pipeline cache remembers a module whose compile failed and fails it again without compiling, as
// MoltenVK's MVKShaderLibraryCache keeps the library with its nil MTLLibrary. Modules: 1 fails its first compile only (the
// compiler service ended under it), 2 fails every compile, 3 compiles. kk: KosmicKrisp's way instead, a failed compile is
// VK_ERROR_INVALID_SHADER_NV and its cache keeps none: Mesa 269a955c kk_shader.c kk_compile_compute_pipeline, vk_pipeline.c
// vk_pipeline_compile_compute_stage, which adds to the cache only what compiled)
static bool kk = false;
struct Cache { std::set<uint64_t> failed, built; };
static int compiles = 0, crashed = 0, made_caches = 0, destroyed_caches = 0;
static Cache shared_cache;
struct Calls {
    VkResult (*make)(VkPipelineCache* out);
    void (*destroy)(VkPipelineCache cache);
};
static const Calls worker_cache_calls{
    [](VkPipelineCache* out) { *out = (VkPipelineCache)(void*)new Cache; made_caches++; return VK_SUCCESS; },
    [](VkPipelineCache c) { delete (Cache*)(void*)c; destroyed_caches++; },
};
VkResult driver_compute(VkPipelineCache c, const VkComputePipelineCreateInfo* ci, VkPipeline* pl) {
    Cache* k = (Cache*)(void*)c;
    const uint64_t m = (uint64_t)(uintptr_t)ci->stage.module;
    if (ci->flags & VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT) {
        if (k && k->built.count(m)) return *pl = (VkPipeline)(uintptr_t)(0x1000 + m), VK_SUCCESS;
        return VK_PIPELINE_COMPILE_REQUIRED;
    }
    if (k && k->failed.count(m)) return VK_ERROR_INITIALIZATION_FAILED;   // (no compile: its failed library is found)
    if (down) {   // (MtlCrash: out of reach, its failed library kept in the cache as any other, MoltenVK's way)
        compiles++;
        if (k) k->failed.insert(m);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    compiles++;
    const bool fail = m == 2 || (m == 1 && crashed++ == 0);
    if (fail && kk) return VK_ERROR_INVALID_SHADER_NV;
    if (fail) {
        if (k) k->failed.insert(m);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (k) k->built.insert(m);
    *pl = (VkPipeline)(uintptr_t)(0x1000 + m);
    return VK_SUCCESS;
}
template <class CI>
VkResult create_cached(VkResult (*create)(VkPipelineCache, const CI*, VkPipeline*), const CI* ci, VkPipeline* pl) {
    return create((VkPipelineCache)(void*)&shared_cache, ci, pl);   // (a worker's own cache, as create_cached gives it)
}

@@SOURCE@@

static VkResult make(uint64_t module, VkPipelineCreateFlags flags, VkPipeline* pl) {
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage.module = (VkShaderModule)(uintptr_t)module;
    ci.flags = flags;
    *pl = VK_NULL_HANDLE;
    return create_watched(driver_compute, &ci, pl);
}

int main() {
    precompile_handoff::Tag t;
    t.key = 0xfeedfacecafebeefull, t.variant = 7, t.kind = "compute", t.stage = "compute", t.words = 4242;
    compile_tag = t;
    VkPipeline pl;
    // (the service ended under the first compile: the same cache would fail it again unseen; a new one makes it)
    VkResult r = make(1, 0, &pl);
    CHECK(r == VK_SUCCESS && pl, "service ended once: %d, not made by the second try", (int)r);
    CHECK(compiles == 2, "service ended once: %d compiles, expected 2", compiles);
    CHECK(made_caches == 1 && destroyed_caches == 1, "service ended once: %d caches made, %d destroyed", made_caches, destroyed_caches);
    CHECK(logged.find("feedfacecafebeef") != std::string::npos && logged.find("4242 SPIR-V words") != std::string::npos &&
          logged.find(": made (0)") != std::string::npos, "service ended once: the line does not name it as made: %s", logged.c_str());
    {   // (the model: the cache it first failed in fails it again without a compile, as MoltenVK's does)
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.module = (VkShaderModule)(uintptr_t)1;
        VkPipeline again = VK_NULL_HANDLE;
        CHECK(create_cached(driver_compute, &ci, &again) == VK_ERROR_INITIALIZATION_FAILED && compiles == 2,
              "the made-up driver does not keep a failed library in its cache (%d compiles)", compiles);
    }
    // (one that always fails: tried twice, and said not made)
    logged.clear();
    r = make(2, 0, &pl);
    CHECK(r == VK_ERROR_INITIALIZATION_FAILED && !pl, "always failing: %d", (int)r);
    CHECK(compiles == 4, "always failing: %d compiles in all, expected 4", compiles);
    CHECK(logged.find("not made") != std::string::npos, "always failing: not said not made: %s", logged.c_str());
    // (an ask alone compiles nothing: never tried again)
    logged.clear();
    r = make(2, VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT, &pl);
    CHECK(r == VK_PIPELINE_COMPILE_REQUIRED && compiles == 4 && logged.empty() && made_caches == 2,
          "an ask: %d, %d compiles, %d caches made, line: %s", (int)r, compiles, made_caches, logged.c_str());
    // (a driver without compiler_service: as create_cached alone)
    service = false, crashed = 0;
    shared_cache = Cache{};
    r = make(1, 0, &pl);
    CHECK(r == VK_ERROR_INITIALIZATION_FAILED && compiles == 5 && made_caches == 2 && logged.empty(),
          "without compiler_service: %d, %d compiles, %d caches made", (int)r, compiles, made_caches);
    // (the watch: a compile named when the slow time is on, an ask never)
    service = true, slow = 10;
    make(3, 0, &pl);
    make(3, VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT, &pl);
    CHECK(begun == 1 && ended == 1, "watch: %d begun, %d ended, expected 1 and 1", begun, ended);
    // (a giant's compile in the precompile: its failure only said (Later), not tried at once among the other giants; then its try
    // alone (Fresh): a new pipeline cache from the start, made, and the line says alone)
    logged.clear(), crashed = 0, shared_cache = Cache{};
    const int compiles_before = compiles, caches_before = made_caches;
    compile_retry = precompile_handoff::Retry::Later, compile_failed_later = false;
    r = make(1, 0, &pl);
    CHECK(r == VK_ERROR_INITIALIZATION_FAILED && compile_failed_later && compiles == compiles_before + 1 &&
              made_caches == caches_before && logged.empty(),
          "later: %d, said %d, %d compiles, %d caches made, line: %s", (int)r, (int)compile_failed_later, compiles - compiles_before,
          made_caches - caches_before, logged.c_str());
    compile_retry = precompile_handoff::Retry::Fresh;
    r = make(1, 0, &pl);
    CHECK(r == VK_SUCCESS && pl && compiles == compiles_before + 2 && made_caches == caches_before + 1 &&
              logged.find("once more, alone (no other giant compile in flight), with a new pipeline cache: made (0)") != std::string::npos,
          "alone: %d, %d compiles, %d caches made, line: %s", (int)r, compiles - compiles_before, made_caches - caches_before,
          logged.c_str());
    compile_retry = precompile_handoff::Retry::Now;
    // (KosmicKrisp: its failure read as MoltenVK's, said once; the same tries again: one that failed once made by the second
    // compile, one that always fails tried twice and said not made with KosmicKrisp's own code, a giant's failure left for its
    // try alone)
    dev.driver_id = VK_DRIVER_ID_MESA_KOSMICKRISP, kk = true, crashed = 0, shared_cache = Cache{}, logged.clear();
    int at = compiles;
    r = make(1, 0, &pl);
    CHECK(r == VK_SUCCESS && pl && compiles == at + 2, "KosmicKrisp, failed once: %d, %d compiles, expected 2", (int)r, compiles - at);
    CHECK(logged.find("KosmicKrisp: a pipeline compile failed (VK_ERROR_INVALID_SHADER_NV") != std::string::npos &&
              logged.find("with a new pipeline cache: made (0)") != std::string::npos,
          "KosmicKrisp, failed once: the reading or the try again not said: %s", logged.c_str());
    logged.clear(), at = compiles;
    r = make(2, 0, &pl);
    CHECK(r == VK_ERROR_INITIALIZATION_FAILED && !pl && compiles == at + 2 && logged.find("not made (-1000012000)") != std::string::npos &&
              logged.find("read as") == std::string::npos,
          "KosmicKrisp, always failing: %d, %d compiles, line: %s", (int)r, compiles - at, logged.c_str());
    compile_retry = precompile_handoff::Retry::Later, compile_failed_later = false, crashed = 0, logged.clear(), at = compiles;
    r = make(1, 0, &pl);
    CHECK(r == VK_ERROR_INITIALIZATION_FAILED && compile_failed_later && compiles == at + 1 && logged.empty(),
          "KosmicKrisp, a giant's failure: %d, said %d, %d compiles, line: %s", (int)r, (int)compile_failed_later, compiles - at,
          logged.c_str());
    compile_retry = precompile_handoff::Retry::Now;
    // (on MoltenVK's driver the same code is not read as a failed compile: returned as it is, not tried again)
    dev.driver_id = VK_DRIVER_ID_MOLTENVK, crashed = 0, at = compiles;
    r = make(1, 0, &pl);
    CHECK(r == VK_ERROR_INVALID_SHADER_NV && !pl && compiles == at + 1, "MoltenVK, VK_ERROR_INVALID_SHADER_NV: %d, %d compiles",
          (int)r, compiles - at);
    // (nor without compiler_service on KosmicKrisp: RX_VK_COMPILER_SERVICE=0 leaves it as it is)
    dev.driver_id = VK_DRIVER_ID_MESA_KOSMICKRISP, service = false, crashed = 0, at = compiles;
    r = make(1, 0, &pl);
    CHECK(r == VK_ERROR_INVALID_SHADER_NV && compiles == at + 1, "KosmicKrisp without compiler_service: %d, %d compiles", (int)r,
          compiles - at);
    service = true, kk = false, dev.driver_id = VK_DRIVER_ID_MOLTENVK;
    {   // (MtlCrash: the service out of reach, run N3: every compile fails at once. Play's thread first: each failure tried once
        // more with a new cache (compile_again) until 8 fast failures in a row say it is lost, then nothing more asked of the driver
        // (kServiceOutOfReach), the caller told (service_skipped); a background compile thread waits, the probe after 1 s finds the
        // service back and its compile is made; what was deferred runs then; a module that failed during the outage in the shared
        // cache is made after it (its failed library found at once, the new cache compiles it); play's thread asks again)
        shared_cache = Cache{}, crashed = 0;
        r = make(3, 0, &pl);   // (made: the run of fast failures the checks above left starts again)
        CHECK(r == VK_SUCCESS && !service_reach().lost(), "before the outage: %d", (int)r);
        down = true, logged.clear(), shared_cache = Cache{};
        compile_retry = precompile_handoff::Retry::Now;
        int deferred_ran = 0;
        const int at0 = compiles;
        for (uint64_t m = 10; m < 14; m++) r = make(m, 0, &pl);
        CHECK(r == VK_ERROR_INITIALIZATION_FAILED && !pl && compiles == at0 + 8 && service_skipped && service_reach().lost() &&
                  logged.find("Metal's compiler service cannot be reached: 8 compiles in a row failed") != std::string::npos,
              "out of reach: %d, %d compiles, skipped %d, lost %d, line: %s", (int)r, compiles - at0, (int)service_skipped,
              (int)service_reach().lost(), logged.c_str());
        int at = compiles;
        r = make(14, 0, &pl);
        CHECK(r == kServiceOutOfReach && !pl && compiles == at && service_skipped, "play's thread asked the driver while out of reach: "
              "%d, %d compiles", (int)r, compiles - at);
        service_defer([&] { deferred_ran++; });
        CHECK(deferred_ran == 0, "a deferred build ran while out of reach");
        std::atomic<bool> bg_done{false};
        VkResult bg_r = VK_ERROR_UNKNOWN;
        VkPipeline bg_pl = VK_NULL_HANDLE;
        std::thread bg([&] {
            service_waits = true;
            bg_r = make(15, 0, &bg_pl);
            bg_done = true;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK(!bg_done && compiles == at, "the background thread did not wait: done %d, %d compiles", (int)bg_done.load(), compiles - at);
        down = false;
        bg.join();
        CHECK(bg_r == VK_SUCCESS && bg_pl && !service_reach().lost() && deferred_ran == 1 &&
                  logged.find("Metal's compiler service answers again after") != std::string::npos,
              "back: %d, lost %d, deferred %d, line: %s", (int)bg_r, (int)service_reach().lost(), deferred_ran, logged.c_str());
        at = compiles;
        r = make(10, 0, &pl);
        CHECK(r == VK_SUCCESS && pl && compiles == at + 1 && !service_skipped,
              "a module failed in the shared cache during the outage: %d, %d compiles", (int)r, compiles - at);
        r = make(14, 0, &pl);
        CHECK(r == VK_SUCCESS && pl, "play's skipped compile not made after the service is back: %d", (int)r);
    }
    // (device_policy.h: MoltenVK's and KosmicKrisp's drivers alone, the switch over it)
    using namespace mkwvk;
    DeviceFacts f;
    const VkDriverId ids[] = {VK_DRIVER_ID_NVIDIA_PROPRIETARY, VK_DRIVER_ID_AMD_PROPRIETARY, VK_DRIVER_ID_MESA_RADV,
                              VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, VK_DRIVER_ID_QUALCOMM_PROPRIETARY,
                              VK_DRIVER_ID_MESA_HONEYKRISP};
    for (VkDriverId id : ids) {
        f.driver_id = id;
        CHECK(!device_policy(f).compiler_service, "compiler_service on for driver %d", (int)id);
    }
    f.driver_id = VK_DRIVER_ID_MOLTENVK;
    DevicePolicy x = device_policy(f);
    CHECK(x.compiler_service, "compiler_service off on MoltenVK");
    f.driver_id = VK_DRIVER_ID_MESA_KOSMICKRISP;
    CHECK(device_policy(f).compiler_service, "compiler_service off on KosmicKrisp");
    x = device_policy(f);
    device_policy_fixes_env(x, [](const char* n) -> const char* { return std::strcmp(n, "RX_VK_COMPILER_SERVICE") ? nullptr : "0"; });
    CHECK(!x.compiler_service, "RX_VK_COMPILER_SERVICE=0 did not turn it off on KosmicKrisp");
    f.driver_id = VK_DRIVER_ID_MOLTENVK;
    x = device_policy(f);
    device_policy_fixes_env(x, [](const char* n) -> const char* { return std::strcmp(n, "RX_VK_COMPILER_SERVICE") ? nullptr : "0"; });
    CHECK(!x.compiler_service, "RX_VK_COMPILER_SERVICE=0 did not turn it off");
    f.driver_id = VK_DRIVER_ID_NVIDIA_PROPRIETARY;
    x = device_policy(f);
    device_policy_fixes_env(x, [](const char* n) -> const char* { return std::strcmp(n, "RX_VK_COMPILER_SERVICE") ? nullptr : "1"; });
    CHECK(x.compiler_service, "RX_VK_COMPILER_SERVICE=1 did not turn it on");
    if (fails) return std::printf("compile_again: %d failures\n", fails), 1;
    std::printf("compile_again: all checks passed\n");
    return 0;
}
"""

# (macOS only) vk_draw.cpp's own compile_qos_apply on a thread pthread_create made, as the precompile's workers are: the class it
# sets, and the class a block dispatched from that thread to the default global queue runs at, which is what MoltenVK 1.4.2's
# MVKMetalCompiler::compile does to make each Metal compile request (MVKSync.mm:441)
QOS = r"""
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <cstdio>
#include <thread>
#include "precompile_handoff.h"

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); fails++; } } while (0)

@@SOURCE@@

struct Seen {
    dispatch_semaphore_t done;
    qos_class_t qos;
};
static void in_block(void* p) {
    Seen* s = (Seen*)p;
    s->qos = qos_class_self();
    dispatch_semaphore_signal(s->done);
}
static qos_class_t dispatched() {   // (MVKMetalCompiler::compile: dispatch_async to the default global queue, then wait)
    Seen s{dispatch_semaphore_create(0), QOS_CLASS_UNSPECIFIED};
    dispatch_async_f(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), &s, in_block);
    dispatch_semaphore_wait(s.done, DISPATCH_TIME_FOREVER);
    dispatch_release(s.done);
    return s.qos;
}

int main() {
    using precompile_handoff::Qos;
    std::thread([] {
        CHECK(qos_class_self() == QOS_CLASS_DEFAULT, "a worker thread begins at class %#x, not QOS_CLASS_DEFAULT", qos_class_self());
        CHECK(dispatched() == QOS_CLASS_DEFAULT, "its dispatched block ran at %#x, not default", dispatched());
        const struct { Qos q; qos_class_t want; const char* name; } cases[] = {
            {Qos::Utility, QOS_CLASS_UTILITY, "utility"}, {Qos::Background, QOS_CLASS_BACKGROUND, "background"},
            {Qos::Keep, QOS_CLASS_DEFAULT, "keep (default)"}};
        for (const auto& c : cases) {
            compile_qos_apply(c.q);
            const qos_class_t self = qos_class_self(), block = dispatched();
            CHECK(self == c.want, "compile_qos_apply(%s): the thread is at %#x, expected %#x", c.name, self, c.want);
            CHECK(block == c.want, "compile_qos_apply(%s): MoltenVK's block from it ran at %#x, expected %#x", c.name, block, c.want);
        }
        precompile_handoff::ThreadQos tq;   // (behind_worker's: a giant before the game, a small item, then behind the game)
        tq.want(precompile_handoff::qos_for(Qos::Utility, false, true), compile_qos_apply);
        CHECK(qos_class_self() == QOS_CLASS_UTILITY, "a giant's run before the game: %#x", qos_class_self());
        tq.want(precompile_handoff::qos_for(Qos::Utility, false, false), compile_qos_apply);
        CHECK(qos_class_self() == QOS_CLASS_DEFAULT, "a small item before the game: %#x", qos_class_self());
        tq.want(precompile_handoff::qos_for(Qos::Utility, true, false), compile_qos_apply);
        CHECK(qos_class_self() == QOS_CLASS_UTILITY && dispatched() == QOS_CLASS_UTILITY, "behind the game: %#x", qos_class_self());
    }).join();
    if (fails) {
        std::printf("compile qos: %d failures\n", fails);
        return 1;
    }
    std::printf("compile qos: all checks passed\n");
    return 0;
}
"""


def check_source(fails):
    def part(text, marker):   # (a piece the source lacks is a failure said, not a stop: a tree from before shows each)
        try:
            return block(text, marker)
        except ValueError:
            fails.append("vk_draw.cpp has no " + marker)
            return ""
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    run = part(draw, "void precompile_run(void (*progress)(size_t done, size_t total)) {")
    classic = part(run, "const auto worker = [pre, total] {")
    for gone in ("pre->hand", "pre->behind", "pre->slots", "pre->order[", "pre->giants", "claim_below", "qos_for",
                 "hold_presents", "hold_over", "pre->hold", "giants->hold", "presents_now"):
        if gone in classic:
            fails.append("precompile_run's worker (every driver's) has compiler_service's " + gone)
    for needle in ("const auto behind_worker = [pre, total, tag_of, behind_done] {",
                   "if (pre->hand) threads.emplace_back(behind_worker);\n        else threads.emplace_back(worker);",
                   "const precompile_handoff::Rule rule = pre->hand ? precompile_handoff::Rule::Behind : precompile_handoff::Rule::Classic;",
                   "precompile_handoff::wait(",
                   'logf("vk: precompile: %zu of %zu done, nothing finished for %d s: the game starts, the rest go on behind it", done.load(),',
                   "pre->behind->start(share);", "pre->slots->mark_stragglers(", "precompile_handoff::order(", "slow_list_path()",
                   "if (pre->caches && !pre->hand) worker_caches_merge(*pre->caches, \"the precompile, its stragglers left running\");",
                   "pre->hand = compiler_service_on();",
                   # (the giant compiles: their words and the bound, from the two switches, under compiler_service alone)
                   'precompile_handoff::giant_compiles(getenv("RX_VK_GIANT_COMPILES"))',
                   'precompile_handoff::giant_words(getenv("RX_VK_GIANT_WORDS"))',
                   "pre->words = std::move(words_of);",
                   "pre->giants = std::make_unique<precompile_handoff::Giants>(gate.cap(), gate.words(), workers);",
                   # (behind the game the share's bound: never every one of the share on a giant compile)
                   "pre->behind->start(share);\n            pre->giants->phase(share);",
                   # (behind the game no giant starts until the game has shown its first frames: held before the share goes
                   # on, from the two switches; and the workers' QoS class from its switch)
                   'precompile_handoff::giant_hold_presents(getenv("RX_VK_GIANT_HOLD_PRESENTS"))',
                   'precompile_handoff::giant_hold_s(getenv("RX_VK_GIANT_HOLD_S"))',
                   'precompile_handoff::compile_qos(getenv("RX_VK_COMPILE_QOS"))',
                   "if (pre->hold_presents) {", "pre->presents_at = __atomic_load_n(&presents_now, __ATOMIC_RELAXED);",
                   "pre->giants->hold();\n            }\n            pre->behind->start(share);\n            pre->giants->phase(share);"):
        if needle not in run:
            fails.append("precompile_run lacks: " + needle)
    behind = part(run, "const auto behind_worker = [pre, total, tag_of, behind_done] {")
    for needle in ("if (!pre->behind->go_on()) return;", "pre->behind->leave()", "const size_t item = pre->order[i];",
                   "if (!p.compute_state.compare_exchange_strong(none, 1)) {",
                   "p.compute_state.store(made ? 2 : 0, std::memory_order_release);",
                   "behind = pre->abandoned;",
                   "pre->slots->begin(slot, item, steady_ns());", "pre->slots->end(slot, steady_ns(), &straggler)",
                   "fallback_compute_pipelines(p)", "const Tagged tagged(graphics_tag(*p));",
                   "quick = precompile_compute_quick(ci);", "if (quick) p.optimize_owed.store(true, std::memory_order_release);",
                   # (the giant compiles: the next run through Giants, a claim that never passes the end, the place given
                   # back when the run ends, a worker that waits for a deferred one, and one out said once)
                   "pre->giants->next(", "precompile_handoff::claim_below(pre->next, pre->runs, total, take)",
                   "[pre](size_t at) { return pre->words[pre->order[at]]; }",
                   "if (giant) pre->giants->end(), giant = false;", "if (got == precompile_handoff::Giants::Got::Wait) {",
                   "pre->next++;   // (this worker ran out",
                   # (the hold asked before each claim and ended once, by frames shown or its time; the class set per run)
                   "if (pre->giants->held()) {", "precompile_handoff::hold_over(shown, pre->hold_presents, held_s, pre->hold_s);",
                   "if (why && pre->giants->release())", "precompile_handoff::ThreadQos thread_qos;",
                   "thread_qos.want(precompile_handoff::qos_for(pre->qos, pre->behind->on(), giant && run_at >= pre->first_n),\n"
                   "                                compile_qos_apply);"):
        if needle not in behind:
            fails.append("precompile_run's behind_worker lacks: " + needle)
    graphics = part(behind, "if (behind && made) {")
    graphics = re.sub(r"/\*.*?\*/|//[^\n]*", "", graphics, flags=re.S)
    if not re.match(r"if \(behind && made\) \{\s*bool\s+let_go\s*=\s*false\s*;", graphics):
        fails.append("behind_worker must keep eligible graphics pipelines by default after the hand-off")
    undrawn = part(graphics, "if (pre->drawn_only && !pre->drawn.count(n.key)) {")
    if "pipeline_let_go(n.key);" not in undrawn or "let_go = true;" not in undrawn:
        fails.append("behind_worker does not let go of undrawn graphics pipelines in drawn-only mode")
    disposition = ("if (let_go) vkDestroyPipeline(dev.device, made, nullptr); "
                   "else pipeline_keep_ready(n.key, made);")
    if disposition not in " ".join(graphics.split()):
        fails.append("behind_worker does not keep eligible graphics pipelines ready after the hand-off")
    if "worker_caches::claim(" in behind:
        fails.append("behind_worker claims past the end (worker_caches::claim): a worker waiting for a deferred giant would count "
                     "as one that ran out")
    if "i = worker_caches::claim(pre->next, pre->runs, &n);" not in classic:
        fails.append("precompile_run's worker (every driver's) no longer claims as it did")
    if "vkDestroyPipeline(dev.device, made, nullptr);   // (the game went on" in behind:
        fails.append("behind_worker lets go of a compute pipeline made behind the game")
    # (inside Intel's gate, #252; where compiles are watched through create_watched, elsewhere main's create_cached line as it is)
    for fn, kind in (("VkResult cached_graphics(", "graphics"), ("VkResult cached_compute(", "compute")):
        body = part(draw, fn)
        watch = "if (compiles_watched()) return create_watched(guarded_%s_held, ci, pl);" % kind
        plain = "return create_cached(guarded_%s_held, ci, pl);" % kind
        if watch not in body or plain not in body or body.index(watch) > body.index(plain):
            fails.append(fn + " does not go through create_watched where compiles are watched, create_cached elsewhere")
        elif "IntelDriverGate gate(compiles_nothing(ci->flags)" not in body[:body.index(watch)]:
            fails.append(fn + " goes through create_watched outside Intel's gate")
    if "bool compiles_watched() { return compiler_service_on() || slow_compile_s() > 0; }" not in draw:
        fails.append("compiles_watched: not compiler_service or a slow time set")
    warm = part(draw, "bool prepare_run(")
    if "caches && compiles_watched() ? create_watched(guarded_compute_held, &ci, &pl)\n" \
       "                                   : caches ? create_cached(guarded_compute_held, &ci, &pl) : guarded_compute_held(pcache, &ci, &pl);" \
            not in warm:
        fails.append("prepare_run's compute warm does not go through create_watched with the worker caches where compiles are watched")
    apply = part(draw, "void compile_qos_apply(precompile_handoff::Qos q) {")
    if "#if defined(__APPLE__)\n    pthread_set_qos_class_self_np(" not in apply or "#else\n    (void)q;\n#endif" not in apply:
        fails.append("compile_qos_apply: not pthread_set_qos_class_self_np on macOS alone, nothing elsewhere")
    if "#if defined(__APPLE__)\n#include <pthread/qos.h>" not in draw:
        fails.append("vk_draw.cpp: <pthread/qos.h> not included on macOS alone")
    if draw.count("compile_qos_apply") != 3:   # (the include's note, the definition, behind_worker's call)
        fails.append("compile_qos_apply is named somewhere other than its include's note, its definition and behind_worker")
    watched = part(draw, "VkResult create_watched(")
    if "(ci->flags & VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT)" not in watched or \
            "if (r == VK_ERROR_INITIALIZATION_FAILED && service && !service_skipped && compile_retry == Retry::Now) {\n" \
            "        const int64_t t1 = precompile_handoff::clock_ns();\n        r = compile_again(create, ci, pl);" \
            not in watched:
        fails.append("create_watched: an ask is watched or tried again, or a failure is not tried again")
    # (KosmicKrisp's failure code read as MoltenVK's where the service's compiles are made, and only there)
    if "if (service) r = service_failed(r);" not in watched or "return service_failed(r);" not in part(draw, "VkResult compile_again(") \
            or draw.count("service_failed(") != 3:
        fails.append("create_watched/compile_again: KosmicKrisp's failure code not read where the service's compiles are made, or "
                     "read elsewhere too")
    # (a giant compute compile in the precompile that failed: tried once more alone, not at once among the other giants)
    behind = part(run, "const auto behind_worker = [pre, total, tag_of, behind_done] {")
    for needle in ("compile_retry = giant ? precompile_handoff::Retry::Later : precompile_handoff::Retry::Now;",
                   "else if (compile_failed_later && (made = compute_alone(ci))) pre->computes_compiled++;",
                   "const size_t ticket = pre->giants->solo_ask(run_at);", "while (!pre->giants->solo(ticket)) {",
                   "compile_retry = precompile_handoff::Retry::Fresh;", "pre->giants->solo_end();",
                   "pre->giants->solo_cancel(ticket);"):
        if needle not in behind:
            fails.append("behind_worker lacks the giant's retry alone: " + needle)
    if "Retry::" in classic or "compile_retry" in classic:
        fails.append("precompile_run's worker (every driver's) changes how a failed compile is tried again")
    if "return compiler_service_on() ? 10.0 : 0.0;" not in part(draw, "double slow_compile_s() {"):
        fails.append("slow_compile_s: not 10 s with compiler_service and none elsewhere")
    # (build_graphics itself is left as it is: test_fallback_pipeline_state compiles it cut from the source; its callers name it)
    tags = {"bool fallback_compute_pipelines(Program& p) {": "const Tagged tagged(tag);",
            "bool prepare_run(": "const Tagged tagged(compute_tag(p));",
            "void precompile_warm(": "const Tagged tagged(graphics_tag(p));"}
    if "const Tagged tagged(compute_tag(p));" not in part(draw, "void precompile_warm("):
        fails.append("precompile_warm does not name the compute pipelines it compiles")
    for fn, tag in tags.items():
        if tag not in part(draw, fn):
            fails.append(fn.split("(")[0] + " does not name what it compiles: " + tag)
    if draw.count("const Tagged tagged(compute_tag(q));") != 1 or \
            "const Tagged tagged(compute_tag(plain));   // (what a slow compile's line names)\n        " \
            "VkPipeline built = VK_NULL_HANDLE;" not in draw or "cached_compute(&ci, &built)" not in draw:
        fails.append("the dispatch's compiles are not named")
    prog = (VK / "vk_progcache.cpp").read_text(encoding="utf-8")
    if prog.count(".words = (uint32_t)std::min<size_t>(") != 3:
        fails.append("vk_progcache.cpp: a stage's SPIR-V words are not noted where its phis are (3 places)")
    policy = (VK / "device_policy.h").read_text(encoding="utf-8")
    if "p.compiler_service = f.driver_id == VK_DRIVER_ID_MOLTENVK || f.driver_id == VK_DRIVER_ID_MESA_KOSMICKRISP;" not in policy or \
            'over(Sw::compiler_service, "RX_VK_COMPILER_SERVICE", p.compiler_service);' not in policy:
        fails.append("device_policy.h: compiler_service not MoltenVK\'s and KosmicKrisp\'s alone with its switch")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--headers", type=Path, required=True)
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--arch", help="build for this architecture and run under arch(1): x86_64 runs under Rosetta")
    a = p.parse_args()
    fails = []
    check_source(fails)
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    arch = ["-arch", a.arch] if a.arch else []
    run = ["/usr/bin/arch", "-" + a.arch] if a.arch else []
    with tempfile.TemporaryDirectory(prefix="precompile-handoff-") as tmp:
        tmp = Path(tmp)
        exe = tmp / "handoff"
        built = subprocess.run([a.cxx, *arch, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-pthread", "-I" + str(VK),
                                str(ROOT / "tests/precompile_handoff_test.cpp"), "-o", str(exe)], capture_output=True, text=True)
        if built.returncode:
            fails.append("the handoff fixture did not build (gpu/vk/precompile_handoff.h):\n" + (built.stdout + built.stderr)[-3000:])
        else:
            ran = subprocess.run([*run, str(exe)], capture_output=True, text=True, timeout=120)
            print(ran.stdout.strip())
            if ran.returncode:
                fails.append("the handoff fixture failed:\n" + (ran.stdout + ran.stderr)[-3000:])
        try:
            source = block(draw, "precompile_handoff::ServiceReach& service_reach() {") + "\n" + \
                     block(draw, "void service_defer(std::function<void()> fn) {") + "\n" + \
                     block(draw, "bool service_noted(VkResult r, int64_t took_ns, bool probe) {") + "\n" + \
                     block(draw, "VkResult service_failed(") + "\ntemplate <class CI>\n" + block(draw, "VkResult compile_again(") + \
                     "\ntemplate <class CI>\n" + block(draw, "VkResult create_watched(")
        except ValueError as e:
            fails.append("vk_draw.cpp: no service_failed, compile_again or create_watched (%s)" % e)
            source = None
        if source:
            (tmp / "retry.cpp").write_text(RETRY.replace("@@SOURCE@@", source), encoding="utf-8")
            exe = tmp / "retry"
            built = subprocess.run([a.cxx, *arch, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                                    "-Wno-missing-field-initializers",
                                    "-I" + str(VK), "-I" + str(a.headers), str(tmp / "retry.cpp"), "-o", str(exe)],
                                   capture_output=True, text=True)
            if built.returncode:
                fails.append("the compile_again fixture did not build:\n" + (built.stdout + built.stderr)[-3000:])
            else:
                ran = subprocess.run([*run, str(exe)], capture_output=True, text=True, timeout=60)
                print(ran.stdout.strip())
                if ran.returncode:
                    fails.append("the compile_again fixture failed:\n" + (ran.stdout + ran.stderr)[-3000:])
        if sys.platform == "darwin":   # (the QoS classes are macOS's; elsewhere compile_qos_apply does nothing, checked above)
            try:
                source = block(draw, "void compile_qos_apply(precompile_handoff::Qos q) {")
            except ValueError:
                fails.append("vk_draw.cpp: no compile_qos_apply")
                source = None
            if source:
                (tmp / "qos.cpp").write_text(QOS.replace("@@SOURCE@@", source), encoding="utf-8")
                exe = tmp / "qos"
                built = subprocess.run([a.cxx, *arch, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-pthread", "-I" + str(VK),
                                        str(tmp / "qos.cpp"), "-o", str(exe)], capture_output=True, text=True)
                if built.returncode:
                    fails.append("the QoS fixture did not build:\n" + (built.stdout + built.stderr)[-3000:])
                else:
                    ran = subprocess.run([*run, str(exe)], capture_output=True, text=True, timeout=60)
                    print(ran.stdout.strip())
                    if ran.returncode:
                        fails.append("the QoS fixture failed:\n" + (ran.stdout + ran.stderr)[-3000:])
    if fails:
        raise SystemExit("FAIL:\n" + "\n".join(fails))
    print("PASS: the precompile goes on behind the game where Metal's compiler service compiles, every item still built; slow "
          "compiles named; a failed compile tried once more with a new cache; behind the game no giant starts before the game's "
          "first frame, and the workers build below the game's QoS class; every other driver as before")


if __name__ == "__main__":
    main()

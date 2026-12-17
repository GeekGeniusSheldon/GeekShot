"""A pipeline cache of its own for each thread that compiles (gpu/vk/worker_caches.h; vk_draw.cpp create_cached and the phases).

MoltenVK 1.4.2 holds one lock per VkPipelineCache across the SPIR-V to MSL conversion and Metal's compile, so the preparation's
workers, all compiling with the one start cache (pcache), compiled one pipeline at a time: 5 compute variants a second in the
Mac's first start (M4 Max, MoltenVK 1.4.2). The fixture here is a made-up driver with that lock: each cache holds pipeline
keys, a compile holds its cache's lock, an ask without compiling (VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT)
holds it only to look. It runs vk_draw.cpp's own create_cached, play_cache_make, worker_caches_on and worker_caches_merge
(cut from the source) and the real worker_caches.h against it, with the real Vulkan headers, and checks:
- four preparation workers compile at once, each waiting inside its compile for the other three; without a set (the caches
  off, and any tree before them: this part runs against the source's create_cached alone) they cannot, the made-up lock
  serializing them as MoltenVK's did;
- a preparation worker in a phase with caches asks pcache first without compiling, so a pipeline pcache holds is found there
  and not compiled; one it lacks is compiled with the worker's own cache, never with pcache; an ask-only caller is never compiled;
- the caches are made without VK_PIPELINE_CACHE_CREATE_EXTERNALLY_SYNCHRONIZED_BIT, one per worker, and merged into pcache with
  one vkMergePipelineCaches in slot order, whatever order the workers took their slots in; nothing else uses pcache during the
  merge (asks of it on another thread wait), and the merged pcache holds every pipeline;
- outside a phase, before play, a pipeline is made with pcache in one call, as before;
- in play, with worker caches, a compile goes into a new cache of its own that is merged into the generation's at once and then
  destroyed: compiles on two threads run at once, and a later ask of the generation finds the pipeline; without them
  (RX_VK_WORKER_CACHES=0, or a driver without pipelineCreationCacheControl) a compile goes into the generation's cache as before;
- with the worker caches off (RX_VK_WORKER_CACHES=0, and wherever #190's fetch lock is on: Intel's Windows driver), none of their
  locks is taken: a pipeline is made with pcache, and in play with the generation's cache, while pcache_mu and the generation's
  lock are held alone by another thread; with them on, a pipeline made with pcache waits for pcache_mu;
- worker_caches::runs and claim: a program variant's notes taken whole by one worker, cut at kRunMax, every item exactly once.
In the source: device_policy.h turns the caches on for MoltenVK alone (RX_VK_WORKER_CACHES either way), and prepare_run, precompile_run,
precompile_warm and precompile_at_create each make a set under worker_caches_on, enter it in their workers and merge it after the
join; precompile_run puts a program variant's notes together and hands them out in runs only with the caches on; prepare_run's
compute warm keeps Intel's gate around its compile (#252) and goes through create_cached with the caches on; and pcache_mu is
taken before the fetch lock in the save (#190's PcacheFetch).

No GPU or game. python -I -B tests/test_worker_caches.py --headers <Vulkan-Headers/include> [--cxx clang++]
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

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


def struct(text, marker):
    at = text.index(marker)
    return text[at:text.index("\n};", at) + 3]


FIXTURE = r"""
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>
#include <vulkan/vulkan_core.h>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

// ---- the made-up driver: a cache is a set of pipeline keys and a lock that a compile holds (MoltenVK's _shaderCacheLock) ----
struct FakeCache {
    std::mutex lock;
    std::set<uint64_t> keys;
    VkPipelineCacheCreateFlags flags = 0;
    std::atomic<int> in_use{0};   // (calls on it now: a merge into it must find none)
    bool destroyed = false;
};
static std::mutex driver_mu;
static std::map<VkPipelineCache, std::unique_ptr<FakeCache>> caches;
static std::vector<VkPipelineCache> made_order;
static uintptr_t next_handle = 0x1000;
static FakeCache* fake(VkPipelineCache c) {
    std::lock_guard lk(driver_mu);
    auto it = caches.find(c);
    return it == caches.end() ? nullptr : it->second.get();
}
static VkPipelineCache new_cache(VkPipelineCacheCreateFlags flags) {
    std::lock_guard lk(driver_mu);
    VkPipelineCache c = reinterpret_cast<VkPipelineCache>(next_handle += 0x10);
    caches[c] = std::make_unique<FakeCache>();
    caches[c]->flags = flags;
    made_order.push_back(c);
    return c;
}
static std::atomic<bool> refuse_cache_creation{false};
VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineCache(VkDevice, const VkPipelineCacheCreateInfo* ci, const VkAllocationCallbacks*,
                                                     VkPipelineCache* out) {
    if (refuse_cache_creation) return *out = VK_NULL_HANDLE, VK_ERROR_OUT_OF_HOST_MEMORY;
    *out = new_cache(ci->flags);
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineCache(VkDevice, VkPipelineCache c, const VkAllocationCallbacks*) {
    if (FakeCache* f = fake(c)) f->destroyed = true;
}
struct MergeCall { VkPipelineCache dst; std::vector<VkPipelineCache> src; int overlapped; };
static std::vector<MergeCall> merges;
static std::mutex merges_mu;
VKAPI_ATTR VkResult VKAPI_CALL vkMergePipelineCaches(VkDevice, VkPipelineCache dst, uint32_t n, const VkPipelineCache* src) {
    FakeCache* d = fake(dst);
    MergeCall call{dst, std::vector<VkPipelineCache>(src, src + n), d->in_use.load()};
    std::this_thread::sleep_for(std::chrono::milliseconds(20));   // (time for a careless ask to come in beside it)
    call.overlapped += d->in_use.load();
    {
        std::lock_guard lk(d->lock);
        for (uint32_t i = 0; i < n; i++) {
            FakeCache* s = fake(src[i]);
            std::lock_guard ls(s->lock);
            d->keys.insert(s->keys.begin(), s->keys.end());
        }
    }
    std::lock_guard lk(merges_mu);
    merges.push_back(call);
    return VK_SUCCESS;
}

// ---- a compile: waits inside, holding its cache's lock, until `together` compiles have come in (or 1.5 s); arrived: since reset ----
struct Call { std::thread::id thread; VkPipelineCache cache; uint64_t key; bool ask; };
static std::mutex calls_mu;
static std::vector<Call> calls;
static std::mutex gate_mu;
static std::condition_variable gate_cv;
static int arrived = 0, together = 1, met = 0, missed = 0;
static void meet() {
    std::unique_lock lk(gate_mu);
    arrived++;
    gate_cv.notify_all();
    if (gate_cv.wait_for(lk, std::chrono::milliseconds(1500), [] { return arrived >= together; })) met++;
    else missed++;
}
static uint64_t key_of(const VkComputePipelineCreateInfo* ci) { return (uint64_t)reinterpret_cast<uintptr_t>(ci->layout); }
static VkPipeline handle_of(uint64_t key) { return reinterpret_cast<VkPipeline>((uintptr_t)(0x900000 + key)); }
static VkResult fake_compute(VkPipelineCache cache, const VkComputePipelineCreateInfo* ci, VkPipeline* pl) {
    const bool ask = (ci->flags & VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT) != 0;
    const uint64_t key = key_of(ci);
    {
        std::lock_guard lk(calls_mu);
        calls.push_back({std::this_thread::get_id(), cache, key, ask});
    }
    if (!cache) {   // (no cache: always a compile)
        if (ask) return *pl = VK_NULL_HANDLE, VK_PIPELINE_COMPILE_REQUIRED;
        return *pl = handle_of(key), VK_SUCCESS;
    }
    FakeCache* f = fake(cache);
    f->in_use++;
    std::lock_guard lk(f->lock);
    VkResult r = VK_SUCCESS;
    if (f->keys.count(key)) *pl = handle_of(key);
    else if (ask) *pl = VK_NULL_HANDLE, r = VK_PIPELINE_COMPILE_REQUIRED;
    else meet(), f->keys.insert(key), *pl = handle_of(key);
    f->in_use--;
    return r;
}

// ---- what vk_draw.cpp's pieces use ----
static struct {
    VkDevice device = reinterpret_cast<VkDevice>((uintptr_t)0x1234);
    struct { bool worker_caches = true; } policy;
    struct { VkBool32 pipelineCreationCacheControl = VK_TRUE; } vk13;
} dev;
static std::vector<std::string> logged;
static std::mutex log_mu;
static void logf(const char* f, ...) {
    char line[512];
    va_list a;
    va_start(a, f);
    std::vsnprintf(line, sizeof line, f, a);
    va_end(a);
    std::lock_guard lk(log_mu);
    logged.push_back(line);
}
static struct { std::atomic<int64_t> play_from_start{0}, play_from_driver{0}, play_compiled{0}; } census;
static thread_local struct { int made_how = 0; } use_counters;
static VkPipelineCache pcache = VK_NULL_HANDLE;
static thread_local bool ask_start_first = false;
static bool fetch_lock = false;   // (vk_draw.cpp's #190 fetch lock: Intel's Windows driver, RX_VK_PCACHE_FETCH_LOCK)
static bool pcache_fetch_lock_on() { return fetch_lock; }

@@HEADER@@
@@PIECES@@

static VkComputePipelineCreateInfo info(uint64_t key, bool ask = false) {
    VkComputePipelineCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    ci.layout = reinterpret_cast<VkPipelineLayout>((uintptr_t)key);
    if (ask) ci.flags |= VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;
    return ci;
}
static VkResult make(uint64_t key, bool ask = false) {
    VkComputePipelineCreateInfo ci = info(key, ask);
    VkPipeline pl = VK_NULL_HANDLE;
    const VkResult r = create_cached<VkComputePipelineCreateInfo>(fake_compute, &ci, &pl);
    if (r == VK_SUCCESS && pl != handle_of(key)) return VK_ERROR_UNKNOWN;
    return r;
}
static std::vector<Call> calls_for(uint64_t key) {
    std::lock_guard lk(calls_mu);
    std::vector<Call> out;
    for (const Call& c : calls)
        if (c.key == key) out.push_back(c);
    return out;
}
static void reset_calls() {
    std::lock_guard lk(calls_mu);
    calls.clear();
    met = missed = arrived = 0;
}
// (whether make(key) on another thread finishes within a second while the calling thread holds held alone; let go after)
template <class Lock>
static bool made_beside(Lock& held, uint64_t key) {
    std::atomic<bool> done{false};
    std::thread t([&] {
        CHECK(make(key) == VK_SUCCESS);
        done = true;
    });
    for (int i = 0; i < 200 && !done; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const bool beside = done;
    held.unlock();
    t.join();
    return beside;
}

int main() {
    pcache = new_cache(0);
    fake(pcache)->keys.insert(1);   // (from the saved file)

    // worker_caches_on: MoltenVK's fix and pipelineCreationCacheControl, both; never with #190's fetch lock (Intel's Windows driver)
    CHECK(worker_caches_on());
    dev.vk13.pipelineCreationCacheControl = VK_FALSE;
    CHECK(!worker_caches_on());
    dev.vk13.pipelineCreationCacheControl = VK_TRUE, dev.policy.worker_caches = false;
    CHECK(!worker_caches_on());
    dev.policy.worker_caches = true, fetch_lock = true;
    CHECK(!worker_caches_on());
    fetch_lock = false;

    // outside a phase, before play: made with pcache, one call, as before
    reset_calls();
    CHECK(make(2) == VK_SUCCESS);
    {
        const auto c = calls_for(2);
        CHECK(c.size() == 1 && c[0].cache == pcache && !c[0].ask);
    }

    // a phase of four workers: pcache asked first; a pipeline it lacks compiled with the worker's own cache, all four at once
    {
        reset_calls();
        const size_t made_before = made_order.size();
        worker_caches::Set set(worker_cache_calls, 4);
        CHECK(made_order.size() == made_before + 4 && set.size() == 4);
        std::vector<VkPipelineCache> slots(made_order.begin() + made_before, made_order.end());
        for (VkPipelineCache c : slots) CHECK(fake(c)->flags == 0);   // (not externally synchronized)
        together = 4;
        std::atomic<int> turn{3};
        std::vector<VkPipelineCache> own(4);
        std::vector<std::thread> workers;
        for (int t = 0; t < 4; t++)
            workers.emplace_back([&, t] {
                const worker_caches::Scope scope(&set);
                while (turn.load() != t) std::this_thread::yield();   // (slots taken in the order 3, 2, 1, 0)
                own[t] = set.mine();
                turn--;
                CHECK(make(1) == VK_SUCCESS);        // (pcache has it)
                CHECK(make(100 + t) == VK_SUCCESS);  // (none has it)
                CHECK(make(200 + t, true) == VK_PIPELINE_COMPILE_REQUIRED);   // (asked only: never compiled)
                CHECK(set.mine() == own[t]);
            });
        for (auto& w : workers) w.join();
        together = 1;
        CHECK(met == 4 && missed == 0);   // (the four compiles were inside at once)
        CHECK(own[3] == slots[0] && own[2] == slots[1] && own[1] == slots[2] && own[0] == slots[3] && set.claimed() == 4);
        for (const Call& c : calls_for(1)) CHECK(c.cache == pcache && c.ask);
        CHECK(calls_for(1).size() == 4);
        for (int t = 0; t < 4; t++) {
            const auto c = calls_for(100 + t);
            CHECK(c.size() == 2 && c[0].cache == pcache && c[0].ask && c[1].cache == own[t] && !c[1].ask);
            const auto a = calls_for(200 + t);
            CHECK(a.size() == 2 && a[0].cache == pcache && a[0].ask && a[1].cache == own[t] && a[1].ask);
            CHECK(fake(own[t])->keys.count(100 + t) && !fake(pcache)->keys.count(100 + t));
        }
        {
            std::lock_guard lk(calls_mu);
            for (const Call& c : calls) CHECK(!(c.cache == pcache && !c.ask));   // (nothing compiled with pcache)
        }
        // the merge: one call, slot order, pcache alone while it runs (an ask on another thread waits for it)
        std::atomic<bool> stop{false};
        std::thread asker([&] {
            while (!stop) make(1, true);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        merges.clear();
        worker_caches_merge(set, "the test phase");
        stop = true;
        asker.join();
        CHECK(merges.size() == 1 && merges[0].dst == pcache && merges[0].src == slots && merges[0].overlapped == 0);
        for (int t = 0; t < 4; t++) CHECK(fake(pcache)->keys.count(100 + t));
        CHECK(!logged.empty() && logged.back().find("the test phase") != std::string::npos);
    }
    for (size_t i = 1; i < made_order.size(); i++) CHECK(fake(made_order[i])->destroyed);   // (the set's caches, with it)

    // the same four workers without a set (the caches off, and the code before them): every compile with pcache, one at a
    // time behind its lock, as on MoltenVK; at most one meets the other three
    {
        reset_calls();
        together = 4;
        std::vector<std::thread> workers;
        for (int t = 0; t < 4; t++) workers.emplace_back([t] { CHECK(make(500 + t) == VK_SUCCESS); });
        for (auto& w : workers) w.join();
        together = 1;
        CHECK(met <= 1 && missed >= 3);
        for (int t = 0; t < 4; t++) CHECK(calls_for(500 + t).size() == 1 && calls_for(500 + t)[0].cache == pcache);
    }

    // the worker caches off (RX_VK_WORKER_CACHES=0, and wherever the fetch lock is on): none of their locks is taken, as before
    // them. A pipeline is made with pcache while pcache_mu is held alone elsewhere, and in play with the generation's cache while
    // its lock is; with them on, the one made with pcache waits for pcache_mu
    {
        dev.policy.worker_caches = false;
        std::unique_lock held(pcache_mu);
        CHECK(made_beside(held, 600));
        fetch_lock = true, dev.policy.worker_caches = true;
        held.lock();
        CHECK(made_beside(held, 601));
        PlayCache* g = play_cache_make();
        CHECK(g && !g->alone);
        play_cache.store(g);
        std::unique_lock gen(g->mu);
        CHECK(made_beside(gen, 602));
        play_cache.store(nullptr);
        fetch_lock = false;
        held.lock();
        CHECK(!made_beside(held, 603));   // (on: it waited for pcache_mu)
    }

    // a slot whose cache could not be made: that worker compiles with pcache, as before
    {
        refuse_cache_creation = true;
        worker_caches::Set set(worker_cache_calls, 1);
        refuse_cache_creation = false;
        reset_calls();
        std::thread([&] {
            const worker_caches::Scope scope(&set);
            CHECK(make(300) == VK_SUCCESS);
        }).join();
        const auto c = calls_for(300);
        CHECK(c.size() == 1 && c[0].cache == pcache && !c[0].ask);
    }

    // play with worker caches: a compile into a new cache of its own, merged into the generation at once, then destroyed
    {
        PlayCache* g = play_cache_make();
        CHECK(g && g->alone);
        play_cache.store(g);
        reset_calls();
        merges.clear();
        together = 2;
        std::thread a([] { CHECK(make(400) == VK_SUCCESS); }), b([] { CHECK(make(401) == VK_SUCCESS); });
        a.join(), b.join();
        together = 1;
        CHECK(met == 2 && missed == 0);   // (both compiles inside at once)
        for (uint64_t k : {400, 401}) {
            const auto c = calls_for(k);
            // (asked of the generation, then of pcache, then compiled with a cache that is neither)
            CHECK(c.size() == 3 && c[0].cache == g->cache && c[0].ask && c[1].cache == pcache && c[1].ask && !c[2].ask &&
                  c[2].cache != g->cache && c[2].cache != pcache && fake(c[2].cache)->destroyed);
            CHECK(fake(g->cache)->keys.count(k));
        }
        CHECK(merges.size() == 2 && merges[0].dst == g->cache && merges[1].dst == g->cache && merges[0].src.size() == 1);
        reset_calls();
        CHECK(make(400, true) == VK_SUCCESS);   // (another thread's compile: found in the generation)
        CHECK(calls_for(400).size() == 1 && calls_for(400)[0].cache == g->cache);
        CHECK(g->compiled == 2);
        // no cache to be had: compiled into the generation's own
        refuse_cache_creation = true;
        reset_calls();
        CHECK(make(402) == VK_SUCCESS);
        refuse_cache_creation = false;
        CHECK(calls_for(402).size() == 3 && calls_for(402)[2].cache == g->cache);
        // RX_VK_WORKER_CACHES=0: one generation's cache for every compile, as before
        dev.policy.worker_caches = false;
        PlayCache* off = play_cache_make();
        dev.policy.worker_caches = true;
        CHECK(off && !off->alone);
        play_cache.store(off);
        reset_calls();
        CHECK(make(403) == VK_SUCCESS);
        const auto c = calls_for(403);
        CHECK(c.size() == 3 && c[2].cache == off->cache && !c[2].ask);
        play_cache.store(nullptr);
    }

    // runs and claims: singles one at a time, then each group whole, cut at kRunMax
    {
        const std::vector<int> group = {7, 7, 7, 8, 9, 9};
        std::vector<int> items = {0, 0};   // (two singles)
        items.insert(items.end(), group.begin(), group.end());
        for (size_t i = 0; i < worker_caches::kRunMax + 3; i++) items.push_back(10);
        const auto end = worker_caches::runs(items.size(), 2, [&](size_t a, size_t b) { return items[a] == items[b]; });
        CHECK(end[0] == 1 && end[1] == 2 && end[2] == 5 && end[5] == 6 && end[6] == 8);
        CHECK(end[8] == 8 + worker_caches::kRunMax && end[8 + worker_caches::kRunMax] == items.size());
        std::atomic<size_t> next{0};
        std::vector<std::atomic<int>> seen(items.size());
        std::vector<std::thread> pool;
        for (int t = 0; t < 4; t++)
            pool.emplace_back([&] {
                for (;;) {
                    size_t n = 0;
                    const size_t at = worker_caches::claim(next, end, &n);
                    if (at >= items.size()) {
                        CHECK(n == 1);
                        return;
                    }
                    CHECK(at + n == end[at]);
                    for (size_t i = at; i < at + n; i++) seen[i]++;
                }
            });
        for (auto& t : pool) t.join();
        for (auto& s : seen) CHECK(s == 1);
        CHECK(next == items.size() + 4);   // (one claim past the end a worker, as next++ counted)
        std::atomic<size_t> plain{0};
        size_t n = 0;
        CHECK(worker_caches::claim(plain, {}, &n) == 0 && n == 1 && worker_caches::claim(plain, {}, &n) == 1);
    }

    if (failures) {
        std::printf("%d checks failed\n", failures);
        return 1;
    }
    std::printf("ok: worker caches asked after pcache, compiled at once, merged in slot order; play's merged at once; runs\n");
    return 0;
}
"""

# (the four workers alone, against create_cached as the source has it, with or without worker_caches.h: the code before the
# caches fails here by its behaviour, the made-up lock serializing its compiles)
PHASE_MAIN = r"""
int main() {
    pcache = new_cache(0);
    together = 4;
#ifdef HAVE_SETS
    worker_caches::Set set(worker_cache_calls, 4);
    worker_caches::Set* phase = &set;
#endif
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; t++)
        workers.emplace_back([&, t] {
#ifdef HAVE_SETS
            const worker_caches::Scope scope(phase);
#endif
            CHECK(make(100 + t) == VK_SUCCESS);
        });
    for (auto& w : workers) w.join();
    if (failures || met != 4 || missed) {
        std::printf("the preparation's 4 workers compiled one at a time: %d of 4 compiles met the other three (one pipeline "
                    "cache's lock, MoltenVK's)\n", met);
        return 1;
    }
    std::printf("ok: the preparation's 4 workers compiled at once\n");
    return 0;
}
"""


def compile_run(cxx, headers, text, name, fails):
    with tempfile.TemporaryDirectory(prefix="worker-caches-") as tmp:
        src, exe = Path(tmp) / "fixture.cpp", Path(tmp) / "fixture.exe"
        src.write_text(text, encoding="utf-8")
        r = subprocess.run([cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-pthread", "-Wno-unused-function",
                            "-Wno-unused-variable", "-Wno-missing-field-initializers", "-I" + str(VK), "-I" + str(headers),
                            str(src), "-o", str(exe)], capture_output=True, text=True, timeout=180)
        if r.returncode:
            print(r.stdout + r.stderr)
            fails.append("the %s did not compile" % name)
            return
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
        sys.stdout.write(r.stdout + r.stderr)
        if r.returncode:
            fails.append("the %s failed" % name)


def pieces(draw, fails):
    out = []
    try:
        out.append(struct(draw, "struct PlayCache {"))
        out.append("std::atomic<PlayCache*> play_cache{nullptr};")
        out.append("std::shared_mutex pcache_mu;")
        out.append(struct(draw, "const worker_caches::Calls worker_cache_calls{"))
        out.append(block(draw, "bool worker_caches_on() {"))
        out.append(block(draw, "std::shared_lock<std::shared_mutex> pcache_use_held() {"))
        out.append(block(draw, "void worker_caches_merge(const worker_caches::Set& set, const char* what) {"))
        out.append(block(draw, "PlayCache* play_cache_make() {"))
        out.append("template <class CI>\n" + block(draw, "VkResult create_cached("))
    except ValueError as e:
        fails.append("vk_draw.cpp: a piece of the worker caches is missing (%s)" % e)
        return None
    return "\n".join(out)


def check_source(draw, vendor, fails):
    want_vendor = ("bool worker_caches = false;", "p.worker_caches = f.driver_id == VK_DRIVER_ID_MOLTENVK;",
                   'over(Sw::worker_caches, "RX_VK_WORKER_CACHES", p.worker_caches);')
    for text in want_vendor:
        if text not in vendor:
            fails.append("device_policy.h lacks %s" % text)
    phases = {
        "bool prepare_run(": ("worker_caches_on()", "worker_caches::Scope own_cache(caches.get());",
                              'worker_caches_merge(*caches, "the compute warm")', "create_cached(guarded_compute_held, &ci, &pl)"),
        "void precompile_run(": ("const bool own_caches = worker_caches_on();", "worker_caches::Scope own_cache(pre->caches.get());",
                                 'worker_caches_merge(*pre->caches, "the precompile")', "worker_caches::claim(pre->next, pre->runs, &n)",
                                 "pre->runs = worker_caches::runs(", "std::stable_sort(notes.begin(), notes.end()"),
        "void precompile_warm(": ("worker_caches_on() && n", "worker_caches::Scope own_cache(caches.get());",
                                  'worker_caches_merge(*caches, "the noted pipelines\' warm")',
                                  'worker_caches_merge(*caches, "the compute pipelines\' warm")'),
        "void precompile_at_create(": ("worker_caches_on()", "worker_caches::Scope own_cache(pass->caches.get());",
                                       "worker_caches_merge(*pass->caches,"),
    }
    for head, texts in phases.items():
        try:
            body = block(draw, head)
        except ValueError:
            fails.append("vk_draw.cpp: no %s" % head)
            continue
        for text in texts:
            if text not in body:
                fails.append("%s lacks %s" % (head.split("(")[0], text))
    # (each merge right after its workers are joined: warm_bounded::run joins its own; the precompile's stragglers left running
    # are merged as far as they got, the joined workers' after the join)
    for head, joined in (("bool prepare_run(", 't.join();\n    if (caches) worker_caches_merge(*caches, "the compute warm")'),
                         ("void precompile_at_create(", "t.join();\n        if (pass->caches) worker_caches_merge(*pass->caches,"),
                         ("void precompile_run(", 't.join();\n        compute_counts();\n        if (pre->caches) '
                                                 'worker_caches_merge(*pre->caches, "the precompile");')):
        if head in draw and joined not in block(draw, head):
            fails.append("%s does not merge its worker caches right after the join" % head.split("(")[0])
    run = block(draw, "void precompile_run(") if "void precompile_run(" in draw else ""
    if "if (own_caches)\n        std::stable_sort" not in run:
        fails.append("precompile_run does not sort the notes with the worker caches alone (other drivers keep the notes' order)")
    # (#252: Intel's gate around the warm's compile, whichever cache it goes into; with the caches, create_cached's path, which
    # cached_compute would take under the gate a second time)
    warm = block(draw, "bool prepare_run(") if "bool prepare_run(" in draw else ""
    if "guarded_compute_held(pcache, &ci, &pl)" in warm and \
            "IntelDriverGate gate;" not in warm[warm.index("const auto warm_compute = "):warm.index("guarded_compute_held(pcache, &ci, &pl)")]:
        fails.append("prepare_run's compute warm compiles outside Intel's gate")
    if "caches ? create_cached(guarded_compute_held, &ci, &pl) : guarded_compute_held(pcache, &ci, &pl)" not in warm:
        fails.append("prepare_run's compute warm compiles with pcache whatever the worker caches")
    # (the worker caches' locks only where they are on; never with #190's fetch lock, and before it where both are)
    on = block(draw, "bool worker_caches_on() {") if "bool worker_caches_on() {" in draw else ""
    if "!pcache_fetch_lock_on()" not in on:
        fails.append("worker_caches_on is on with #190's fetch lock (PcacheFetch)")
    cached = block(draw, "VkResult create_cached(") if "VkResult create_cached(" in draw else ""
    for text in ("const auto merges = pcache_use_held();\n        return create(pcache, c, pl);",
                 "std::shared_lock lk(g->mu, std::defer_lock);\n        if (g->alone) lk.lock();"):
        if text not in cached:
            fails.append("create_cached lacks " + text.replace("\n", " "))
    save = block(draw, "void pipeline_cache_save(bool force) {") if "void pipeline_cache_save(bool force) {" in draw else ""
    if "const auto merges = pcache_use_held();" not in save or \
            save.index("const auto merges = pcache_use_held();") > save.index("PcacheFetch lock(wait_ms, queue);"):
        fails.append("pipeline_cache_save's fetch does not hold pcache_mu before the fetch lock")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--headers", type=Path, required=True)
    p.add_argument("--cxx", default="clang++")
    a = p.parse_args()
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    vendor = (VK / "device_policy.h").read_text(encoding="utf-8")
    fails = []
    check_source(draw, vendor, fails)
    have_header = (VK / "worker_caches.h").exists()
    if not have_header:
        fails.append("gpu/vk/worker_caches.h is missing")
    # (the four workers against the source's create_cached, whatever else it has)
    try:
        calls = [struct(draw, "const worker_caches::Calls worker_cache_calls{")] if "worker_caches::Calls worker_cache_calls{" in draw else []
        held = [block(draw, "bool worker_caches_on() {"), block(draw, "std::shared_lock<std::shared_mutex> pcache_use_held() {")] \
            if "pcache_use_held() {" in draw else []
        least = "\n".join([struct(draw, "struct PlayCache {"), "std::atomic<PlayCache*> play_cache{nullptr};",
                           "std::shared_mutex pcache_mu;"] + calls + held + ["template <class CI>\n" + block(draw, "VkResult create_cached(")])
        header = '#if __has_include("worker_caches.h")\n#include "worker_caches.h"\n#define HAVE_SETS 1\n#endif'
        common = FIXTURE[:FIXTURE.index("int main() {")]
        compile_run(a.cxx, a.headers, common.replace("@@HEADER@@", header).replace("@@PIECES@@", least) + PHASE_MAIN,
                    "four workers' fixture", fails)
    except ValueError as e:
        fails.append("vk_draw.cpp: no create_cached or PlayCache (%s)" % e)
    code = pieces(draw, fails)
    if code is not None and have_header:
        compile_run(a.cxx, a.headers, FIXTURE.replace("@@HEADER@@", '#include "worker_caches.h"').replace("@@PIECES@@", code),
                    "fixture", fails)
    for f in fails:
        print("FAIL: " + f)
    if fails:
        return 1
    print("PASS: a pipeline cache per preparation worker (asked after pcache, merged in slot order), play's merged at once")
    return 0


if __name__ == "__main__":
    sys.exit(main())

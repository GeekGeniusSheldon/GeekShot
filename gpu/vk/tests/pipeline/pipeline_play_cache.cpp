// The play caches of vk_draw.cpp (cut) on a model of Vulkan pipeline caches and NVIDIA's own disk cache: what play makes goes
// into a cache of its own per save, written alone to longshot_vk_pipelines_play_<n>.bin and merged at the next start;
// RX_VK_PLAY_CACHE, RX_VK_PCACHE_LOAD and the fetch lock (Intel). Each case a fresh child (the switches are read once).
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "std_all.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <shared_mutex>
#include "gpu/vk/compute_gate.h"   // the scoped Linux memory budget in the extracted pcache_load_off
#ifdef _WIN32
#define NOMINMAX   // (the extracted code calls std::max: no min/max macros from windows.h)
#include <windows.h>
#else
constexpr unsigned MOVEFILE_REPLACE_EXISTING = 1;
void Sleep(unsigned ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
#endif

using VkResult = int;
using VkDevice = int;
constexpr VkResult VK_SUCCESS = 0, VK_ERROR_UNKNOWN = -13, VK_PIPELINE_COMPILE_REQUIRED = 1000297000;
constexpr unsigned VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT = 0x100;
constexpr unsigned VK_PIPELINE_CREATE_LIBRARY_BIT_KHR = 0x800;
enum { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO = 17 };
struct FakeCache {
    std::mutex mu;
    std::set<uint64_t> keys;
};
struct FakePipeline {};
using VkPipelineCache = FakeCache*;
using VkPipeline = FakePipeline*;
#define VK_NULL_HANDLE nullptr
struct VkPipelineCacheCreateInfo {
    int sType;
    const void* pNext = nullptr;
    unsigned flags = 0;
    size_t initialDataSize = 0;
    const void* pInitialData = nullptr;
};
enum VkDriverId { VK_DRIVER_ID_AMD_PROPRIETARY = 1, VK_DRIVER_ID_NVIDIA_PROPRIETARY = 4 };
struct {
    int device = 1;
    struct { bool pipelineCreationCacheControl = true; } vk13;
    struct { unsigned vendorID = 0; } props;
    VkDriverId driver_id = VK_DRIVER_ID_AMD_PROPRIETARY;   // (not NVIDIA's: pcache_load_off reads no NVIDIA cache, the file is read)
    struct {
        bool pcache_fetch_lock = [] {
            const char* e = std::getenv("RX_VK_PCACHE_FETCH_LOCK");
            return e && *e && std::strcmp(e, "0") != 0;
        }();
        bool compute_builds_serial = false;
        bool pcache_no_load = false;   // (device_policy.h: MoltenVK's, the cache's files not used; set in "unused")
    } policy;
} dev;
VkPipelineCache pcache = nullptr;
bool pcache_no_save = false;   // (pcache_init sets this in the renderer)
bool pcache_file_rejected = false;   // (pcache_init: the cache's file was another driver's)
std::atomic<size_t> pcache_saved_size{0};
std::string pcache_dir, pcache_path;
std::atomic<int64_t> pcache_built_since_save{0};
thread_local bool pcache_save_between = false;   // (vk_draw.cpp: a save run between two serial builds, Intel; not here)
std::atomic<bool> pcache_save_owed{false};
std::atomic<int> creates{0}, destroys{0}, merges{0}, compiles{0}, failed_moves{0};
std::atomic<int> fail_moves{0};   // (the next moves into place that fail)
FakePipeline the_pipeline;
std::atomic<int> cache_reads{0}, cache_data_writes{0}, cache_publications{0}, pipeline_calls{0}, temporary_cleanups{0};
#include "gpu/vk/compat/longshot_env.h"
#include "cut/play_fetch_lock.inc"

#define EXPECT(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

void predicted_use_log() {}   // (vk_draw.cpp: the predicted pipelines play met, after each play file)
void logf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    va_end(args);
    std::fputc('\n', stderr);
}
std::set<uint64_t> parse(const uint8_t* p, size_t n) {
    std::set<uint64_t> keys;
    for (size_t at = 4; at + 8 <= n; at += 8) {
        uint64_t k;
        std::memcpy(&k, p + at, 8);
        keys.insert(k);
    }
    return keys;
}
static bool fail_reads = false, fail_cache_create = false;
struct ReadPart : std::vector<uint8_t> {
    bool incompatible = false;
    static size_t cleanup_temporaries(const std::string&) { ++temporary_cleanups; return 0; }
    bool rejected() const { return incompatible; }
    bool reset() { clear(); incompatible=false; return true; }
};
ReadPart pcache_file_read(const std::string& path) {
    ++cache_reads;
    ReadPart data;
    if (fail_reads) return data;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        uint8_t buf[4096];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) data.insert(data.end(), buf, buf + n);
        std::fclose(f);
    }
    if (data.size() < 4 || std::memcmp(data.data(), "FAKE", 4)) { data.clear(); data.incompatible = true; }
    return data;
}
VkResult vkCreatePipelineCache(int, const VkPipelineCacheCreateInfo* ci, const void*, VkPipelineCache* out) {
    if (fail_cache_create) return VK_ERROR_UNKNOWN;
    auto* c = new FakeCache;
    if (ci->initialDataSize) c->keys = parse((const uint8_t*)ci->pInitialData, ci->initialDataSize);
    ++creates;
    *out = c;
    return VK_SUCCESS;
}
void vkDestroyPipelineCache(int, VkPipelineCache c, const void*) {
    ++destroys;
    delete c;
}
VkResult vkGetPipelineCacheData(int, VkPipelineCache c, size_t* n, void* data) {
    std::lock_guard lk(c->mu);
    const size_t size = 4 + 8 * c->keys.size();
    if (!data) return *n = size, VK_SUCCESS;
    if (*n < size) return VK_ERROR_UNKNOWN;
    ++cache_data_writes;
    auto* p = (uint8_t*)data;
    std::memcpy(p, "FAKE", 4);
    size_t at = 4;
    for (uint64_t k : c->keys) std::memcpy(p + at, &k, 8), at += 8;
    *n = size;
    return VK_SUCCESS;
}
VkResult vkMergePipelineCaches(int, VkPipelineCache dst, uint32_t count, const VkPipelineCache* src) {
    for (uint32_t i = 0; i < count; i++) {
        if (src[i] == dst) std::abort();
        std::scoped_lock lk(dst->mu, src[i]->mu);
        dst->keys.insert(src[i]->keys.begin(), src[i]->keys.end());
    }
    ++merges;
    return VK_SUCCESS;
}
int move_into_place(const char* from, const char* to, unsigned flags) {
    if (flags != MOVEFILE_REPLACE_EXISTING) std::abort();
    if (fail_moves.load() > 0) {
        --fail_moves, ++failed_moves;
        return 0;
    }
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return !ec;
}

std::mutex driver_mu;
std::set<uint64_t> driver;
std::atomic<uint64_t> block_key{0};   // (a compile of this key waits for release: one under way while a save comes)
std::atomic<bool> blocked{false}, release{false};
std::atomic<FakeCache*> compiled_with{nullptr};   // (the cache the last compile went into)
struct FakeCI {
    unsigned flags = 0;
    uint64_t key = 0;
};
bool has(VkPipelineCache c, uint64_t key) {
    std::lock_guard lk(c->mu);
    return c->keys.count(key) != 0;
}
VkResult fake_create(VkPipelineCache c, const FakeCI* ci, VkPipeline* pl) {
    ++pipeline_calls;
    *pl = (VkPipeline)&driver;   // (not a pipeline: the caller must not take it on failure)
    if (!c) std::abort();
    if (ci->flags & VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT) {
        if (has(c, ci->key)) return *pl = &the_pipeline, VK_SUCCESS;
        bool in_driver;
        {
            std::lock_guard lk(driver_mu);
            in_driver = driver.count(ci->key) != 0;
        }
        if (!in_driver) return VK_PIPELINE_COMPILE_REQUIRED;
        std::lock_guard lk(c->mu);
        c->keys.insert(ci->key);   // (NVIDIA: what it takes from its own cache goes into the one asked)
        return *pl = &the_pipeline, VK_SUCCESS;
    }
    ++compiles;
    compiled_with = c;
    if (ci->key == block_key.load()) {
        blocked = true;
        while (!release.load()) Sleep(1);
    }
    {
        std::lock_guard lk(driver_mu);
        driver.insert(ci->key);
    }
    std::lock_guard lk(c->mu);
    c->keys.insert(ci->key);
    return *pl = &the_pipeline, VK_SUCCESS;
}
std::atomic<uint64_t> gap_key{0};
std::atomic<bool> in_gap{false}, gap_go{false};
VkResult fake_create_held(VkPipelineCache c, const FakeCI* ci, VkPipeline* pl) {
    if (gap_key.load() && ci->key == gap_key.load() && c == pcache) {
        in_gap = true;
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(120);   // (past wait_for: the case ends first)
        while (!gap_go.load() && std::chrono::steady_clock::now() < end) Sleep(1);
    }
    PcacheUse use(c);
    return fake_create(c, ci, pl);
}

#ifdef _WIN32
static BOOL mapped_move(LPCWSTR from, LPCWSTR to, DWORD flags) {
    ++cache_publications;
    if (fail_moves.load() > 0) { --fail_moves; ++failed_moves; return FALSE; }
    return MoveFileExW(from, to, flags);
}
#define MoveFileExW mapped_move
#else
static int mapped_move(const char* from, const char* to) {
    ++cache_publications;
    if (fail_moves.load() > 0) { --fail_moves; ++failed_moves; return -1; }
    return rename(from, to);
}
#define rename mapped_move
#endif
#include "gpu/vk/pipeline_cache_file.h"
using mkwvk::PipelineCacheFile;
#ifdef _WIN32
#undef MoveFileExW
#else
#undef rename
#endif
struct { std::atomic<int64_t> play_from_driver{0}, play_from_start{0}, play_compiled{0}; } census;
thread_local struct { uint8_t made_how = 0; } use_counters;
// (vk_draw.cpp, before the play caches: pcache's lock against a merge into it, and whether play's compiles go into caches of
// their own merged into the generation's at once: worker_caches_on, dev.policy.worker_caches on MoltenVK; off here but in "alone".
// pcache_use_held: pcache_mu held shared where they are on, as vk_draw.cpp's)
std::shared_mutex pcache_mu;
bool worker_caches_flag = false;
bool worker_caches_on() { return worker_caches_flag; }
std::shared_lock<std::shared_mutex> pcache_use_held() {
    return worker_caches_on() ? std::shared_lock<std::shared_mutex>(pcache_mu) : std::shared_lock<std::shared_mutex>();
}
// (vk_draw.cpp's pcache_files_unused comes with pcache_init, below: MoltenVK's dev.policy.pcache_no_load, set in "unused")
#include "worker_caches.h"
// (vk_draw.cpp's worker_cache_calls: the model's caches)
const worker_caches::Calls worker_cache_calls{
    [](VkPipelineCache* out) {
        const VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
        return vkCreatePipelineCache(dev.device, &ci, nullptr, out);
    },
    [](VkPipelineCache cache) { vkDestroyPipelineCache(dev.device, cache, nullptr); },
    [](VkPipelineCache dst, uint32_t count, const VkPipelineCache* src) { return vkMergePipelineCaches(dev.device, dst, count, src); },
};
#include "cut/play_cache.inc"
#include "gpu/vk/precompile_save.h"
thread_local precompile_save::Outcome pcache_save_outcome;   // (vk_draw.cpp's: what the last save on this thread did)
void helper_thread_start() {}   // (the background save's thread: no priority or name here)
#include "settings_stand_in.h"   // (settings_start(): the play save's growth, play_save_start_mb)
#include "cut/pcache_save.inc"

std::string cache_path(const char*) { return pcache_dir; }
uint64_t program_cache_stamp() { return 17; }
bool pipelines_stamp_ok(uint64_t stamp) { return stamp == 17; }
namespace pcache_stamp {
struct Dropped { size_t files = 0; uint64_t bytes = 0; bool carried = false; uint64_t main = 0, all = 0, base = 0; };
Dropped check(const std::string&, uint64_t, bool (*)(uint64_t) = nullptr) { return {}; }
}
#include "gpu/vk/pcache_load.h"
#include "gpu/vk/nvidia_cache_limit.h"
bool programs_load_at_create() { return false; }
static uint32_t ram_total_mb() { return 0; }   // (vk_programs.cpp: the RAM not known; programs load before the title here)
nvidia_cache_limit::Limit nvidia_limit() { return {}; }
static uint32_t pcache_file_mb() { return 0; }   // (vk_draw.cpp: the file's size; with the RAM not known, it decides nothing)
bool movie_upscale_prewarm() { return true; }
void movie_upscale_prewarm_dispatch() {}
#define PipelineCacheFile ReadPart
#include "cut/play_init.inc"
#undef PipelineCacheFile

VkResult make(uint64_t key, unsigned flags = 0) {
    FakeCI ci;
    ci.key = key, ci.flags = flags;
    VkPipeline pl = VK_NULL_HANDLE;
    const VkResult r = create_cached(pcache_fetch_lock_on() ? fake_create_held : fake_create, &ci, &pl);
    if ((r == VK_SUCCESS) != (pl == &the_pipeline)) std::abort();   // (a failure leaves no pipeline behind)
    return r;
}
std::set<uint64_t> keys_of(VkPipelineCache c) {
    std::lock_guard lk(c->mu);
    return c->keys;
}
size_t size_of(VkPipelineCache c) {
    size_t n = 0;
    vkGetPipelineCacheData(dev.device, c, &n, nullptr);
    return n;
}
// (long: a hang never ends, but a save flushes its file, and a busy disk holds that for seconds)
template <class F>
bool wait_for(F done) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!done() && std::chrono::steady_clock::now() < end) Sleep(1);
    return done();
}
bool exists(const std::string& path) {
    return std::filesystem::exists(path);
}
std::set<uint64_t> file_keys(const std::string& path) {
    const std::vector<uint8_t> data = pcache_file_read(path);
    return data.empty() ? std::set<uint64_t>{} : parse(data.data(), data.size());
}
void write_keys(const std::string& path, const std::string& head, std::set<uint64_t> keys) {
    FILE* f = std::fopen(path.c_str(), "wb");
    std::fwrite(head.data(), 1, head.size(), f);
    for (uint64_t k : keys) std::fwrite(&k, 8, 1, f);
    std::fclose(f);
}
std::string at(const char* name) {
    return pcache_dir + name;
}
VkPipelineCache cache_of(std::set<uint64_t> keys) {
    VkPipelineCache c;
    VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    vkCreatePipelineCache(dev.device, &ci, nullptr, &c);
    c->keys = std::move(keys);
    return c;
}

using CacheFiles = std::map<std::string, std::vector<uint8_t>>;
CacheFiles cache_files() {
    CacheFiles files;
    for (const auto& e : std::filesystem::directory_iterator(pcache_dir)) {
        std::ifstream in(e.path(), std::ios::binary);
        in.exceptions(std::ios::failbit | std::ios::badbit);
        files[e.path().filename().string()].assign(std::istreambuf_iterator<char>(in), {});
    }
    return files;
}
#include "cut/play_saved_now.inc"

static int run(const std::string& name) {
    if (name.compare(0, 5, "load-") == 0) {
        const char* value = std::getenv("RX_VK_PCACHE_LOAD");
        const bool load_off = value && env_value_off(value);
        const bool play_off = std::getenv("RX_VK_PLAY_CACHE") && std::atoi(std::getenv("RX_VK_PLAY_CACHE")) == 0;
        write_keys(pcache_path, "FAKE", {1});
        std::set<uint64_t> imported{1};
        for (uint32_t i = 1; i <= kPlayFilesKept; ++i) {
            write_keys(play_path(i), "FAKE", {100 + i});
            imported.insert(100 + i);
        }
        const CacheFiles before = cache_files();
        pcache_init();
        play_cache_begin();
        EXPECT(make(999) == VK_SUCCESS && compiles == 1);   // (file loading off still makes the required pipeline)
        play_cache_save();
        EXPECT(temporary_cleanups == 1);   // (routing only: the real temporary-file cleanup is not modelled here)
        if (load_off) {
            EXPECT(cache_reads == 0 && merges == 0 && cache_data_writes == 0 && cache_publications == 0);
            EXPECT(!play_cache.load() && cache_files() == before);
            EXPECT(keys_of(pcache) == std::set<uint64_t>{999} && pipeline_calls == 1);
            EXPECT(!pcache_saved_now() && cache_files() == before);
        } else {
            EXPECT(cache_reads == 17 && merges == 16);
            EXPECT(cache_data_writes == (play_off ? 1 : 2) && cache_publications == (play_off ? 1 : 2));
            EXPECT(play_seq == (play_off ? 16u : 17u));
            EXPECT((play_cache.load() != nullptr) == !play_off);
            EXPECT(file_keys(pcache_path) == imported);
            if (play_off) imported.insert(999);
            EXPECT(keys_of(pcache) == imported);
            EXPECT(cache_files().size() == (play_off ? 1u : 2u));
            EXPECT(pcache_saved_now() && file_keys(pcache_path) == keys_of(pcache));
        }
    } else if (name == "route") {
        pcache = cache_of({1});   // (1: the start's cache alone has it)
        driver = {2};             // (2: the driver's own cache alone)
        EXPECT(make(3) == VK_SUCCESS && has(pcache, 3) && compiles == 1);   // (before play: into the start's cache)
        play_cache_begin();
        PlayCache* g = play_cache.load();
        EXPECT(g && g->cache);
        const size_t start = size_of(pcache);
        EXPECT(make(1) == VK_SUCCESS && g->from_start == 1 && keys_of(g->cache).empty());
        EXPECT(make(2) == VK_SUCCESS && g->from_driver == 1 && keys_of(g->cache) == std::set<uint64_t>{2});
        EXPECT(make(4) == VK_SUCCESS && g->compiled == 1 && compiles == 2 && keys_of(g->cache) == (std::set<uint64_t>{2, 4}));
        EXPECT(g->built == 2);
        constexpr unsigned ask = VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;
        EXPECT(make(5, ask) == VK_PIPELINE_COMPILE_REQUIRED);   // (nowhere: not compiled)
        EXPECT(compiles == 2 && !has(g->cache, 5) && !has(pcache, 5));
        driver.insert(6);
        EXPECT(make(6, ask) == VK_SUCCESS && has(g->cache, 6) && !has(pcache, 6));   // (the driver's: into the generation)
        EXPECT(make(1, ask) == VK_SUCCESS && g->from_start == 2);   // (the start's cache's: from it)
        EXPECT(compiles == 2 && size_of(pcache) == start && keys_of(pcache) == (std::set<uint64_t>{1, 3}));   // (left as it was read)
        constexpr unsigned lib = ask | VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
        const int64_t driver0 = g->from_driver.load(), built0 = g->built.load();
        EXPECT(make(7, lib) == VK_PIPELINE_COMPILE_REQUIRED && compiles == 2 && !has(g->cache, 7) && !has(pcache, 7));
        EXPECT(make(1, lib) == VK_SUCCESS && g->from_start == 3 && size_of(pcache) == start);   // (the start's cache's: from it)
        EXPECT(g->from_driver == driver0 && g->built == built0);                             // (and nothing asked of the generation)
        driver.insert(8);
        EXPECT(make(8, lib) == VK_SUCCESS && g->from_start == 4 && has(pcache, 8) && !has(g->cache, 8));
        {   // (one the generation alone holds, on a driver with no cache of its own: from the generation)
            std::lock_guard lk(g->cache->mu);
            g->cache->keys.insert(9);
        }
        EXPECT(make(9, lib) == VK_SUCCESS && g->from_driver == driver0 + 1 && !has(pcache, 9));
        EXPECT(compiles == 2 && keys_of(pcache) == (std::set<uint64_t>{1, 3, 8}));
        play_cache_begin();   // (once)
        EXPECT(play_cache.load() == g);
        {   // (the worker caches off, as on every driver but MoltenVK: neither pcache_mu nor the generation's lock is taken)
            std::unique_lock held(pcache_mu), gen(g->mu);
            std::atomic<bool> made{false};
            std::thread maker([&] { made = make(10) == VK_SUCCESS && make(1, lib) == VK_SUCCESS; });
            EXPECT(wait_for([&] { return made.load(); }));
            held.unlock(), gen.unlock();
            maker.join();
        }
    } else if (name == "save") {
        pcache = cache_of({1});
        play_cache_save();   // (before play: nothing)
        EXPECT(!exists(play_path(1)));
        play_cache_begin();
        PlayCache* g = play_cache.load();
        EXPECT(make(10) == VK_SUCCESS && make(11) == VK_SUCCESS);
        play_cache_save();
        EXPECT(file_keys(play_path(1)) == (std::set<uint64_t>{10, 11}) && play_seq == 1);
        EXPECT(play_cache.load() != g && keys_of(play_cache.load()->cache).empty() && !g->cache && destroys == 1);
        EXPECT(make(1) == VK_SUCCESS);   // (from the start's cache: nothing for a play file)
        play_cache_save();
        EXPECT(!exists(play_path(2)));
        EXPECT(make(12) == VK_SUCCESS);
        play_cache_save();
        EXPECT(file_keys(play_path(2)) == std::set<uint64_t>{12} && file_keys(play_path(1)) == (std::set<uint64_t>{10, 11}));
        EXPECT(keys_of(pcache) == std::set<uint64_t>{1});
    } else if (name == "retry") {
        pcache = cache_of({});
        play_cache_begin();
        EXPECT(make(20) == VK_SUCCESS);
        fail_moves = 1;
        play_cache_save();   // (not in place: kept)
        EXPECT(failed_moves == 1 && !exists(play_path(1)) && play_seq == 0 && destroys == 0);
        EXPECT(make(21) == VK_SUCCESS);
        play_cache_save();   // (the one kept first, then this one's)
        EXPECT(file_keys(play_path(1)) == std::set<uint64_t>{20} && file_keys(play_path(2)) == std::set<uint64_t>{21});
        EXPECT(destroys == 2 && play_seq == 2);
    } else if (name == "users") {
        pcache = cache_of({});
        play_cache_begin();
        PlayCache* g = play_cache.load();
        block_key = 30;
        std::thread maker([] { make(30); });
        EXPECT(wait_for([] { return blocked.load(); }));
        play_cache_save();   // (nothing made in it yet, only one under way: not taken away)
        EXPECT(play_cache.load() == g && !exists(play_path(1)));
        EXPECT(make(29) == VK_SUCCESS && g->built == 1);
        std::atomic<bool> saved{false};
        std::thread saver([&] { play_cache_save(); saved = true; });
        EXPECT(wait_for([&] { return play_cache.load() != g; }));   // (taken away; the save waits for the compile under way)
        EXPECT(make(31) == VK_SUCCESS && has(play_cache.load()->cache, 31) && !has(g->cache, 31));
        Sleep(50);
        EXPECT(!saved.load() && !exists(play_path(1)));
        release = true;
        maker.join();
        saver.join();
        EXPECT(file_keys(play_path(1)) == (std::set<uint64_t>{29, 30}));   // (the compile under way in its generation's file)
        play_cache_save();
        EXPECT(file_keys(play_path(2)) == std::set<uint64_t>{31});
        EXPECT(!pcache_fetch_lock_on());
        blocked = false, release = false, block_key = 32;
        std::thread maker2([] { make(32); });
        EXPECT(wait_for([] { return blocked.load(); }));
        EXPECT(make(33) == VK_SUCCESS);
        std::atomic<bool> closed{false};
        std::thread closer([&] { play_cache_save(100); closed = true; });
        Sleep(400);
        EXPECT(!closed.load() && !exists(play_path(3)));
        release = true;
        maker2.join();
        closer.join();
        EXPECT(file_keys(play_path(3)) == (std::set<uint64_t>{32, 33}));
    } else if (name == "lock-users") {
        EXPECT(pcache_fetch_lock_on());
        pcache = cache_of({});
        play_cache_begin();
        PlayCache* g = play_cache.load();
        EXPECT(make(1) == VK_SUCCESS && g->built == 1);
        gap_key = 60;
        std::atomic<bool> made{false}, saved{false};
        std::thread maker([&] { made = make(60) == VK_SUCCESS; });
        EXPECT(wait_for([] { return in_gap.load(); }));
        EXPECT(g->users == 1);
        std::thread saver([&] { play_cache_save(); saved = true; });
        EXPECT(wait_for([&] { return play_cache.load() != g; }));   // (taken away; the save waits for the build in it)
        Sleep(50);
        EXPECT(!saved.load());
        EXPECT(pcache_fetch_mu.try_lock_shared());   // (and holds no fetch lock meanwhile: the build can go on)
        pcache_fetch_mu.unlock_shared();
        gap_go = true;
        if (!wait_for([&] { return made.load() && saved.load(); })) {
            std::fprintf(stderr, "FAIL line %d: the save and the build wait for each other\n", __LINE__);
            std::_Exit(1);
        }
        maker.join();
        saver.join();
        EXPECT(file_keys(play_path(1)) == (std::set<uint64_t>{1, 60}));
        PlayCache* g2 = play_cache.load();
        block_key = 70;
        std::thread stuck([] { make(70); });
        EXPECT(wait_for([] { return blocked.load(); }));
        EXPECT(make(71) == VK_SUCCESS && g2->built == 1);   // (another build goes on meanwhile)
        const auto t0 = std::chrono::steady_clock::now();
        play_cache_save(300);
        EXPECT(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3));
        EXPECT(play_cache.load() != g2 && !exists(play_path(2)));
        release = true;
        stuck.join();
        play_cache_save();
        EXPECT(file_keys(play_path(2)) == (std::set<uint64_t>{70, 71}));
    } else if (name == "merge-read-failed" || name == "merge-create-failed") {
        pcache = cache_of({1});
        write_keys(play_path(1), "FAKE", {40});
        fail_reads = name == "merge-read-failed";
        fail_cache_create = name == "merge-create-failed";
        EXPECT(play_files_merge() == 0);
        EXPECT(exists(play_path(1)) == (name == "merge-read-failed"));
        fail_reads = false; fail_cache_create = false;
        if(name == "merge-create-failed")write_keys(play_path(1), "FAKE", {40});
        EXPECT(file_keys(play_path(1)) == std::set<uint64_t>{40});
        EXPECT(play_files_merge() == 1 && has(pcache, 40));
    } else if (name == "merge") {
        pcache = cache_of({1});
        write_keys(at("longshot_vk_pipelines_play_3.bin"), "FAKE", {40});
        write_keys(at("longshot_vk_pipelines_play_7.bin"), "FAKE", {41, 1});
        write_keys(at("longshot_vk_pipelines_play_5.bin"), "OTHR", {42});      // (another driver's: removed)
        write_keys(at("longshot_vk_pipelines_play_.bin"), "FAKE", {43});       // (not a play file's name: left alone)
        write_keys(at("longshot_vk_pipelines_play_x1.bin"), "FAKE", {44});
        write_keys(at("longshot_vk_pipelines_play_9.bin.tmp"), "FAKE", {45});
        write_keys(at("longshot_vk_pipelines_play_1234567890.bin"), "FAKE", {46});
        write_keys(pcache_path, "FAKE", {1});
        EXPECT(play_files_merge() == 2);
        EXPECT(keys_of(pcache) == (std::set<uint64_t>{1, 40, 41}) && play_seq == 7);
        EXPECT(!exists(at("longshot_vk_pipelines_play_5.bin")) && exists(at("longshot_vk_pipelines_play_.bin")));
        EXPECT(exists(at("longshot_vk_pipelines_play_x1.bin")) && exists(at("longshot_vk_pipelines_play_9.bin.tmp")));
        EXPECT(exists(at("longshot_vk_pipelines_play_1234567890.bin")));
        EXPECT(exists(at("longshot_vk_pipelines_play_3.bin")) && exists(at("longshot_vk_pipelines_play_7.bin")));   // (kept: under 16)
        EXPECT(file_keys(pcache_path) == std::set<uint64_t>{1});   // (the start's file as it was)
        play_cache_begin();
        EXPECT(make(40) == VK_SUCCESS && play_cache.load()->from_start == 1);   // (merged: from the start's cache)
        EXPECT(make(47) == VK_SUCCESS);
        play_cache_save();
        EXPECT(file_keys(play_path(8)) == std::set<uint64_t>{47});   // (numbered after the highest read)
    } else if (name == "no-save") {
        pcache_no_save = true;
        pcache = cache_of({});
        write_keys(pcache_path, "FAKE", {1, 2, 3});
        for (uint64_t i = 1; i <= kPlayFilesKept + 2; i++) write_keys(play_path((uint32_t)i), "FAKE", {100 + i});
        EXPECT(play_files_merge() == 0);
        EXPECT(keys_of(pcache).empty() && file_keys(pcache_path) == (std::set<uint64_t>{1, 2, 3}));   // (the file as it was)
        for (uint32_t i = 1; i <= kPlayFilesKept + 2; i++) EXPECT(exists(play_path(i)));             // (kept for a start that reads it)
        play_cache_begin();
        PlayCache* g = play_cache.load();
        EXPECT(g && make(60) == VK_SUCCESS && g->built == 1);
        play_cache_save();
        EXPECT(play_cache.load() != g && !exists(play_path(kPlayFilesKept + 3)));   // (taken away, nothing written)
        EXPECT(file_keys(pcache_path) == (std::set<uint64_t>{1, 2, 3}));
        pcache_no_save = false;
    } else if (name == "no-save-periodic") {
        pcache_no_save = true;
        pcache = cache_of({});
        write_keys(pcache_path, "FAKE", {1, 2, 3});
        play_cache_begin();
        PlayCache* g = play_cache.load();
        EXPECT(g && make(60) == VK_SUCCESS && make(61) == VK_SUCCESS && g->built == 2);
        const int destroyed = destroys.load();
        pcache_built_since_save = 31;
        pipeline_cache_save(false);   // (under the threshold: nothing)
        Sleep(50);
        EXPECT(play_cache.load() == g && destroys == destroyed);
        pcache_built_since_save = 32;   // (as the builds count it, vk_draw.cpp: enough for a save)
        pipeline_cache_save(false);
        EXPECT(wait_for([&] { return destroys.load() == destroyed + 1; }));   // (the generation freed on the save's thread)
        PlayCache* g2 = play_cache.load();
        EXPECT(g2 != g && g2 && g2->cache);
        EXPECT(make(62) == VK_SUCCESS && has(g2->cache, 62) && g2->built == 1);   // (new work goes on, into the next one)
        pcache_built_since_save = 32;
        pipeline_cache_save(false);
        EXPECT(wait_for([&] { return destroys.load() == destroyed + 2; }));
        pipeline_cache_save(true);   // (a forced save, Restart now: after the background one; nothing built since, nothing freed)
        EXPECT(!g->cache && !g2->cache && destroys == destroyed + 2 && play_cache.load()->cache);
        EXPECT(file_keys(pcache_path) == (std::set<uint64_t>{1, 2, 3}));   // (the file as it was)
        int files = 0;
        for (const auto& e : std::filesystem::directory_iterator(pcache_dir)) {
            files++;
            EXPECT(e.path().string() == pcache_path);
        }
        EXPECT(files == 1);   // (no play file, no temporary file)
        pcache_no_save = false;
    } else if (name == "compact") {
        pcache = cache_of({1});
        write_keys(pcache_path, "FAKE", {1});
        std::set<uint64_t> all{1};
        for (uint64_t i = 1; i <= kPlayFilesKept; i++) write_keys(play_path((uint32_t)i), "FAKE", {100 + i}), all.insert(100 + i);
        EXPECT(play_files_merge() == kPlayFilesKept);
        EXPECT(keys_of(pcache) == all && file_keys(pcache_path) == all);   // (written into the one file)
        for (uint32_t i = 1; i <= kPlayFilesKept; i++) EXPECT(!exists(play_path(i)));
        EXPECT(play_seq == kPlayFilesKept);
    } else if (name == "compact-failed") {
        pcache = cache_of({1});
        write_keys(pcache_path, "FAKE", {1});
        for (uint64_t i = 1; i <= kPlayFilesKept; i++) write_keys(play_path((uint32_t)i), "FAKE", {100 + i});
        fail_moves = 1;
        EXPECT(play_files_merge() == kPlayFilesKept);
        EXPECT(file_keys(pcache_path) == std::set<uint64_t>{1});   // (not in place: the play files stay for the next start)
        for (uint32_t i = 1; i <= kPlayFilesKept; i++) EXPECT(exists(play_path(i)));
    } else if (name == "alone") {
        // (worker_caches_on: a compile in play goes into a new cache of its own, merged into the generation's at once and then
        // destroyed; the asks keep their order, and the generation's file holds what play compiled)
        worker_caches_flag = true;
        pcache = cache_of({1});
        driver = {2};
        play_cache_begin();
        PlayCache* g = play_cache.load();
        EXPECT(g && g->alone);
        const int creates0 = creates.load(), destroys0 = destroys.load(), merges0 = merges.load();
        EXPECT(make(1) == VK_SUCCESS && g->from_start == 1 && compiles == 0);       // (the start's cache's: from it)
        EXPECT(make(2) == VK_SUCCESS && g->from_driver == 1 && has(g->cache, 2));   // (the driver's: into the generation)
        EXPECT(make(4) == VK_SUCCESS && g->compiled == 1 && compiles == 1);         // (none has it: compiled,
        EXPECT(compiled_with.load() != g->cache && compiled_with.load() != pcache);   // with a cache of its own,
        EXPECT(has(g->cache, 4) && !has(pcache, 4));                                // merged into the generation's,
        EXPECT(creates == creates0 + 1 && merges == merges0 + 1 && destroys == destroys0 + 1);   // and let go)
        constexpr unsigned ask = VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;
        EXPECT(make(4, ask) == VK_SUCCESS && make(5, ask) == VK_PIPELINE_COMPILE_REQUIRED && compiles == 1);
        // (a compile under way holds neither the generation nor its lock: an ask of it and another compile go on meanwhile)
        block_key = 30;
        std::thread maker([] { make(30); });
        EXPECT(wait_for([] { return blocked.load(); }));
        EXPECT(make(4, ask) == VK_SUCCESS && make(31) == VK_SUCCESS && has(g->cache, 31) && !has(g->cache, 30));
        release = true;
        maker.join();
        EXPECT(has(g->cache, 30) && g->compiled == 3);
        play_cache_save();
        EXPECT(file_keys(play_path(1)) == (std::set<uint64_t>{2, 4, 30, 31}) && keys_of(pcache) == std::set<uint64_t>{1});
    } else if (name == "unused") {
        // (pcache_files_unused, MoltenVK's: play still makes its pipelines into a generation, but a save writes no play file and
        // leaves the generation in place, in memory: no start reads one, and unread they would pile up)
        dev.policy.pcache_no_load = true;
        write_file(pcache_path, "FAKE", 4);
        pcache_init();   // (as a start does: the file left unread, nothing to be saved)
        EXPECT(pcache && pcache_files_unused() && pcache_no_save && cache_reads == 0 && keys_of(pcache).empty());
        play_cache_begin();
        PlayCache* g = play_cache.load();
        EXPECT(g && g->cache);
        EXPECT(make(60) == VK_SUCCESS && make(61) == VK_SUCCESS && has(g->cache, 60) && has(g->cache, 61));
        play_cache_save();
        EXPECT(!exists(play_path(1)) && play_cache.load() == g && destroys == 0 && play_seq == 0);
        EXPECT(make(60, VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT) == VK_SUCCESS && compiles == 2);   // (still there)
        play_cache_save();
        EXPECT(!exists(play_path(1)) && !exists(play_path(2)) && keys_of(pcache).empty());
        EXPECT(!pcache_saved_now() && file_keys(pcache_path) == std::set<uint64_t>{1});   // (the file as it was)
    } else if (name == "off" || name == "no-control") {
        if (name == "no-control") dev.vk13.pipelineCreationCacheControl = false;
        pcache = cache_of({});
        play_cache_begin();
        EXPECT(!play_cache.load());
        EXPECT(make(50) == VK_SUCCESS && has(pcache, 50));   // (into the one cache, as before)
        play_cache_save();
        EXPECT(!exists(play_path(1)));
    } else {
        EXPECT(false);
    }
    return 0;
}

static int run_case(const std::string& name) {
    pcache_dir = std::string(getenv("PLAY_DIR")) + "/";
    pcache_path = pcache_dir + "longshot_vk_pipelines.bin";
    return run(name);
}

TEST_CASE("the play caches") {
    const std::pair<const char*, std::vector<std::pair<const char*, const char*>>> cases[] = {
        {"route", {}}, {"save", {}}, {"retry", {}}, {"users", {}}, {"merge", {}}, {"merge-read-failed", {}}, {"merge-create-failed", {}},
        {"compact", {}}, {"compact-failed", {}}, {"off", {{"RX_VK_PLAY_CACHE", "0"}}}, {"no-control", {}},
        {"lock-users", {{"RX_VK_PCACHE_FETCH_LOCK", "1"}}}, {"no-save", {}}, {"no-save-periodic", {}}, {"load-default", {}},
        {"load-one", {{"RX_VK_PCACHE_LOAD", "1"}}}, {"load-default-play-off", {{"RX_VK_PLAY_CACHE", "0"}}},
        {"load-off", {{"RX_VK_PCACHE_LOAD", "0"}}}, {"load-off-word", {{"RX_VK_PCACHE_LOAD", "off"}}},
        {"load-off-play-on", {{"RX_VK_PCACHE_LOAD", "0"}, {"RX_VK_PLAY_CACHE", "1"}}},
        {"load-off-play-off", {{"RX_VK_PCACHE_LOAD", "0"}, {"RX_VK_PLAY_CACHE", "0"}}}};
    for (const auto& [name, env] : cases) {
        CAPTURE(name);
        TempDir dir;
        ScopedEnv d("PLAY_DIR", dir.path.string().c_str()), a("RX_VK_PLAY_CACHE", nullptr), b("RX_VK_PCACHE_LOAD", nullptr),
            c("RX_VK_PCACHE_FETCH_LOCK", nullptr);
        std::vector<std::unique_ptr<ScopedEnv>> set;
        for (const auto& [k, v] : env) set.push_back(std::make_unique<ScopedEnv>(k, v));
        const SelfRun r = run_self(name);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(run_case)

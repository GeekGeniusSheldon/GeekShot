// The pipeline cache's fetches and builds take turns on Intel (vk_draw.cpp PcacheFetch, PcacheUse, cut; Hookshot issue 999):
// Intel's Windows driver faults in vkGetPipelineCacheData while other threads build with the cache. XeSS's close saves
// through own_pipeline_cache_save, which gives up within its bound (shortened) when a build holds the cache.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include <shared_mutex>
typedef struct VkPipelineCache_T* VkPipelineCache;
bool env_on(const char* name) { const char* v = std::getenv(name); return v && std::strcmp(v, "0"); }
struct Policy { bool pcache_fetch_lock, compute_builds_serial; };
struct Dev { Policy policy; void* device; } dev{{env_on("RX_VK_PCACHE_FETCH_LOCK"), false}, nullptr};
#include "cut/pcache_fetch_lock.inc"
typedef int VkResult;
enum { VK_SUCCESS = 0 };
int data_calls = 0, files_published = 0;
std::function<void()> after_initial_size_query, after_file_allocated;
VkResult vkGetPipelineCacheData(void*, VkPipelineCache, size_t* n, void* data) {
    data_calls++;
    if (data) std::memset(data, 1, *n);
    else *n = 64;
    return VK_SUCCESS;
}
struct PipelineCacheFile {
    std::vector<char> bytes;
    static PipelineCacheFile writable(const std::string&, size_t n) {
        PipelineCacheFile file{std::vector<char>(n)};
        if (after_file_allocated) after_file_allocated();
        return file;
    }
    bool empty() const { return bytes.empty(); }
    char* data() { return bytes.data(); }
    bool publish(size_t) { return ++files_published, true; }
};
std::string cache_path(const char* name) {
    if (after_initial_size_query) after_initial_size_query();
    return name;
}
bool pcache_load_off() { return false; }
#include "cut/pcache_own_save.inc"

#define EXPECT(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
static void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static int run_case(const std::string& mode) {
    const bool lock_on = mode == "on";
    EXPECT(pcache_fetch_lock_on() == lock_on);
    VkPipelineCache cache = (VkPipelineCache)0x10;
    if (!lock_on) {   // (off: a fetch is had at once, a build holds nothing)
        PcacheUse use(cache);
        PcacheFetch fetch(kFetchPollMs, false);
        EXPECT(fetch.held());
        size_t saved = 0;
        EXPECT((own_pipeline_cache_save(cache, "own.bin", &saved, kFetchQueueMs, nullptr) && saved == 64 && files_published == 1));
        return 0;
    }
    std::atomic<int> stage{0};
    std::thread build([&] {
        PcacheUse use(cache);
        stage = 1;
        while (stage.load() < 2) sleep_ms(1);
        sleep_ms(50);
    });
    while (stage.load() < 1) sleep_ms(1);
    EXPECT(!pcache_fetch_mu.try_lock());   // (a build under way: the lock cannot be had alone)
    stage = 2;
    const auto t0 = std::chrono::steady_clock::now();
    std::atomic<bool> other_built{false};
    std::thread other;
    {
        PcacheFetch fetch(-1);   // (waits for the build)
        EXPECT(fetch.held());
        EXPECT(std::chrono::steady_clock::now() - t0 >= std::chrono::milliseconds(40));
        {
            PcacheFetch inner(-1);   // (a fetch inside a fetch on the same thread)
            EXPECT(inner.held());
            PcacheUse use(cache);    // (a build on the fetching thread does not wait for itself)
        }
        EXPECT(fetch.held());
        other = std::thread([&] { PcacheUse u(cache); other_built = true; });
        sleep_ms(30);
        EXPECT(!other_built.load());   // (another thread's build waits for the fetch)
    }
    other.join();
    EXPECT(other_built.load());
    build.join();
    {
        PcacheFetch fetch(kFetchPollMs, false);
        EXPECT(fetch.held());
    }
    {   // (a build longer than the background save's patience: put off, not stalled; queued with a bound: gives up too)
        // (the build lasts until both fetches gave up: kFetchPollMs is 200 ms here, the cut's)
        std::atomic<bool> go{false}, over{false};
        std::thread slow([&] { PcacheUse u(cache); go = true; while (!over.load()) sleep_ms(1); });
        while (!go.load()) sleep_ms(1);
        const bool polled = PcacheFetch(kFetchPollMs, false).held(), queued = PcacheFetch(100, true).held();
        over = true;
        slow.join();
        EXPECT(!polled);
        EXPECT(!queued);
    }
    const char* phases[] = {"initial size query", "file size query", "file data fetch"};
    for (int phase = 0; phase < 3; phase++) {
        std::atomic<bool> held{false}, done{false};
        std::thread stuck;
        const auto start_build = [&] {
            stuck = std::thread([&] {
                PcacheUse u(cache);
                const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                held = true;
                while (!done.load() && std::chrono::steady_clock::now() < until) sleep_ms(1);
            });
            while (!held.load()) sleep_ms(1);
        };
        if (phase == 0) start_build();
        if (phase == 1) after_initial_size_query = start_build;
        if (phase == 2) after_file_allocated = start_build;
        data_calls = 0;
        size_t saved = 32;
        const char* timeout = nullptr;
        const auto t1 = std::chrono::steady_clock::now();
        const bool wrote = own_pipeline_cache_save(cache, "own.bin", &saved, kFetchQueueMs, &timeout);
        const auto waited = std::chrono::steady_clock::now() - t1;
        after_initial_size_query = after_file_allocated = nullptr;
        done = true;
        EXPECT(stuck.joinable());
        stuck.join();
        EXPECT(waited < std::chrono::milliseconds(3000));
        EXPECT((timeout && !std::strcmp(timeout, phases[phase])));
        EXPECT((!wrote && saved == 32 && data_calls == phase && !files_published));
    }
    size_t saved = 32;
    EXPECT((own_pipeline_cache_save(cache, "own.bin", &saved, kFetchQueueMs, nullptr) && saved == 64 && files_published == 1));
    return 0;
}

TEST_CASE("fetches and builds take turns with the lock on; nothing is held with it off") {
    for (const char* mode : {"on", "off"}) {
        ScopedEnv lock("RX_VK_PCACHE_FETCH_LOCK", !std::strcmp(mode, "on") ? "1" : "0");
        const SelfRun r = run_self(mode);
        CHECK_MESSAGE(r.status == 0, mode, ": ", r.out);
    }
}

TEST_CASE("the lock is held around vkGetPipelineCacheData alone, never across play_cache_save") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string save = src_block(draw, "void pipeline_cache_save(bool force) {");
    for (const char* want : {"PcacheFetch lock(wait_ms, queue);", "if (!had)", "kFetchPutOffs", "if (serial_builds_on()) pcache_save_owed = true;",
                             "const bool queue = force || between ||", "if (force || between) save();"})
        CHECK_MESSAGE(src_has(save, want), want);
    CHECK(src_count(save, "vkGetPipelineCacheData") == 1);
    CHECK(src_count(save, "return put_off_now();") == 2);   // (a save put off says so)
    const std::string write = src_block(draw, "size_t play_file_write(");
    CHECK((src_count(write, "PcacheFetch fetch(wait_ms, queue);") == 2 && src_count(write, "vkGetPipelineCacheData") == 2));
    CHECK(src_has(src_block(draw, "bool pcache_saved_now() {"), "PcacheFetch fetch(-1);"));
    for (const char* fn : {"void pipeline_cache_close() {", "void pipeline_cache_save_play() {", "void play_cache_save("})
        CHECK_MESSAGE(!src_has(src_block(draw, fn), "PcacheFetch"), fn);
    CHECK(src_has(src_block(draw, "void pipeline_cache_close() {"), "play_cache_save(kFetchQueueMs)"));
    CHECK(src_has(src_block(draw, "void play_cache_save("), "const bool bounded = pcache_fetch_lock_on() && wait_ms >= 0;"));
    const std::string between = src_block(draw, "void pipeline_cache_between_builds() {");
    CHECK((src_has(between, "pcache_save_owed.exchange(false)") && src_has(between, "pcache_save_between = true;")));
    const std::string serial = src_block(read_repo_file("gpu/vk/vk_jobs.cpp"), "void jobs_push_serial(");
    CHECK(src_at(serial, "run_guarded(fn);") < src_at(serial, "pipeline_cache_between_builds"));
    CHECK(src_at(serial, "pipeline_cache_between_builds") < src_at(serial, "}).detach();"));
    CHECK(!src_has(draw, "guarded_compute(pcache,"));   // (every build with pcache holds it from a fetch)
    const std::string close = src_block(read_repo_file("gpu/vk/vk_xess.cpp"), "void xess_close() {");
    CHECK((src_has(close, "own_pipeline_cache_save(own_cache_handle") && src_has(close, "pipeline_cache_close_wait_ms(), &fetch_timeout")));
}

LS_SELF_MAIN(run_case)

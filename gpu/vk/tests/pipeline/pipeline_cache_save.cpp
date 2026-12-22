// vk_draw.cpp pipeline_cache_save (cut) with the driver's data and the file's calls faulted: allocation failures in the
// caller, the worker and the thread's start, bad API results, short writes; unchanged data not written again, in-play growth,
// a save between two serial builds, the file not read (issue 388). Each case a fresh child (detached workers).
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "std_all.h"
#include <condition_variable>
#include <exception>
#include <limits>
#include <new>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#else
[[maybe_unused]] constexpr int MOVEFILE_REPLACE_EXISTING = 1;
void Sleep(unsigned ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
#endif

thread_local bool fail_next_new = false;
std::atomic<int> allocation_failures{0};
void* operator new(std::size_t n) {
    if (fail_next_new) {
        fail_next_new = false;
        ++allocation_failures;
        throw std::bad_alloc();
    }
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
[[gnu::noinline]] void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }

using VkResult = int;
constexpr VkResult VK_SUCCESS = 0, VK_ERROR_UNKNOWN = -13;
#include <shared_mutex>
struct { int device = 1; } dev;
int pcache = 2;
// (vk_draw.cpp: a merge into pcache holds pcache_mu alone, and a save's reads of its data hold it shared where the worker caches
// are on, MoltenVK's, pcache_use_held; off here, as on every other driver)
std::shared_lock<std::shared_mutex> pcache_use_held() { return std::shared_lock<std::shared_mutex>(); }
std::string pcache_path;
std::atomic<int64_t> pcache_built_since_save{32};
std::atomic<std::size_t> pcache_saved_size{0};
bool pcache_no_save = false;   // (the file not read, RX_VK_PCACHE_LOAD=0 or pcache_load.h: pcache_init; the no-save case)
std::atomic<std::size_t> cache_size{64};
enum Fault { NONE, VECTOR_ALLOC, VECTOR_LENGTH, TMP_ALLOC, QUERY_FAIL, EMPTY, COPY_FAIL, COPY_INCOMPLETE, COPY_SHORT, COPY_OVERSIZE, SHORT_WRITE, BLOCK_COPY, REPLACE_FAIL };
std::atomic<Fault> fault{NONE};
std::atomic<int> queries{0}, copies{0}, writes{0}, replacements{0}, save_errors{0}, start_errors{0};
std::atomic<bool> copy_blocked{false}, allow_copy{false}, allow_entrants{false};
std::atomic<int> in_flight{0}, max_in_flight{0};
std::atomic<int> claim_failed{0};   // (a caller's failed initial exchange, acknowledged before the worker is released)
std::atomic<bool> hold_entrants{false};
std::atomic<int> entrants_in{0};
// The claim-contention case wraps the cut function's busy flag in this stand-in, whose load() joins a two-thread
// condition_variable barrier the moment it observes false, so the waiters read false in lock-step at the claim
// boundary. exchange() is the atomic claim (the fix) and never joins, so only one waiter enters there.
std::atomic<bool> barrier_armed{false};
int barrier_count{0};  // 0 = nobody at the barrier; 1 = one waiter holding; 2 = both arrived, release.
std::mutex barrier_mutex;
std::condition_variable barrier_cv;
thread_local bool claimed = false;   // (per-caller, set on its failed initial exchange so the wait loop does not re-count it)
struct ClaimBarrierAtomic {
    std::atomic<bool> value{false};
    ClaimBarrierAtomic() = default;
    explicit ClaimBarrierAtomic(bool v) : value{v} {}
    bool load() const {
        const bool v = value.load();
        if (!v && barrier_armed.load()) {
            std::unique_lock<std::mutex> lock(barrier_mutex);
            const int now = ++barrier_count;
            if (now < 2) {
                barrier_cv.wait(lock, [&] { return barrier_count == 0; });
            } else {
                barrier_count = 0;
                barrier_cv.notify_all();
            }
        }
        return v;
    }
    bool exchange(bool v) {
        const bool prev = value.exchange(v);
        if (prev && !claimed) {   // (the caller's failed initial exchange, acknowledged before the worker is released)
            claimed = true;
            ++claim_failed;
        }
        return prev;
    }
    void store(bool v) { value.store(v); }
    void operator=(bool v) { value.store(v); }
    operator bool() const { return value.load(); }
};
#define EXPECT(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

void logf(const char* fmt, ...) {
    char line[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    std::fprintf(stderr, "%s\n", line);
    if (std::strstr(line, "pipeline cache save failed:")) ++save_errors;
    if (std::strstr(line, "could not start pipeline cache save:")) ++start_errors;
}

VkResult vkGetPipelineCacheData(int device, int cache, std::size_t* n, void* data) {
    if (device != dev.device || cache != pcache) std::abort();
    if (!data) {
        ++queries;
        if (fault == QUERY_FAIL) return VK_ERROR_UNKNOWN;
        *n = fault == VECTOR_LENGTH ? (std::numeric_limits<std::size_t>::max)() : fault == EMPTY ? 0 : cache_size.load();
        if (fault == VECTOR_ALLOC) fail_next_new = true;
        if (fault == TMP_ALLOC) fail_next_new = true;
    } else {
        ++copies;
        if (fault == COPY_FAIL) return VK_ERROR_UNKNOWN;
        if (fault == COPY_INCOMPLETE) return 5; // VK_INCOMPLETE: bytes must never be published.
        {
            int now = ++in_flight;
            int prev = max_in_flight.load();
            while (now > prev && !max_in_flight.compare_exchange_weak(prev, now)) {}
        }
        if (hold_entrants.load()) {
            ++entrants_in;
            while (!allow_entrants.load()) Sleep(1);
            --entrants_in;
        }
        if (fault == BLOCK_COPY) {
            copy_blocked = true;
            while (!allow_copy.load()) Sleep(1);
        }
        std::memset(data, 'N', *n);
        if (fault == COPY_SHORT) --*n;
        if (fault == COPY_OVERSIZE) ++*n;
        --in_flight;
    }
    return VK_SUCCESS;
}

std::atomic<int> play_saves{0};
void play_cache_save(int = -1, bool = true) { ++play_saves; }
std::atomic<bool> in_play{false};
bool play_cache_in_use() { return in_play.load(); }

#ifdef _WIN32   // (the file's flush and replace counted, and faulted)
static BOOL cache_flush(LPCVOID data, SIZE_T n) {
    ++writes; if (fault == SHORT_WRITE) return FALSE;
    return FlushViewOfFile(data, n);
}
static BOOL cache_replace(LPCWSTR from, LPCWSTR to, DWORD flags) {
    ++replacements; if (fault == REPLACE_FAIL) return FALSE;
    return MoveFileExW(from, to, flags);
}
#define FlushViewOfFile cache_flush
#define MoveFileExW cache_replace
#else
#include <sys/mman.h>
static int cache_flush(void* data, size_t n, int flags) {
    ++writes; if (fault == SHORT_WRITE) return -1;
    return msync(data, n, flags);
}
static int cache_replace(const char* from, const char* to) {
    ++replacements; if (fault == REPLACE_FAIL) return -1;
    return rename(from, to);
}
#define msync cache_flush
#define rename cache_replace
#endif
#include "gpu/vk/pipeline_cache_file.h"
using mkwvk::PipelineCacheFile;
#ifdef _WIN32
#undef FlushViewOfFile
#undef MoveFileExW
#else
#undef msync
#undef rename
#endif
constexpr int kFetchPollMs = 2000, kFetchPutOffs = 3, kFetchQueueMs = 10000;
struct PcacheFetch {
    explicit PcacheFetch(int, bool = true) {}
    bool held() const { return true; }
};
thread_local bool pcache_save_between = false;
std::atomic<bool> pcache_save_owed{false};
bool serial_builds_on() { return false; }
[[maybe_unused]] static void helper_thread_start() {}   // (vk_texture.cpp: registers a thread made inside a ReplayPin on Linux)
#include "gpu/vk/precompile_save.h"
thread_local precompile_save::Outcome pcache_save_outcome;
using SaveOutcome = precompile_save::Outcome;
#include "settings_stand_in.h"   // (settings_start(): the play save's growth, play_save_start_mb)
#include "cut/pcache_save_claim.inc"   // (its busy flag is ClaimBarrierAtomic: the claim-contention case arms its barrier)
bool wait_until(const std::atomic<int>& n, int target) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (n.load() < target && std::chrono::steady_clock::now() < end) Sleep(1);
    return n.load() >= target;
}
bool old_file() {
    FILE* f = std::fopen(pcache_path.c_str(), "rb");
    if (!f) return false;
    char data[4]{};
    const auto n = std::fread(data, 1, sizeof data, f);
    std::fclose(f);
    return n == 3 && std::memcmp(data, "old", 3) == 0;
}
bool new_file() {
    FILE* f = std::fopen(pcache_path.c_str(), "rb");
    if (!f) return false;
    char data[257]{};
    const auto n = std::fread(data, 1, sizeof data, f);
    std::fclose(f);
    if (n != cache_size) return false;
    for (std::size_t i = 0; i < n; ++i) if (data[i] != 'N') return false;
    return true;
}

static int run(const std::string& name) {
    if (name == "success") {
        pcache_built_since_save = 31;
        pipeline_cache_save(false);
        EXPECT(queries == 0 && old_file());
        pcache_built_since_save = 32;
        pipeline_cache_save(false);
        EXPECT(wait_until(copies, 1));
        cache_size = 96;  // Pipelines taken in meanwhile: the forced save has new data to write.
        pipeline_cache_save(true);  // Wait for the worker, then preserve the existing forced-save behavior.
        EXPECT(queries == 2 && writes == 2 && replacements == 2 && new_file());
        EXPECT(save_errors == 0 && start_errors == 0);
        pcache = 0;
        pipeline_cache_save(true);
        EXPECT(queries == 2);
    } else if (name == "force-vector" || name == "async-vector" || name == "force-length" ||
               name == "force-string" || name == "async-string") {
        fault = name == "force-length" ? VECTOR_LENGTH : name.find("string") != std::string::npos ? TMP_ALLOC : VECTOR_ALLOC;
        const bool async = name.starts_with("async");
        pipeline_cache_save(!async);
        if (fault != VECTOR_LENGTH) EXPECT(wait_until(save_errors, 1));
        else EXPECT(save_errors == 0);
        EXPECT(wait_until(play_saves, 1));  // The play part all the same.
        EXPECT(old_file() && replacements == 0 && start_errors == 0);
        EXPECT(allocation_failures == (fault == VECTOR_LENGTH ? 0 : 1));
        fault = NONE;
        pipeline_cache_save(true);
        EXPECT(new_file() && replacements == 1 && queries == 2);  // No stuck busy flag after the failure.
    } else if (name == "thread-start") {
        fail_next_new = true;
        pipeline_cache_save(false);  // The real std::thread's state allocation, before it can run the worker.
        EXPECT(!fail_next_new && allocation_failures == 1 && start_errors == 1 && save_errors == 0);
        EXPECT(queries == 0 && old_file());
        pipeline_cache_save(true);
        EXPECT(new_file() && queries == 1 && replacements == 1);
    } else if (name == "api-results") {
        for (Fault f : {QUERY_FAIL, EMPTY, COPY_FAIL, COPY_INCOMPLETE, COPY_OVERSIZE}) {
            fault = f;
            pipeline_cache_save(true);
            EXPECT(old_file() && replacements == 0 && save_errors == 0 && start_errors == 0);
            EXPECT(pcache_save_outcome.what == SaveOutcome::kFetchFailed || pcache_save_outcome.what == SaveOutcome::kWriteFailed);
        }
        fault = NONE;
        pipeline_cache_save(true);
        EXPECT(new_file() && replacements == 1);
        EXPECT(pcache_save_outcome.what == SaveOutcome::kWritten && pcache_save_outcome.bytes == cache_size);
    } else if (name == "actual-size") {
        fault = COPY_SHORT;
        pipeline_cache_save(true);
        EXPECT(pcache_saved_size == cache_size - 1);
        FILE* f = std::fopen(pcache_path.c_str(), "rb"); EXPECT(f);
        EXPECT(std::fseek(f, 0, SEEK_END) == 0);
        EXPECT(std::ftell(f) == (long)(cache_size - 1)); std::fclose(f);
        fault = NONE;
        pipeline_cache_save(true);
        EXPECT(new_file() && pcache_saved_size == cache_size && replacements == 2);
    } else if (name == "short-write") {
        fault = SHORT_WRITE;
        pipeline_cache_save(true);
        EXPECT(writes == 1 && replacements == 0 && old_file());
        fault = NONE;
        pipeline_cache_save(true);
        EXPECT(new_file() && replacements == 1);
    } else if (name == "forced-wait") {
        fault = BLOCK_COPY;
        pipeline_cache_save(false);
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!copy_blocked.load() && std::chrono::steady_clock::now() < end) Sleep(1);
        EXPECT(copy_blocked);
        std::atomic<bool> started{false}, finished{false};
        std::thread waiter([&] { started = true; pipeline_cache_save(true); finished = true; });
        while (!started.load()) Sleep(1);
        Sleep(20);
        const bool waited = !finished.load() && queries == 1;
        cache_size = 96;  // Taken in while the first save copied: the waiter has new data to write.
        allow_copy = true;
        waiter.join();
        EXPECT(waited && finished && queries == 2 && replacements == 2 && new_file());
    } else if (name == "refresh") {
        cache_size = 3;   // "old" on disk, "NNN" in the driver
        pcache_saved_size = 3;
        pipeline_cache_save(true);
        EXPECT(old_file() && pcache_save_outcome.what == SaveOutcome::kSame);
        pcache_saved_size = 0;   // the refresh knows it added a variant
        pipeline_cache_save(true);
        EXPECT(new_file() && replacements == 1 && pcache_save_outcome.what == SaveOutcome::kWritten);
        pipeline_cache_save(true);
        EXPECT(replacements == 1 && pcache_save_outcome.what == SaveOutcome::kSame);
    } else if (name == "unchanged") {
        pcache_saved_size = 64;  // As pcache_init leaves it: the driver's size for the data read from the file.
        pipeline_cache_save(true);  // At exit, nothing taken in.
        EXPECT(queries == 1 && copies == 0 && writes == 0 && old_file());
        EXPECT(pcache_save_outcome.what == SaveOutcome::kSame && pcache_save_outcome.bytes == 64);
        EXPECT(play_saves == 1);  // What play made is saved apart, the cache unchanged or not.
        pcache_built_since_save = 32;  // In play: the precompile's pipelines, all found in the cache, still count.
        pipeline_cache_save(false);
        EXPECT(wait_until(queries, 2));
        pipeline_cache_save(true);  // After the worker.
        EXPECT(queries == 3 && copies == 0 && writes == 0 && replacements == 0 && old_file());
        cache_size = 96;
        for (Fault f : {SHORT_WRITE, REPLACE_FAIL}) {  // Not in place: tried again at the next save.
            fault = f;
            pipeline_cache_save(true);
            EXPECT(old_file() && pcache_saved_size == 64);
            EXPECT(pcache_save_outcome.what == SaveOutcome::kWriteFailed && !pcache_save_outcome.detail.empty());
        }
        fault = NONE;
        pipeline_cache_save(true);
        EXPECT(queries == 6 && copies == 3 && writes == 3 && replacements == 2 && new_file() && pcache_saved_size == 96);
        pipeline_cache_save(true);  // Written: nothing new since.
        EXPECT(queries == 7 && copies == 3 && writes == 3 && replacements == 2 && new_file());
        cache_size = 80;  // A different size of any kind is data the file lacks.
        pipeline_cache_save(true);
        EXPECT(copies == 4 && replacements == 3 && new_file());
        EXPECT(save_errors == 0 && start_errors == 0 && play_saves == 8);
    } else if (name == "between") {
        pcache_built_since_save = 3;
        pcache_save_between = true;
        pipeline_cache_save(false);
        pcache_save_between = false;
        EXPECT(queries == 1 && copies == 1 && replacements == 1 && new_file() && play_saves == 1);
        EXPECT(save_errors == 0 && start_errors == 0 && !pcache_save_owed.load());
    } else if (name == "between-busy") {
        fault = BLOCK_COPY;
        pipeline_cache_save(false);
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!copy_blocked.load() && std::chrono::steady_clock::now() < end) Sleep(1);
        EXPECT(copy_blocked);
        pcache_built_since_save = 5;
        pcache_save_between = true;
        pipeline_cache_save(false);
        pcache_save_between = false;
        EXPECT(pcache_save_owed.load() && pcache_built_since_save == 5 && queries == 1);
        allow_copy = true;
        EXPECT(wait_until(replacements, 1) && wait_until(play_saves, 1));
    } else if (name == "in-play") {
        pcache_saved_size = 64;
        cache_size = 96;
        in_play = true;
        pcache_built_since_save = 32;
        pipeline_cache_save(false);
        EXPECT(wait_until(play_saves, 1));
        EXPECT(copies == 0 && writes == 0 && replacements == 0);
        pipeline_cache_save(true);  // Waits for the worker; a forced save (Restart now) writes it once.
        EXPECT(play_saves == 2 && copies == 1 && writes == 1 && replacements == 1 && new_file() && pcache_saved_size == 96);
        cache_size = 96 + (64u << 20);
        pcache_built_since_save = 32;
        pipeline_cache_save(false);
        EXPECT(wait_until(play_saves, 3));
        pipeline_cache_save(true);
        EXPECT(copies == 2 && writes == 2 && replacements == 2 && pcache_saved_size == 96 + (64u << 20));
        EXPECT(save_errors == 0 && start_errors == 0);
    } else if (name == "no-save") {
        pcache_no_save = true;
        pcache_built_since_save = 31;
        pipeline_cache_save(false);
        Sleep(20);
        EXPECT(play_saves == 0);  // Under the threshold: nothing.
        pcache_built_since_save = 32;
        pipeline_cache_save(false);
        EXPECT(wait_until(play_saves, 1));
        pipeline_cache_save(true);  // After the worker.
        EXPECT(play_saves == 2 && queries == 0 && copies == 0 && writes == 0 && replacements == 0 && old_file());
        EXPECT(save_errors == 0 && start_errors == 0);
    } else if (name == "claim-contention") {
        // The old split claim: a forced save that finds a save under way spun on busy.load() and then set busy = true,
        // two separate steps. Two forced callers spinning there can both read busy false before either sets it, so both
        // enter while the first save is still going and two save bodies run at once. The fix claims with busy.exchange(true),
        // so only one waiter enters. The busy flag is ClaimBarrierAtomic (the cut substitutes it): its load() joins a
        // two-thread barrier on observing false, so in the split claim the waiters read false in lock-step and enter
        // together, while the fix's exchange never joins and lets only one in. The background save is held in the copy
        // stub (BLOCK_COPY); the copy stub holds the entrants (hold_entrants) and counts the save bodies in flight
        // (in_flight), so a double entry piles up and shows as max_in_flight > 1.
        // Each caller's failed initial exchange is acknowledged by the stand-in before the worker is released, so
        // both callers have attempted the claim when the worker is released. The overlap is caught by the
        // final max_in_flight check: in the split claim both save bodies pile up in the copy stub at once,
        // so max_in_flight reaches 2; the fix serializes the entrants, so it stays at 1.
        pcache_built_since_save = 32;
        fault = BLOCK_COPY;
        pipeline_cache_save(false);  // Detached worker: holds busy, reaches the copy stub.
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!copy_blocked.load() && std::chrono::steady_clock::now() < end) Sleep(1);
        EXPECT(copy_blocked);
        cache_size = 96;  // New data: every save body writes, so each reaches the copy stub.
        hold_entrants = true;  // The entrants pile up in the copy stub while the worker still holds busy.
        barrier_armed = true;
        barrier_count = 0;
        claim_failed = 0;
        std::atomic<bool> a_finished{false}, b_finished{false};
        std::thread a([&] { pipeline_cache_save(true); a_finished = true; });
        std::thread b([&] { pipeline_cache_save(true); b_finished = true; });
        // Wait for both callers to acknowledge their failed initial exchange before releasing the worker.
        while (claim_failed.load() < 2 && std::chrono::steady_clock::now() < end) Sleep(1);
        EXPECT(claim_failed.load() >= 2);
        // Release the worker: it finishes, and its Done drops busy=false. In the split claim the waiters read false
        // in lock-step (the barrier) and enter together, piling up in the copy stub (hold_entrants holds them); the
        // fix lets only one in, so the pile-up never reaches two.
        allow_copy = true;  // The worker finishes, and its Done drops busy=false.
        // In the split claim the waiters read false in lock-step (the barrier) and pile up in the copy
        // stub (hold_entrants holds them): wait for two bodies in flight. The fix serializes the entrants,
        // so the wait times out and the pile-up never forms.
        const auto settle = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        while (entrants_in.load() < 2 && std::chrono::steady_clock::now() < settle) Sleep(1);
        allow_entrants = true;  // Release the entrants: they finish the save body.
        a.join();
        b.join();
        EXPECT(a_finished && b_finished);
        EXPECT(max_in_flight <= 1);  // The save bodies never overlap: the split claim is caught here.
        EXPECT(queries >= 3 && replacements >= 1 && new_file());
        EXPECT(save_errors == 0 && start_errors == 0);
    } else {
        EXPECT(false);
    }
    return 0;
}

static int run_case(const std::string& name) {
    std::set_terminate([] { std::fputs("uncaught worker exception\n", stderr); std::_Exit(86); });
    pcache_path = std::string(getenv("SAVE_DIR")) + "/authored-pipeline-cache-with-a-path-longer-than-small-string-storage.bin";
    FILE* f = std::fopen(pcache_path.c_str(), "wb");
    if (!f) return 2;
    std::fwrite("old", 1, 3, f);
    std::fclose(f);
    try {
        return run(name);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "uncaught caller exception: %s\n", e.what());
        return 87;
    }
}

TEST_CASE("the save under faults") {
    for (const char* name : {"success", "force-vector", "async-vector", "force-length", "force-string", "async-string", "thread-start",
                             "api-results", "actual-size", "short-write", "forced-wait", "unchanged", "in-play", "between",
                             "between-busy", "refresh", "no-save", "claim-contention"}) {
        CAPTURE(name);
        TempDir dir;
        ScopedEnv env("SAVE_DIR", dir.path.string().c_str());
        CHECK(run_self(name).status == 0);
    }
}

LS_SELF_MAIN(run_case)

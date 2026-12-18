// The render thread's fences per queue (vk_replay.cpp fence_q, async_wait_whole and map_recording, cut; gpu/vk/queue_fences.h): the
// game's main thread waits for the frame before, then signals the event the presentation queue's submission is stopped at. Its
// wait must not need that submission, or the two wait for each other until queue_hold_ms.
#include "check.h"
#include "std_all.h"
#include <condition_variable>
#include <set>
#include <thread>
#include "gpu/vk/queue_fences.h"

using mkwvk::QueueFences;
struct Recording { uint64_t value = 0, part = 0; };
std::mutex rec_map_mu;
std::condition_variable rec_map_cv;
std::map<uint64_t, uint64_t> value_rec, part_rec;
std::set<uint64_t> value_whole;
std::vector<uint64_t> rec_open_values;
static std::atomic<uint64_t> timeline_at{0};   // (the main timeline: as far as nothing older is stopped)
static uint64_t completed() { return timeline_at.load(); }
static void note(const Recording& r, uint64_t seq) {
#include "cut/value_rec_map.inc"
    ;
    map_recording();
}

static uint64_t time_left(uint64_t timeout_ns, uint64_t spent) {
    return timeout_ns == UINT64_MAX ? timeout_ns : spent < timeout_ns ? timeout_ns - spent : 0;
}
static QueueFences& async_fences() { static QueueFences f; return f; }
static bool async_queue_fences_on() { return true; }
#include "cut/async_wait_whole.inc"

// (the recordings' timeline and batch flush: real queue_flush_for + wait_rec_seq + wait_recorded cut from vk_replay.cpp)
enum VkResult { VK_SUCCESS = 0, VK_TIMEOUT = 2, VK_ERROR_DEVICE_LOST = -4 };
enum VkStructureType { VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO = 1 };
enum { FR_WAIT = 2 };
using VkDevice = int;
using VkSemaphore = int;
struct VkSemaphoreWaitInfo {
    VkStructureType sType;
    const void* pNext = nullptr;
    uint32_t flags = 0;
    uint32_t semaphoreCount = 0;
    const VkSemaphore* pSemaphores = nullptr;
    const uint64_t* pValues = nullptr;
};
struct TestMutex {
    std::mutex mu;
    int fail_try_once = 0;      // simulate initial contention so retry loop runs
    int acquire_delay_ms = 0;   // simulate a late retry wakeup that acquires the lock past settle_ns
    void lock() { mu.lock(); }
    void unlock() { mu.unlock(); }
    bool try_lock() {
        if (fail_try_once > 0) {
            fail_try_once--;
            return false;
        }
        if (acquire_delay_ms > 0) {
            const int d = acquire_delay_ms;
            acquire_delay_ms = 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(d));
        }
        return mu.try_lock();
    }
};
struct { VkDevice device = 1; TestMutex present_mu; } dev;
static VkSemaphore rec_timeline = 1;
// (RX_VK_ASYNC_DLSS off: no recording goes past a held tail)
static const VkSemaphore& rec_done_semaphore(uint64_t) { return rec_timeline; }
static std::atomic<bool> pend_held{false};
struct { std::vector<int> cbs; } pend;
static int flush_reason = 0;
static std::atomic<int> batch_flushes{0};
static void queue_flush_locked() {
    pend.cbs.clear();
    pend_held.store(false, std::memory_order_release);
    batch_flushes.fetch_add(1, std::memory_order_relaxed);
}
namespace rec {
enum Bound { B_QUEUE_LOCK };
static bool settle_parts(Bound, uint64_t) { return true; }
struct Settled { Settled() {} ~Settled() {} };
}  // namespace rec
#include "cut/async_queue_flush_for.inc"

static thread_local VkResult wait_rec_result = VK_SUCCESS;
static std::atomic<uint64_t> gpu_seq{0};
static std::atomic<uint64_t> last_wait_timeout_ns{UINT64_MAX};
static bool gpu_lost = false;
static int lost_said = 0;
static void device_lost() { lost_said++; }
static int fps_gpu_wait_kind() { return 0; }
struct FpsWait { explicit FpsWait(int) {} ~FpsWait() {} };
static bool wait_seq_submitted(uint64_t, uint64_t&) { return true; }
static void wait_lost(const char*, uint64_t) {}
#if defined(__APPLE__)
static VkResult wait_lost(VkResult r, const char*, uint64_t) { return r; }
#endif
static VkResult vkGetSemaphoreCounterValue(VkDevice, VkSemaphore, uint64_t* v) {
    if (gpu_lost) return VK_ERROR_DEVICE_LOST;
    *v = gpu_seq.load(std::memory_order_acquire);
    return VK_SUCCESS;
}
static VkResult vkWaitSemaphores(VkDevice, const VkSemaphoreWaitInfo* wi, uint64_t timeout_ns) {
    last_wait_timeout_ns.store(timeout_ns, std::memory_order_release);
    const uint64_t seq = wi->pValues[0];
    const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(std::min<uint64_t>(timeout_ns, 2000000000ull));
    while (!gpu_lost && gpu_seq.load(std::memory_order_acquire) < seq && std::chrono::steady_clock::now() < end)
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    if (gpu_lost) return VK_ERROR_DEVICE_LOST;
    return gpu_seq.load(std::memory_order_acquire) >= seq ? VK_SUCCESS : VK_TIMEOUT;
}
#include "cut/async_wait_rec_seq.inc"
constexpr int kOldWait = -2;   // (not answered here: the main timeline's wait)
static int game_wait(uint64_t f, uint64_t timeout_ns) {
#include "cut/async_fence_wait.inc"
    return kOldWait;
}

static uint64_t newest = 0;
static uint64_t fence() { return newest; }
static bool async_on() { return true; }
static bool sync_waits_on() { return false; }
static bool per_queue_fences_off() { return false; }
static std::mutex sync_order_mu;
static std::unordered_map<uint64_t, uint64_t> q_last;
#include "cut/async_fence_q.inc"

constexpr uint64_t kScene = 0x1000, kPresentation = 0x2000, kMs = 1000000;
static uint64_t submit(uint64_t queue) {
    async_fences().submitted(queue, ++newest, completed);
    return newest;
}
static void whole(uint64_t value, uint64_t seq) {
    rec_open_values.push_back(value);
    note({value}, seq);
}

TEST_CASE("the main thread's wait for the scene queue does not need the presentation work its own signal lets on") {
    const uint64_t before = submit(kScene);
    whole(before, 1);
    timeline_at = before;
    const uint64_t presentation = submit(kPresentation);   // (stopped at its wait: its first piece recorded and mapped)
    note({presentation}, 2);
    const uint64_t scene = submit(kScene);
    whole(scene, 3);
    const uint64_t late = submit(kPresentation);   // (handed over before the main thread takes its fence, as another thread may)
    const uint64_t f = fence_q(kScene);
    CHECK(f == scene);
    CHECK(f != late);
    CHECK(completed() < f);   // (the main timeline cannot pass it)
    REQUIRE(async_wait_whole(f, 20 * kMs));
    CHECK_FALSE(async_wait_whole(presentation, 5 * kMs));   // (a wait for the stopped one does wait)
    CHECK_FALSE(async_wait_whole(presentation, 0));         // (and a poll says not yet)
    std::thread main_thread([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        std::lock_guard lk(sync_order_mu);   // (the signal's job: the stopped one goes on)
        whole(presentation, 4);
    });
    const bool on = async_wait_whole(presentation, 5000 * kMs);   // (bounded: a wait that never ends is this test's to report)
    main_thread.join();
    CHECK(on);
    CHECK(value_rec[presentation] == 4);   // (and then for the recording that finished it, not its first piece's)
}

TEST_CASE("fences of a queue with nothing handed over, of no queue, and values kept") {
    CHECK(fence_q(0x3000) == newest);   // (as before: everything so far)
    CHECK(fence_q(0) == newest);
    QueueFences q;
    const auto done = [] { return uint64_t{5}; };
    q.submitted(0, 1, done);   // (no queue: not known, the old wait)
    CHECK_FALSE(q.known(1));
    for (uint64_t v = 2; v < 2 + QueueFences::kKept + 10; v++) q.submitted(kScene, v, done);
    CHECK_FALSE(q.known(2));
    CHECK_FALSE(q.known(5));
    CHECK(q.known(6));   // (not finished: kept)
    CHECK(q.known(2 + QueueFences::kKept + 9));
    CHECK(q.last(kScene) == 2 + QueueFences::kKept + 9);
    CHECK(q.last(kPresentation) == 0);
    CHECK_FALSE(q.known(1u << 30));   // (a present's value)
}

TEST_CASE("the game's wait: recorded is not done, done is, and a lost device is said") {
    gpu_seq = 0;
    const uint64_t f = submit(kScene);
    CHECK(game_wait(f, 0) == 0);          // (not recorded yet: a poll)
    CHECK(game_wait(f, 5 * kMs) == 0);
    whole(f, 100);
    CHECK(game_wait(f, 5 * kMs) == 0);    // (recorded whole, the GPU not there)
    gpu_seq = 99;
    CHECK(game_wait(f, 0) == 0);
    gpu_seq = 100;
    REQUIRE(game_wait(f, 0) == 1);
    CHECK(game_wait(f, UINT64_MAX) == 1);
    CHECK(game_wait(newest + 1, 0) == kOldWait);   // (a present's value)
    CHECK(lost_said == 0);
    gpu_lost = true;
    CHECK(game_wait(f, 5 * kMs) == 0);
    CHECK(lost_said == 1);
    gpu_lost = false;
}

TEST_CASE("a submission not finished is never forgotten, however many come after it") {
    const uint64_t f = submit(kPresentation);
    note({f}, 1);   // (stopped: its first piece recorded, and done on the GPU)
    gpu_seq = 1000;
    for (size_t i = 0; i < QueueFences::kKept + 10; i++) submit(kScene);
    CHECK(async_fences().known(f));
    CHECK(game_wait(f, 5 * kMs) == 0);   // (its tail is not)
    whole(f, 1001);
    CHECK(game_wait(f, 5 * kMs) == 0);
    gpu_seq = 1001;
    CHECK(game_wait(f, 5 * kMs) == 1);
    timeline_at = newest;   // (passed: dropped at the next submission)
    const uint64_t next = submit(kScene);
    CHECK_FALSE(async_fences().known(f));
    CHECK(async_fences().known(next));
}

TEST_CASE("F17: zero-timeout poll never blocks on dev.present_mu and timed wait deducts flush time") {
    gpu_seq = 0;
    gpu_lost = false;
    batch_flushes = 0;
    const uint64_t f = submit(kScene);
    whole(f, 500);
    // Hold dev.present_mu with a pending batch (simulating a present holding the queue lock while a recording sits in pend)
    pend.cbs = {1};
    pend_held.store(true, std::memory_order_release);
    {
        std::atomic<bool> holder_locked{false}, release_holder{false};
        std::thread presenter([&] {
            std::lock_guard lk(dev.present_mu);
            holder_locked.store(true, std::memory_order_release);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
            while (!release_holder.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        });
        while (!holder_locked.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        // 1) Zero-timeout poll MUST return 0 immediately without blocking on dev.present_mu
        const auto t0 = std::chrono::steady_clock::now();
        const int poll_res = game_wait(f, 0);
        const auto poll_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        release_holder.store(true, std::memory_order_release);
        presenter.join();
        CHECK(poll_res == 0);
        CHECK_MESSAGE(poll_ms < 50.0, "zero-timeout poll blocked on dev.present_mu");
        CHECK(batch_flushes.load() == 0);
    }
    // 2) Timed wait while dev.present_mu is held for ~40 ms deducts flush wait time from remaining budget passed to vkWaitSemaphores
    pend.cbs = {1};
    pend_held.store(true, std::memory_order_release);
    last_wait_timeout_ns.store(UINT64_MAX, std::memory_order_release);
    {
        std::atomic<bool> holder_locked{false};
        std::thread presenter([&] {
            std::lock_guard lk(dev.present_mu);
            holder_locked.store(true, std::memory_order_release);
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
        });
        while (!holder_locked.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        const uint64_t budget_ns = 120 * kMs;
        const int timed_res = game_wait(f, budget_ns);
        presenter.join();
        CHECK(timed_res == 0);
        CHECK(batch_flushes.load() == 1);
        CHECK(flush_reason == FR_WAIT);
        CHECK_MESSAGE(last_wait_timeout_ns.load(std::memory_order_acquire) <= 95 * kMs,
                      "timed wait did not deduct dev.present_mu flush wait time from vkWaitSemaphores timeout");
    }
    // 3) Finite wait while dev.present_mu is held LONGER than budget returns within budget instead of blocking on the lock
    pend.cbs = {1};
    pend_held.store(true, std::memory_order_release);
    last_wait_timeout_ns.store(UINT64_MAX, std::memory_order_release);
    {
        std::atomic<bool> holder_locked{false}, release_holder{false};
        std::thread presenter([&] {
            std::lock_guard lk(dev.present_mu);
            holder_locked.store(true, std::memory_order_release);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
            while (!release_holder.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        });
        while (!holder_locked.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        const auto t0 = std::chrono::steady_clock::now();
        const int short_res = game_wait(f, 15 * kMs);
        const auto short_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        release_holder.store(true, std::memory_order_release);
        presenter.join();
        CHECK(short_res == 0);
        CHECK_MESSAGE(short_ms < 80.0, "finite wait overran its timeout blocking on dev.present_mu");
        CHECK(batch_flushes.load() == 1);
        CHECK(last_wait_timeout_ns.load(std::memory_order_acquire) == 0);
    }
    // 4) F20: if a finite retry wakes up past its deadline right after dev.present_mu unlocks, do not flush after expiry
    pend.cbs = {1};
    pend_held.store(true, std::memory_order_release);
    last_wait_timeout_ns.store(UINT64_MAX, std::memory_order_release);
    dev.present_mu.fail_try_once = 1;
    dev.present_mu.acquire_delay_ms = 25;
    {
        const int before_flushes = batch_flushes.load();
        const int late_res = game_wait(f, 10 * kMs);
        CHECK(late_res == 0);
        CHECK_MESSAGE(batch_flushes.load() == before_flushes,
                      "expired finite wait flushed pending batch after acquiring dev.present_mu past its deadline");
        CHECK(pend_held.load(std::memory_order_acquire));
        CHECK(last_wait_timeout_ns.load(std::memory_order_acquire) == 0);
    }
    pend.cbs.clear();
    pend_held.store(false, std::memory_order_release);
}

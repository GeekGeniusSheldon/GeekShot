// rx_nvn_invalidate (host/rx_backend.c) gives up the caller's virtual core around the renderer's call and takes it back after
// the renderer's lock unwound (hos_thread.c away/back, cut): a producer that needs the core runs meanwhile; the quick look
// keeps it. Each case a fresh process (self_run.h).
#include "self_run.h"
#define _Static_assert static_assert
#include "gpu/vk/vk_api.h"
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#define EXPECT(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using namespace std::chrono_literals;

struct HosThread {
    int vc_held = 0, vc_escaped = 0, releases = 0, takes = 0; bool returning_caller = false;
    int64_t away_at = 0, blocked_total = 0;   // (the frame trace's blocked time, host/hos_thread.c)
};
static volatile int hos_fps_timing;   // (the FPS counter's Breakdown off: away/back take no times)
static int64_t hos_now_ns() { return 0; }
static thread_local HosThread* cur;
static thread_local bool callback_active;
static std::mutex lease_mu, renderer_mu;
static std::condition_variable lease_cv, progress_cv;
static HosThread* owner;
static bool enabled = true, producer_queued, producer_done;
static bool require_no_lease = true, need_producer;
static int vulkan_calls, fallback_calls;
static uint64_t want_gpu = 0x123456789abULL, want_size = 0x100002345ULL;
static const MkwVkRenderer* vk;

static int hos_vcores_on() { return enabled; }
static void vc_release(HosThread* t) {
    std::lock_guard<std::mutex> lock(lease_mu);
    EXPECT(owner == t && t->vc_held == 1);
    owner = nullptr;
    t->vc_held = 0;
    t->releases++;
    lease_cv.notify_all();
}
static void vc_acquire(HosThread* t) {
    // Returning to guest execution must happen after the renderer's lock has unwound.
    if (t->returning_caller) {
        EXPECT(!callback_active);
        EXPECT(renderer_mu.try_lock());
        renderer_mu.unlock();
    }
    std::unique_lock<std::mutex> lock(lease_mu);
    EXPECT(lease_cv.wait_for(lock, 5s, [] { return owner == nullptr; }));
    owner = t;
    t->vc_held = 1;
    t->takes++;
}
static void renderer(uint64_t gpu, uint64_t size) {
    std::lock_guard<std::mutex> render_lock(renderer_mu);
    callback_active = true;
    EXPECT(gpu == want_gpu && size == want_size);
    if (require_no_lease) EXPECT(!cur || !cur->vc_held);
    if (need_producer) {
        std::unique_lock<std::mutex> lock(lease_mu);
        // This is a liveness bound, not a performance assertion. The producer needs the caller's one allowed core.
        EXPECT(progress_cv.wait_for(lock, 2s, [] { return producer_done; }));
    }
    callback_active = false;
}
static void vulkan_invalidate(uint64_t gpu, uint64_t size) { vulkan_calls++; renderer(gpu, size); }
static void wgr_nvn_invalidate(uint64_t gpu, uint64_t size) { fallback_calls++; renderer(gpu, size); }
// (the back end's lock-free look, nvn_invalidate_quick: made with the caller's core still held; 1 done, 0 the call above)
static int quick_calls, quick_answer;
static int vulkan_quick(uint64_t gpu, uint64_t size) {
    quick_calls++;
    EXPECT(gpu == want_gpu && size == want_size);
    EXPECT(!cur || !enabled || cur->vc_held == 1);
    return quick_answer;
}

#include "cut/threads_vcore_away_back.inc"
#include "cut/threads_invalidate.inc"

static int run_case(const char* name) {
    const bool fallback = !std::strcmp(name, "fallback") || !std::strcmp(name, "fallback-immediate");
    const bool already_away = !std::strcmp(name, "already-away");
    const bool non_guest = !std::strcmp(name, "non-guest");
    enabled = std::strcmp(name, "disabled") != 0;
    // quick: nothing there to wait for, the call done with the core kept; quick-declined: something may be, as vulkan
    const bool quick = !std::strcmp(name, "quick"), declined = !std::strcmp(name, "quick-declined");
    need_producer = !std::strcmp(name, "vulkan") || !std::strcmp(name, "fallback") || !std::strcmp(name, "producer") || declined;
    // A separate case demonstrates producer starvation on the original wrapper, beyond the entry invariant.
    require_no_lease = std::strcmp(name, "producer") != 0;
    if (!std::strcmp(name, "zero")) want_gpu = want_size = 0;
    MkwVkRenderer backend{};
    backend.nvn_invalidate = vulkan_invalidate;
    if (quick || declined) backend.nvn_invalidate_quick = vulkan_quick, quick_answer = quick;
    vk = fallback ? nullptr : &backend;
    HosThread caller, producer;
    caller.returning_caller = true;
    cur = non_guest ? nullptr : &caller;
    if (cur && enabled) owner = &caller, caller.vc_held = 1;
    int outer_away = 0;
    if (already_away) outer_away = hos_vcore_away();
    const int before_release = caller.releases, before_take = caller.takes;

    std::thread worker;
    if (need_producer) {
        worker = std::thread([&] {
            cur = &producer;
            {
                std::lock_guard<std::mutex> lock(lease_mu);
                producer_queued = true;
                progress_cv.notify_all();
            }
            vc_acquire(&producer);
            {
                std::lock_guard<std::mutex> lock(lease_mu);
                producer_done = true;
                progress_cv.notify_all();
            }
            vc_release(&producer);
        });
        std::unique_lock<std::mutex> lock(lease_mu);
        EXPECT(progress_cv.wait_for(lock, 2s, [] { return producer_queued; }));
    }
    rx_nvn_invalidate(want_gpu, want_size);
    if (worker.joinable()) worker.join();
    EXPECT(vulkan_calls == (fallback || quick ? 0 : 1));
    EXPECT(fallback_calls == (fallback ? 1 : 0));
    EXPECT(quick_calls == (quick || declined ? 1 : 0));
    const bool owned_on_entry = cur && enabled && !already_away, gave = owned_on_entry && !quick;   // (quick: kept throughout)
    EXPECT(caller.releases - before_release == (gave ? 1 : 0));
    EXPECT(caller.takes - before_take == (gave ? 1 : 0));
    EXPECT(caller.vc_held == (owned_on_entry ? 1 : 0));
    EXPECT(owner == (owned_on_entry ? &caller : nullptr));
    if (need_producer) EXPECT(producer_done && producer.takes == 1 && producer.releases == 1 && !producer.vc_held);
    if (outer_away) {
        hos_vcore_back();
        EXPECT(caller.vc_held == 1 && caller.releases == 1 && caller.takes == 1);
    }
    return 0;
}

LS_SELF_MAIN(run_case)

TEST_CASE("the invalidate wrapper gives the core up and takes it back") {
    for (const char* c : {"vulkan", "fallback", "immediate", "fallback-immediate", "zero", "already-away", "non-guest", "disabled",
                          "producer", "quick", "quick-declined"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

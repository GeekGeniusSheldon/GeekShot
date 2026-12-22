// Reflex's consumers (vk_reflex.cpp) against a swapchain retired, replaced or reused before their lock or during their wait;
// frame generation's game and made frames; submit tags; the row Off with RX_VK_REFLEX_OFF_PACED (default on) and at 0;
// and NVIDIA Streamline's own Reflex under DLSS FG.
#define _CRT_SECURE_NO_WARNINGS
#include "check.h"
#include "std_all.h"
#include "longshot_env.h"
#include "gpu_wait_stats.h"
namespace gpu_wait_stats = mkwvk::gpu_wait_stats;
using VkSwapchainKHR = uint64_t;
using VkLatencyMarkerNV = int;
constexpr uint64_t VK_NULL_HANDLE = 0;
constexpr int VK_SUCCESS = 0, VK_TRUE = 1, VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV = 1, VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO = 2,
              VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV = 3, VK_LATENCY_MARKER_SIMULATION_START_NV = 4,
              VK_LATENCY_MARKER_INPUT_SAMPLE_NV = 5, VK_LATENCY_MARKER_SIMULATION_END_NV = 6,
              VK_LATENCY_MARKER_RENDERSUBMIT_START_NV = 7, VK_LATENCY_MARKER_RENDERSUBMIT_END_NV = 8,
              VK_LATENCY_MARKER_PRESENT_START_NV = 9, VK_LATENCY_MARKER_PRESENT_END_NV = 10,
              VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV = 11;
struct VkLatencySubmissionPresentIdNV { int sType; const void* pNext = nullptr; uint64_t presentID = 0; };
struct VkLatencySleepInfoNV { int type; uint64_t signalSemaphore = 0, value = 0; };
struct VkSemaphoreWaitInfo { int type; unsigned semaphoreCount = 0; const uint64_t* pSemaphores = nullptr; const uint64_t* pValues = nullptr; };
struct VkSetLatencyMarkerInfoNV { int type; uint64_t presentID = 0; int marker = 0; };
struct PresentId { const void* pNext = nullptr; unsigned swapchainCount = 0; const uint64_t* pPresentIds = nullptr; };
struct VkSwapchainLatencyCreateInfoNV { const void* pNext = nullptr; int latencyModeEnable = 0; };
struct VkSwapchainCreateInfoKHR { const void* pNext = nullptr; };
static void (*before_lock)() = nullptr;
struct TestMutex {   // (a retirement between a consumer's check and its lock)
    std::mutex native;
    void lock() { auto hook = before_lock; before_lock = nullptr; if (hook) hook(); native.lock(); }
    void unlock() { native.unlock(); }
};
static int markers, sleeps, modes, wanted = 1, sl_markers, sl_sleeps;
static bool invalid, fg, streamline;
static uint64_t marked_id;
static void marker_call(int, uint64_t chain, const VkSetLatencyMarkerInfoNV* i) { invalid |= !chain, ++markers, marked_id = i->presentID; }
static int sleep_call(int, uint64_t chain, const VkLatencySleepInfoNV*) { invalid |= !chain, ++sleeps; return VK_SUCCESS; }
struct Reflex {
    bool ready = true, latency = true, latency_next = true, frame_marked = true;
    uint64_t swapchain = 42, swapchain_generation = 0, wake = 100, wake_value = 0, id = 1;
    int mode = 1;
    uint32_t interval_us = 0;
    TestMutex mu;
    PresentId pid;
    uint64_t pid_value = 0, presenting = 0, last_present_id = 0, handed = 0;
    VkSwapchainLatencyCreateInfoNV latency_info;
    void (*marker)(int, uint64_t, const VkSetLatencyMarkerInfoNV*) = marker_call;
    int (*sleep)(int, uint64_t, const VkLatencySleepInfoNV*) = sleep_call;
} state;
struct { int device = 1; } dev;
static Reflex& rx() { return state; }
static bool framegen_on() { return fg; }
enum DlssgMarker { DLSSG_SIM_START, DLSSG_SIM_END, DLSSG_SUBMIT_START, DLSSG_SUBMIT_END, DLSSG_PRESENT_START, DLSSG_PRESENT_END };
static bool dlssg_active() { return streamline; }   // (Streamline making DLSS FG's frames: its own Reflex)
static void dlssg_marker(DlssgMarker) { ++sl_markers; }
static void dlssg_sleep() { ++sl_sleeps; }
static int wanted_mode() { return wanted; }
static int decide_mode() { return wanted; }
std::atomic<int> mode_taken{-1};
static void apply_mode(uint32_t) { invalid |= !state.swapchain, ++modes; }
static uint32_t fifo_min_interval_us() { return 0; }
static void log_timings() {}
template <class... T> void logf(const char*, T...) {}
namespace rec { struct Settled {}; }
int vkWaitSemaphores(int, const VkSemaphoreWaitInfo*, uint64_t);
constexpr uint64_t kReflexThisFrame = ~0ull;
thread_local uint64_t reflex_present_frame = kReflexThisFrame;
const void* reflex_submit_id(const void* next, uint64_t frame = kReflexThisFrame);
#include "cut/reflex_consumers.inc"

enum Action { Keep, Retire, Replace, ReuseHandle, LaterSleep, Disable, EnableFG } action = Keep;
int vkWaitSemaphores(int, const VkSemaphoreWaitInfo* wait, uint64_t) {   // (what changes while the sleep waits)
    const uint64_t requested = *wait->pValues;
    if (action == Retire || action == Replace || action == ReuseHandle) {
        const auto old = state.swapchain;
        reflex_swapchain_destroyed();
        if (action != Retire) reflex_swapchain_created(action == ReuseHandle ? old : 99);
    }
    if (action == LaterSleep) ++state.wake_value;
    if (action == Disable) wanted = 0;
    if (action == EnableFG) fg = true;
    invalid |= *wait->pValues != requested;   // (the wait keeps its own target)
    return VK_SUCCESS;
}
static void reset() {
    state.swapchain = 42, state.swapchain_generation = 0, state.ready = state.latency = state.latency_next = state.frame_marked = true;
    state.wake_value = 0, state.id = 1, state.mode = 1, markers = sleeps = modes = 0, invalid = fg = false, wanted = 1;
    before_lock = nullptr, action = Keep, state.pid_value = state.presenting = state.last_present_id = state.handed = 0, marked_id = 0;
    reflex_present_frame = kReflexThisFrame;
}
// The present ids the driver gets: as the presenter picks them (vk_replay.cpp presenter_loop), Reflex's when it goes up from
// the last, else the next of its own
struct PresenterIds {
    uint64_t last = 0;
    bool reflex = false;
    uint64_t present() {
        int next = 1;
        const uint64_t ours = reflex_present_id(&next) == &next ? 0 : state.pid_value;
        reflex = ours > last;
        return last = reflex ? ours : last + 1;
    }
};
static void retire_before_lock() { reflex_swapchain_destroyed(); }

TEST_CASE("Reflex across swapchain retirement, frame generation, submit tags and the row Off") {
    for (const bool paced : {true, false}) {
        CAPTURE(paced);
        ScopedEnv env("RX_VK_REFLEX_OFF_PACED", paced ? nullptr : "0");   // (unset: the default, on)
        CHECK(off_paced() == paced);
        reset(), reflex_sleep();
        CHECK((!invalid && markers == 2 && sleeps == 1 && state.frame_marked));
        for (const Action change : {Retire, Replace, ReuseHandle, LaterSleep, Disable}) {
            CAPTURE(int(change));
            reset(), action = change, reflex_sleep();
            CHECK_FALSE(invalid);
            CHECK(markers == (change == Disable && paced ? 2 : 0));   // (a completed wait marks no retired or ineligible chain)
            if (change == Retire || change == Replace || change == ReuseHandle) CHECK_FALSE(state.frame_marked);
        }
        reset(), reflex_swapchain_destroyed();   // (its handle dropped: no stale chain to make again, none to mark)
        CHECK((!state.swapchain && !reflex_swapchain_stale()));
        int next = 1;   // (a retirement between the eligibility check and its lock stops every consumer)
        reset(), before_lock = retire_before_lock, reflex_sleep();
        CHECK((!invalid && !sleeps && !modes && !markers));
        reset(), before_lock = retire_before_lock, reflex_present_begins();
        CHECK((!invalid && !markers));
        reset(), before_lock = retire_before_lock, reflex_submit_ends();
        CHECK((!invalid && !markers));
        reset(), before_lock = retire_before_lock;
        CHECK(reflex_present_id(&next) == &next);
        CHECK((!invalid && !markers));
        reset(), before_lock = retire_before_lock, reflex_presented();
        CHECK((!invalid && !markers));
        reset(), before_lock = retire_before_lock;
        CHECK(reflex_submit_id(&next) == &next);
        CHECK((!invalid && !markers));
        reset(), action = ReuseHandle, reflex_sleep(), action = Keep, reflex_sleep();
        CHECK((!invalid && markers == 2 && state.frame_marked));
        reset(), reflex_present_begins(), reflex_submit_ends(), reflex_present_id(nullptr), reflex_presented();
        CHECK((!invalid && markers == 5));
        // frame generation: the game's frames still marked and paced
        reset(), action = EnableFG, reflex_sleep();
        CHECK((!invalid && markers == 2 && state.frame_marked));
        reset(), fg = true, reflex_present_begins();
        CHECK(markers == 2);
        reset(), fg = true, reflex_game_submitted();
        CHECK((markers == 1 && reflex_frame() == 1));
        reset(), state.frame_marked = false;
        CHECK(reflex_frame() == 0);
        // its display thread: a made frame no present id and no markers; a set's game frame its own id, going up only
        reset(), fg = true, state.id = 7, reflex_present_frame = 0;
        CHECK(reflex_present_id(&next) == &next);
        reflex_presented(), reflex_submit_ends();
        CHECK(markers == 0);
        reflex_present_frame = 5;
        const auto* id5 = static_cast<const PresentId*>(reflex_present_id(&next));
        REQUIRE(id5 == &state.pid);
        CHECK((id5->pNext == &next && id5->swapchainCount == 1 && *id5->pPresentIds == 5 && markers == 1 && marked_id == 5));
        reflex_presented();
        CHECK((markers == 2 && marked_id == 5));
        CHECK(reflex_present_id(&next) == &next);   // (5 again: not going up)
        reflex_present_frame = kReflexThisFrame;    // (then frame generation off: the frame being made, 7)
        CHECK(reflex_present_id(&next) == &state.pid);
        CHECK((*state.pid.pPresentIds == 7 && marked_id == 7));
        // a queue submit's tag: the frame its GPU work belongs to; none where there is no such frame
        using Tag = VkLatencySubmissionPresentIdNV;
        reset(), state.id = 3;
        auto* t = static_cast<const Tag*>(reflex_submit_id(&next));
        REQUIRE(t != (const void*)&next);
        CHECK((t->sType == VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV && t->pNext == &next && t->presentID == 3));
        t = static_cast<const Tag*>(reflex_submit_id(nullptr, 2));   // (a frame kept since)
        REQUIRE(t);
        CHECK((!t->pNext && t->presentID == 2));
        CHECK(reflex_submit_id(&next, 0) == &next);   // (a made frame's copy)
        state.frame_marked = false;
        CHECK(reflex_submit_id(&next) == &next);   // (no frame marked yet)
        reset(), state.id = 3, state.last_present_id = 3;
        CHECK(reflex_submit_id(&next) == &next);   // (frame 3 shown already)
        t = static_cast<const Tag*>(reflex_submit_id(&next, 4));
        CHECK((t != (const void*)&next && t->presentID == 4));
        reset(), wanted = 0;   // (Reflex off: tagged as on with RX_VK_REFLEX_OFF_PACED, else none)
        t = static_cast<const Tag*>(reflex_submit_id(&next));
        CHECK((paced ? t != (const void*)&next && t->presentID == 1 : t == (const void*)&next));
        // the row Off: the sleep and its markers each frame, the swapchain kept in latency mode, or none of it
        reset(), wanted = 0, reflex_sleep();
        CHECK_FALSE(invalid);
        CHECK((paced ? markers == 2 && sleeps == 1 && state.frame_marked : !markers && !sleeps));
        reset(), wanted = 0;
        CHECK(reflex_swapchain_stale() != paced);
        reset(), state.latency = false, wanted = 0;
        CHECK(reflex_swapchain_stale() == paced);
        reset(), wanted = 0;
        int before = 1;
        VkSwapchainCreateInfoKHR ci;
        ci.pNext = &before;
        reflex_swapchain_info(ci);
        CHECK(state.latency_next == paced);
        CHECK((ci.pNext == &state.latency_info && state.latency_info.pNext == &before && state.latency_info.latencyModeEnable == VK_TRUE) == paced);
        if (!paced) CHECK(ci.pNext == &before);
        // Streamline making DLSS FG's frames: its own markers and sleep, none of this file's
        reset(), streamline = true, sl_markers = sl_sleeps = 0, reflex_present_begins(), reflex_submit_ends();
        CHECK(reflex_present_id(&next) == &next);
        reflex_presented(), reflex_sleep();
        CHECK((!invalid && !markers && !sleeps && !modes && sl_markers == 5 && sl_sleeps == 1));
        CHECK(reflex_submit_id(&next) == &next);
        streamline = false;
    }
}

TEST_CASE("Reflex's markers name the present the driver gets, from a swapchain's second present on") {
    for (const int row : {0, 1}) {   // (the row Off, its calls made by default, and On)
        CAPTURE(row);
        reset(), wanted = row, state.id = 1, reflex_swapchain_created(7);
        PresenterIds presenter;
        CHECK((presenter.present() == 1 && !presenter.reflex));   // (the first present: made before any frame was marked)
        for (int frame = 0; frame < 5; frame++) {
            CAPTURE(frame);
            reflex_sleep();
            const uint64_t shown = presenter.present();
            CHECK((presenter.reflex && shown == state.id && marked_id == shown));
        }
        reflex_swapchain_created(8), presenter = {};   // (made again: the presenter's ids from 1, ours go on)
        CHECK((presenter.present() == 1 && !presenter.reflex));
        reflex_sleep();
        CHECK((presenter.present() == state.id && presenter.reflex));
    }
    // frame generation running: the frame's id is left as it is
    reset(), fg = true, state.id = 3, state.handed = 9, reflex_sleep();
    CHECK(state.id == 4);
}

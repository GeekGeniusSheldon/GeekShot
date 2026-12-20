// RX_VK_RECORDER_PARTS, the hand-off by part (vk_recorder.h post_part, boundary_parts; vk_internal.h QueueMutex; vk_replay.cpp
// SlotBegin, recording_wait and begin_recording, cut): the recorder takes whole parts and makes their ends and submits, the
// producer never waits at a part's end, and what needs a part submitted waits for that; Retired's destroys; a slot's reuse.
// Each case in a child, the recorder held in a gated packet, a 3 s watchdog turning a wrong wait into a failure.
#include "cut/rec_parts_work.inc"
#include "gpu/vk/part_adaptive_fast.h"
#include "common.h"

#include <condition_variable>
#include <initializer_list>
#include "std_all.h"

namespace mkwvk {
#include "cut/rec_parts_queue_mutex.inc"
} // namespace mkwvk
RX_STUB_ALL

static std::mutex g_mu;
static std::condition_variable g_cv;
static bool g_gate_open = true;          // (a line width of kGated runs only once the gate is open)
static bool g_in_gate = false;
static std::vector<std::string> g_log;   // (what reached the driver, in order)
static std::thread::id g_main_id;
static bool g_off_main = true;           // (every end and submit made off the main thread)
static int g_slot_fail_at = 0, g_slot_calls = 0;
static VkResult g_slot_failure = VK_ERROR_OUT_OF_HOST_MEMORY;
constexpr float kGated = 7.0f;

static void note(const std::string& what) {
    std::lock_guard lk(g_mu);
    g_log.push_back(what);
}
static std::vector<std::string> log_now() {
    std::lock_guard lk(g_mu);
    return g_log;
}
static void log_clear() {
    std::lock_guard lk(g_mu);
    g_log.clear();
}
[[noreturn]] static void fail(const std::string& what) {
    std::printf("FAIL: %s\n", what.c_str());
    for (const std::string& l : log_now()) std::printf("  driver: %s\n", l.c_str());
    std::_Exit(1);
}
[[noreturn]] static void pass(const std::string& c) {   // (_Exit: the recorder may still wait on this file's mutexes)
    std::printf("PASS %s\n", c.c_str());
    std::_Exit(0);
}
static VkResult slot_result() {
    if (!g_slot_fail_at) return VK_SUCCESS;
    if (++g_slot_calls > g_slot_fail_at) fail("another slot operation ran after the driver failure");
    return g_slot_calls == g_slot_fail_at ? g_slot_failure : VK_SUCCESS;
}
static std::string name(const void* h) { return std::to_string((unsigned)(uintptr_t)h); }
static void VKAPI_CALL fake_line(VkCommandBuffer cb, float w) {
    if (w == kGated) {
        std::unique_lock lk(g_mu);
        g_in_gate = true;
        g_cv.wait(lk, [] { return g_gate_open; });
        g_in_gate = false;
    }
    if (g_slot_fail_at && w == 5.0f) fail("the new recording's first command ran after the driver failure");
    note("line " + name(cb) + " " + std::to_string((int)w));
}
static VkResult VKAPI_CALL fake_end(VkCommandBuffer cb) {
    if (std::this_thread::get_id() == g_main_id) g_off_main = false;
    note("end " + name(cb));
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL fake_submit(VkQueue, uint32_t, const VkSubmitInfo2* si, VkFence) {
    if (std::this_thread::get_id() == g_main_id) g_off_main = false;
    note("submit " + name(si->pCommandBufferInfos[0].commandBuffer));
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL fake_wait_fences(VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) {
    note("fence wait");
    return VK_SUCCESS;
}
// (slot_reuse_*: a slot's resets and begins before its GPU work is done are a fault, whatever order the log shows)
static std::atomic<uint64_t> g_reuse_ticket{0};
static std::atomic<bool> g_gpu_waiting{false}, g_gpu_done{false}, g_early_reset{false}, g_early_begin{false};
static VkResult VKAPI_CALL fake_reset_pool(VkDevice, VkCommandPool p, VkCommandPoolResetFlags) {
    if (g_reuse_ticket && !g_gpu_done) g_early_reset = true;
    note("reset " + name(p));
    return slot_result();
}
static bool g_begin_on_main = false;
static VkResult VKAPI_CALL fake_begin(VkCommandBuffer cb, const VkCommandBufferBeginInfo*) {
    if (g_reuse_ticket && !g_gpu_done) g_early_begin = true;
    if (std::this_thread::get_id() == g_main_id) g_begin_on_main = true;
    note("begin " + name(cb));
    return slot_result();
}
static void VKAPI_CALL fake_destroy_buffer(VkDevice, VkBuffer b, const VkAllocationCallbacks*) { note("destroy " + name(b)); }
static void VKAPI_CALL fake_destroy_image(VkDevice, VkImage i, const VkAllocationCallbacks*) { note("destroy image " + name(i)); }
static void VKAPI_CALL fake_destroy_view(VkDevice, VkImageView v, const VkAllocationCallbacks*) { note("destroy view " + name(v)); }

namespace mkwvk {
[[noreturn]] void device_lost(const char* why);
[[noreturn]] void fatal_end(const char* why);
#include "cut/rec_parts_slot_begin.inc"
;
} // namespace mkwvk
[[noreturn]] static void slot_fatal(const char* path, const char* why) {
    if (!g_slot_fail_at || g_slot_calls != g_slot_fail_at || std::this_thread::get_id() == g_main_id)
        fail("slot failure did not reach the fatal path on the recorder at the injected operation");
    std::printf("%s: %s\n", path, why);
    std::_Exit(3);
}
void mkwvk::device_lost(const char* why) { slot_fatal("DEVICE LOST", why); }
void mkwvk::fatal_end(const char* why) { slot_fatal("FATAL", why); }

static void gate(bool open) {
    {
        std::lock_guard lk(g_mu);
        g_gate_open = open;
    }
    g_cv.notify_all();
}
static int at(const std::vector<std::string>& l, const std::string& what) {
    const auto it = std::find(l.begin(), l.end(), what);
    return it == l.end() ? -1 : (int)(it - l.begin());
}
static void watchdog(const char* what) {
    std::thread([what] {
        std::this_thread::sleep_for(std::chrono::seconds(3));
        fail(std::string("watchdog: ") + what);
    }).detach();
}
static bool soon(bool (*ok)()) {   // (2 s)
    for (int i = 0; i < 200 && !ok(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return ok();
}
static bool idle() { return rec::g_rec.R.load() == rec::g_rec.W.load(); }

static const VkCommandBuffer kA = H<VkCommandBuffer>(0xA0), kB = H<VkCommandBuffer>(0xB0), kC = H<VkCommandBuffer>(0xC0);
static const VkDevice kDev = H<VkDevice>(0x20);
static const VkQueue kQueue = H<VkQueue>(0x30);
static rec::DrainingMutex replay_mu;
static mkwvk::QueueMutex queue_mu;   // (the replay's queue's, as dev.present_mu)
static const VkFence kSlotFence = H<VkFence>(0xF0);
static const VkSemaphore kBatchTimeline = H<VkSemaphore>(0xF1);
static constexpr uint64_t kBatchValue = 7;
static bool g_reuse_batch;

namespace mkwvk {   // (the real recording_wait and begin_recording on stand-ins for the replay's state)
#include "cut/rec_parts_recording_state.inc"
static struct {
    VkDevice device = kDev;
    QueueMutex present_mu;
} dev;
static const VkSemaphore batch_tl = kBatchTimeline;
static uint64_t batch_flushed;
static std::atomic<uint64_t> batch_flushed_seen{0}, batch_done_seen{0};
static inline void batch_done_note(uint64_t) {}
static inline bool batch_done_poll(uint64_t*) { return false; }
static constexpr int FR_SLOT = 1;
static int flush_reason;
static void queue_flush_locked() {
    if (!rec::t_queue_held || flush_reason != FR_SLOT || rec::g_rec.parts_done.load() < g_reuse_ticket)
        fail("the replay flushed the batch before its part was held or outside the queue lock");
    note("flush batch");
    batch_flushed = kBatchValue;
}
namespace fps_stats { constexpr int kRtGpu = 0; }
struct FpsRtWait { explicit FpsRtWait(int) {} };
[[maybe_unused]] static int64_t st_wait_ns;
static uint64_t rec_part_next;
// (RX_VK_ASYNC_DLSS off: no job due, no frame's tail held)
static constexpr bool frame_tail_open = false;
static bool dlss_async_on() { return false; }
static uint64_t dlss_async_rec_sent() { return 0; }
static void dlss_async_due(uint64_t) {}
static bool memory_tail_open() { return false; }
static void memory_tail_begin() { fail("a frame's tail begun with async DLSS off"); }
static struct { int (*ab_value)(const char*, int); } *host = nullptr;
static void occ_collect() {}
static void gpu_time_collect(Recording&) {}
static void gprof_collect(int) {}
static int part_adaptive_mode() { return 1; }
static bool gprof_on() { return false; }
static bool fo_tracking() { return false; }
static void gpu_time_begin(Recording& r) {
    if (g_reuse_ticket && !g_gpu_done) fail("recording started before the slot's GPU work completed");
    vkCmdSetLineWidth(r.cmd, 5.0f);
}
static void gprof_begin_recording(int, VkCommandBuffer, VkCommandBuffer) {}
static void perf_part_begin(int, VkCommandBuffer) {}   // (PerfInstr T1: none here)
static void memory_recording_part(uint64_t) {}
static uint64_t completed() { return 0; }
static void memory_recording_value(uint64_t, uint64_t) {}
static void texture_complete_writes(uint64_t) {}
static void texture_begin_recording(VkCommandBuffer, uint64_t) {}
static void draw_begin_recording(int, VkCommandBuffer, uint64_t) {}
#define PROF(...) ((void)0)
#include "cut/rec_parts_recording_reuse.inc"
#undef PROF
} // namespace mkwvk

static void wait_for_slot_gpu(uint64_t timeout) {
    if (rec::g_rec.parts_done.load() < g_reuse_ticket) fail("GPU wait reached the driver before the slot's part was handed over");
    if (timeout != UINT64_MAX) fail("the slot's GPU wait was bounded");
    std::unique_lock lk(g_mu);
    g_gpu_waiting = true;
    g_cv.wait(lk, [] { return g_gpu_done.load(); });
}
static VkResult VKAPI_CALL reuse_wait_fence(VkDevice device, uint32_t n, const VkFence* fences, VkBool32 all, uint64_t timeout) {
    if (g_reuse_batch || device != kDev || n != 1 || fences[0] != kSlotFence || all != VK_TRUE) fail("the replay waited for the wrong slot fence");
    note("wait slot fence");
    wait_for_slot_gpu(timeout);
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL reuse_reset_fence(VkDevice device, uint32_t n, const VkFence* fences) {
    if (!g_gpu_done || g_reuse_batch || device != kDev || n != 1 || fences[0] != kSlotFence)
        fail("the replay reset the wrong fence or reset it before GPU completion");
    note("reset slot fence");
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL reuse_wait_batch(VkDevice device, const VkSemaphoreWaitInfo* wi, uint64_t timeout) {
    if (!g_reuse_batch || device != kDev || wi->semaphoreCount != 1 || wi->pSemaphores[0] != kBatchTimeline ||
        wi->pValues[0] != kBatchValue || mkwvk::batch_flushed != kBatchValue)
        fail("the replay waited for the wrong batch timeline value or waited before flushing");
    note("wait batch timeline");
    wait_for_slot_gpu(timeout);
    return VK_SUCCESS;
}
/// The slot reused with its previous part held in the recorder and its GPU work gated: the part, the GPU wait, the slot's
/// resets and begins and its first command reach the driver in that order
static void reuse_slot(bool batched, bool already_flushed) {
    using namespace mkwvk;
    g_reuse_batch = batched;
    vkx::vkWaitForFences = reuse_wait_fence;
    vkx::vkWaitSemaphores = reuse_wait_batch;
    vkx::vkResetFences = reuse_reset_fence;
    replay_mu.lock();
    Recording& r = recordings[0];
    r.pool = H<VkCommandPool>(0xE0), r.upload_pool = H<VkCommandPool>(0xE1), r.cmd = kA, r.fence = kSlotFence;
    r.upload_bufs.push_back(kB);
    if (&begin_recording(1) != &r || r.value != 1) fail("first use did not mark the recording slot used");
    rec::t_prod->flush();
    if (!soon(idle)) fail("the first recording did not reach the driver");
    log_clear();
    gate(false);
    vkCmdSetLineWidth(kC, kGated);
    rec_ticket[0] = rec::post_part([batched, already_flushed] {
        Recording& r = recordings[0];
        std::lock_guard lk(dev.present_mu);
        if (batched) r.batch = kBatchValue;
        if (already_flushed) batch_flushed = kBatchValue;
        r.submitted = true;
        note("previous part handed over");
    });
    if (!rec_ticket[0]) fail("the previous part was not posted");
    rec_end_pos[0] = rec::produced();
    g_reuse_ticket = rec_ticket[0];
    recording_index = 0;   // (the ring has come back to this slot)
    std::thread release([] {
        if (!soon([] { return rec::g_rec.part_waiters.load() != 0; })) fail("reuse did not wait for the previous part");
        gate(true);
        if (!soon([] { return g_gpu_waiting.load(); })) fail("reuse did not wait for the slot's GPU work");
        if (!soon(idle)) fail("the recorder did not go idle during the GPU wait");
        if (g_early_reset || g_early_begin)
            fail(std::string("the slot's resets and begins reached the driver before its GPU work completed (") +
                 (g_early_reset ? "a reset" : "no reset") + ", " + (g_early_begin ? "a begin" : "no begin") + ")");
        {
            std::lock_guard lk(g_mu);
            g_gpu_done = true;
        }
        g_cv.notify_all();
    });
    if (&begin_recording(2) != &r || r.value != 2 || r.submitted || r.batch) fail("reuse did not retire the previous submission");
    release.join();
    rec::t_prod->flush();
    if (!soon(idle)) fail("the reused recording did not reach the driver");
    replay_mu.unlock();
    std::vector<std::string> want{"line 192 7", "previous part handed over"};
    if (batched) {
        if (!already_flushed) want.push_back("flush batch");
        want.push_back("wait batch timeline");
    } else {
        want.insert(want.end(), {"wait slot fence", "reset slot fence"});
    }
    want.insert(want.end(), {"reset 224", "reset 225", "begin 160", "begin 176", "line 160 5"});
    if (log_now() != want) fail("the previous part, GPU wait, slot operations and first command reached the driver out of order");
}

static std::atomic<int> g_owed[3] = {-1, -1, -1};
struct PartEnd {   // (a part's end and submit as part_submit makes them: through vk_work.h, under the queue's lock)
    VkCommandBuffer cb;
    int idx;
    void operator()() const {
        if (idx >= 0) g_owed[idx] = rec::take_flush_owed() ? 1 : 0;
        vkEndCommandBuffer(cb);
        VkCommandBufferSubmitInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        ci.commandBuffer = cb;
        VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        si.commandBufferInfoCount = 1, si.pCommandBufferInfos = &ci;
        std::lock_guard lk(queue_mu);
        vkQueueSubmit2(kQueue, 1, &si, VK_NULL_HANDLE);
    }
};
static uint64_t part(VkCommandBuffer cb, std::initializer_list<float> widths, int idx = -1) {
    for (float w : widths) vkCmdSetLineWidth(cb, w);
    const uint64_t t = rec::post_part(PartEnd{cb, idx});
    if (!t) fail("post_part did not take the part");
    return t;
}
static void producer_waits() {   // (a call that waits for the recorder lets the held packet go itself)
    note("producer waits");
    gate(true);
}
/// A packet in flight, the recorder held in it, then call(): whether what call() made reached the driver (`seen`) first
static uint64_t g_mark = 0;
static bool before_packet(const std::string& seen, void (*call)(), bool publish = true) {
    log_clear();
    gate(false);
    vkCmdSetLineWidth(kC, kGated);
    if (publish) {
        rec::t_prod->flush();
        if (!soon([] { std::lock_guard lk(g_mu); return g_in_gate; })) fail("the recorder did not reach the held packet");
    }
    call();
    gate(true);
    if (!soon(idle)) fail("the recorder did not run the packet");
    const std::vector<std::string> l = log_now();
    const int s = at(l, seen), p = at(l, "line 192 7");
    if (s < 0 || p < 0) fail("the call (" + seen + ") or the packet never reached the driver");
    return s < p;
}
static void destroy_image() { vkDestroyImage(kDev, H<VkImage>(0xE2), nullptr); }
static void destroy_view() { vkDestroyImageView(kDev, H<VkImageView>(0xE1), nullptr); }
template <void (*kCall)(), bool kAtMark>
static void retired_call() {   // (within Retired: the mark kept by pool_put, or the ring's mark now)
    rec::Retired retired(kAtMark ? g_mark : rec::ring_mark());
    kCall();
}
static void retired_buffer() {
    rec::Retired retired(g_mark);
    vkDestroyBuffer(kDev, H<VkBuffer>(0xD0), nullptr);
}

static int run_case(const std::string& c) {
    g_main_id = std::this_thread::get_id();
    vkx::vkCmdSetLineWidth = fake_line, vkx::vkEndCommandBuffer = fake_end, vkx::vkQueueSubmit2 = fake_submit;
    vkx::vkWaitForFences = fake_wait_fences, vkx::vkResetCommandPool = fake_reset_pool, vkx::vkDestroyBuffer = fake_destroy_buffer;
    vkx::vkDestroyImage = fake_destroy_image, vkx::vkDestroyImageView = fake_destroy_view, vkx::vkBeginCommandBuffer = fake_begin;
    rec::g_stats_log = false;
    rec::g_parts = c != "retired_drain";
    rec::g_retired = c != "env_retired_on";       // (each env case starts from the value it must not end with)
    rec::g_reaper_retired = c != "env_reaper_retired_on";
    rec::g_slot_begin = c != "env_slot_begin_on";
    rec::set_mode(rec::THREAD);
    mkwvk::queue_lock_hook = rec::queue_lock_event;
    replay_mu.lock();   // (the recorder started, idle)
    vkCmdSetLineWidth(kC, 1.0f);
    rec::t_prod->flush();
    replay_mu.unlock();
    if (!soon(idle)) fail("the recorder did not start");
    log_clear();

    if (c.starts_with("slot_reuse_")) {
        watchdog("slot reuse did not complete");
        reuse_slot(c != "slot_reuse_fence", c == "slot_reuse_batch_flushed");
    } else if (c == "handoff") {
        watchdog("the producer waited for the recorder at a part's end, or a part was never submitted");
        gate(false);
        replay_mu.lock();
        const uint64_t a = part(kA, {1.0f, kGated});   // (the recorder held in it)
        const uint64_t b = part(kB, {2.0f});
        replay_mu.unlock();                            // (no wait here either)
        if (rec::g_rec.prod_n.load()) fail("the producer waited for the recorder");
        if (rec::g_rec.parts_done.load()) fail("a part counted done while its packets were held");
        std::atomic<bool> back{false};
        std::thread t([&] { rec::wait_part(b), back = true; });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (back) fail("the wait for the second part came back before it was submitted");
        gate(true);
        t.join();
        if (log_now() != std::vector<std::string>{"line 160 1", "line 160 7", "end 160", "submit 160", "line 176 2", "end 176", "submit 176"})
            fail("the driver did not see each part's calls, then its end and submit, in order");
        if (!g_off_main) fail("a part's end or submit made on the producer, not the recorder");
        if (rec::g_rec.parts_done.load() < b || a + 1 != b) fail("the parts' numbers");
    } else if (c == "settle") {
        watchdog("the fence wait never came back");
        gate(false);
        replay_mu.lock();
        part(kA, {kGated});
        replay_mu.unlock();
        std::thread t([] {   // (a thread without replay_mu)
            const VkFence f = H<VkFence>(0xF0);
            vkWaitForFences(kDev, 1, &f, VK_TRUE, 0);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (at(log_now(), "fence wait") >= 0) fail("the fence wait reached the driver before the part's submit");
        gate(true);
        t.join();
        const std::vector<std::string> l = log_now();
        if (!(0 <= at(l, "submit 160") && at(l, "submit 160") < at(l, "fence wait"))) fail("the fence wait came before the part's submit");
    } else if (c == "queue") {
        watchdog("a deadlock between the queue's lock and the recorder");
        gate(false);   // (1) the lock's taker waits for the part handed over before it
        replay_mu.lock();
        part(kA, {kGated});
        replay_mu.unlock();
        std::atomic<bool> locked{false};
        std::thread q([&] {
            std::lock_guard lk(queue_mu);
            note("locked");
            locked = true;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (locked) fail("the queue's lock was taken before the part handed over was submitted");
        gate(true);
        q.join();
        const std::vector<std::string> l = log_now();
        if (!(0 <= at(l, "submit 160") && at(l, "submit 160") < at(l, "locked"))) fail("the queue's lock taken before the part's submit");
        queue_mu.lock();   // (2) a holder of the lock does not wait for a recorder that waits for it
        std::thread([] {
            replay_mu.lock();
            part(kB, {2.0f});
            vkCmdSetLineWidth(kC, 3.0f);
            rec::t_prod->flush();
            replay_mu.unlock();
        }).join();
        if (!soon([] { return rec::g_rec.at_queue.load(); })) fail("the recorder did not come to the queue's lock");
        vkDestroyBuffer(kDev, H<VkBuffer>(0xD0), nullptr);   // (a boundary without replay_mu)
        if (!rec::g_rec.escapes.load()) fail("the wait under the queue's lock was not given up");
        queue_mu.unlock();
        if (!soon([] { return rec::g_rec.parts_done.load() >= 2; })) fail("the part did not go on once the lock was let go");
    } else if (c == "slot") {   // (a slot whose part is submitted resets its pool with another packet in flight)
        watchdog("a slot's own reset waited for the recorder held in another packet");
        replay_mu.lock();
        const uint64_t a = part(kA, {1.0f});
        const uint64_t end_pos = rec::produced();
        rec::wait_part(a);
        gate(false);
        vkCmdSetLineWidth(kC, kGated);
        rec::t_prod->flush();
        rec::slot_begin(end_pos);
        {
            rec::OwnSlot own;
            vkResetCommandPool(kDev, H<VkCommandPool>(0xE0), 0);
        }
        rec::slot_done();
        if (at(log_now(), "reset 224") < 0) fail("the slot's reset did not reach the driver with a packet in flight");
        gate(true);
        replay_mu.unlock();
    } else if (c.starts_with("env_")) {   // (the switches as mode_init reads them)
        if (rec::mode_init() != rec::THREAD) fail("RX_VK_RECORDER=thread not read");
        if (c.starts_with("env_retired") && rec::g_retired != (c == "env_retired_on")) fail("RX_VK_RECORDER_RETIRED not read as the renderer reads it");
        if (c.starts_with("env_reaper_retired") && rec::g_reaper_retired != (c == "env_reaper_retired_on")) fail("RX_VK_REAPER_RETIRED not read as the renderer reads it");
        if (c.starts_with("env_slot") && rec::g_slot_begin != (c == "env_slot_begin_on")) fail("RX_VK_RECORDER_SLOT_BEGIN not read as the renderer reads it");
    } else if (c == "retired_on") {   // (do_present's keep: the recorder thread, the switch on, the ring not broken)
        if (!rec::retired_on()) fail("retired_on off with the recorder thread and the switch on");
        rec::g_retired = false;
        if (rec::retired_on()) fail("retired_on with RX_VK_RECORDER_RETIRED=0");
        rec::g_retired = true;
        rec::g_rec.broken.store(true);
        const bool broken_on = rec::retired_on();
        rec::g_rec.broken.store(false);
        if (broken_on) fail("retired_on with the recorder broken");
    } else if (c == "retired_no_recorder") {   // (no producer on this thread: nothing to skip)
        if (rec::t_prod) fail("a producer on a thread that holds no replay lock");
        for (const uint64_t mark : {rec::ring_mark(), uint64_t(0)}) {
            rec::Retired retired(mark);
            if (rec::t_retired) fail("Retired with no producer skips a wait");
        }
    } else if (c == "retired_unrun" || c == "retired_unpublished") {   // (a packet before the mark, not run yet: the destroys wait)
        watchdog("a destroy did not come back");
        rec::g_test_producer_waits = producer_waits;
        const bool publish = c == "retired_unrun";
        replay_mu.lock();
        if (before_packet("destroy image 226", retired_call<destroy_image, false>, publish))
            fail("a destroy within Retired made before the recorder ran past its mark");
        if (before_packet("destroy view 225", retired_call<destroy_view, false>, publish))
            fail("a view's destroy within Retired made before the recorder ran past its mark");
        if (rec::t_retired) fail("Retired's scope outlived it");
        replay_mu.unlock();
    } else if (c == "retired" || c == "retired_off" || c == "retired_drain") {
        watchdog("a destroy did not come back");
        const bool on = c != "retired_off";
        rec::g_retired = on;
        rec::g_test_producer_waits = producer_waits;
        replay_mu.lock();
        g_mark = rec::ring_mark();   // (pooled now, the recorder idle: past it from here on)
        const bool view = before_packet("destroy view 225", retired_call<destroy_view, true>);
        const bool image = before_packet("destroy image 226", retired_call<destroy_image, true>);
        if (on && !(view && image)) fail("a destroy within Retired waited for the recorder");
        if (!on && (view || image)) fail("RX_VK_RECORDER_RETIRED=0: a destroy within Retired made without the wait");
        if (before_packet("destroy image 226", destroy_image)) fail("an image's destroy outside Retired made without the wait");
        if (before_packet("destroy view 225", destroy_view)) fail("a view's destroy outside Retired made without the wait");
        if (before_packet("destroy 208", retired_buffer)) fail("a buffer's destroy within Retired made without the wait");
        if (rec::t_retired) fail("Retired's scope outlived it");
        replay_mu.unlock();
    } else if (c == "reaper_retired" || c == "reaper_retired_off" || c == "reaper_retired_parent_off" || c == "reaper_retired_unrun") {
        // Background thread (t_prod == nullptr) destroying GPU-completed resources while recorder is blocked on a live frame packet
        watchdog("a background RetiredCompleted destroy did not come back");
        rec::g_retired = c != "reaper_retired_parent_off";
        rec::g_reaper_retired = c != "reaper_retired_off";
        replay_mu.lock();
        const uint64_t mark = rec::ring_mark();   // (write-position mark captured while idle before live frame packet)
        gate(false);
        vkCmdSetLineWidth(kC, kGated);   // (recorder blocked inside a live frame packet)
        rec::t_prod->flush();
        const uint64_t unrun_mark = rec::ring_mark();
        replay_mu.unlock();
        if (!soon([] { std::lock_guard lk(g_mu); return g_in_gate; })) fail("the recorder did not reach the held packet");
        const bool expect_skip = c == "reaper_retired";
        const uint64_t use_mark = c == "reaper_retired_unrun" ? unrun_mark : mark;
        static std::atomic<bool> done{false};
        done.store(false, std::memory_order_release);
        std::thread bg([use_mark] {
            if (rec::t_prod) fail("background thread should have no producer");
            if (rec::ring_mark() != UINT64_MAX) fail("non-producer ring_mark must be UINT64_MAX");
            rec::RetiredCompleted retired(use_mark);
            vkDestroyImageView(kDev, H<VkImageView>(0xE1), nullptr);
            vkDestroyImage(kDev, H<VkImage>(0xE2), nullptr);
            vkDestroyBuffer(kDev, H<VkBuffer>(0xD0), nullptr);
            done.store(true, std::memory_order_release);
        });
        if (expect_skip) {
            if (!soon([] { return done.load(std::memory_order_acquire); })) fail("RetiredCompleted stalled on a live frame packet");
            const auto l = log_now();
            if (at(l, "destroy view 225") < 0 || at(l, "destroy image 226") < 0 || at(l, "destroy 208") < 0)
                fail("RetiredCompleted destroys did not reach the driver");
            gate(true);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            if (done.load(std::memory_order_acquire)) fail("RetiredCompleted skipped foreign_wait when disabled or unrun");
            gate(true);
            if (!soon([] { return done.load(std::memory_order_acquire); })) fail("waiting background destroy did not finish after gate opened");
        }
        bg.join();
        if (rec::t_retired_completed) fail("RetiredCompleted's scope outlived it");
    } else if (c == "slot_begin" || c == "slot_begin_off" || c.starts_with("slot_fail_")) {
        watchdog("a slot's resets and begins waited for the recorder held in another packet");
        const bool on = c != "slot_begin_off";
        const struct { const char* name; int at; VkResult r; } fails[] = {
            {"slot_fail_graphics_reset", 1, VK_ERROR_OUT_OF_HOST_MEMORY}, {"slot_fail_upload_reset", 2, VK_ERROR_OUT_OF_HOST_MEMORY},
            {"slot_fail_graphics_begin", 3, VK_ERROR_OUT_OF_HOST_MEMORY}, {"slot_fail_upload_begin", 4, VK_ERROR_OUT_OF_HOST_MEMORY},
            {"slot_fail_device_lost", 3, VK_ERROR_DEVICE_LOST}};
        for (const auto& f : fails)
            if (c == f.name) g_slot_fail_at = f.at, g_slot_failure = f.r;
        rec::g_slot_begin = on;
        replay_mu.lock();
        const uint64_t a = part(kA, {1.0f});
        const uint64_t end_pos = rec::produced();
        rec::wait_part(a);
        const uint64_t done0 = rec::g_rec.parts_done.load(), sent0 = rec::g_rec.parts_sent.load();
        log_clear();
        gate(false);
        vkCmdSetLineWidth(kC, kGated);   // (in flight, the recorder held in it)
        rec::t_prod->flush();
        rec::slot_begin(end_pos);
        const mkwvk::SlotBegin sb{kDev, H<VkCommandPool>(0xE0), H<VkCommandPool>(0xE1), kA, kB};
        const bool posted = rec::post_slot_begin(sb);
        if (posted != on) fail(on ? "the slot's resets and begins not posted" : "posted with RX_VK_RECORDER_SLOT_BEGIN=0");
        if (on && rec::g_rec.W.load() != rec::produced()) fail("the slot's packet not published at its post");
        if (!posted) {   // (begin_recording's fallback)
            rec::OwnSlot own;
            sb();
        }
        rec::slot_done();
        vkCmdSetLineWidth(kA, 5.0f);   // (the new recording's first command)
        rec::t_prod->flush();
        if (on && at(log_now(), "reset 224") >= 0) fail("the slot's reset reached the driver ahead of the packet in flight");
        gate(true);
        if (!soon(idle)) fail("the recorder did not run the packets");
        replay_mu.unlock();
        const std::vector<std::string> want =
            on ? std::vector<std::string>{"line 192 7", "reset 224", "reset 225", "begin 160", "begin 176", "line 160 5"}
               : std::vector<std::string>{"reset 224", "reset 225", "begin 160", "begin 176", "line 192 7", "line 160 5"};
        if (log_now() != want) fail(on ? "the slot's resets and begins not after the packet ahead and before the first command"
                                       : "the fallback's resets and begins did not reach the driver at once");
        if (g_begin_on_main == on) fail(on ? "the begins made on the producer, not the recorder" : "the fallback's begins not made on the producer");
        if (rec::g_rec.parts_done.load() != done0) fail("the slot's packet counted as a part");
        if (rec::g_rec.parts_sent.load() != sent0) fail("the slot's packet counted as a part sent (a wait for it never met)");
    } else if (c == "timeout") {   // (a wait with a deadline comes back unmet and owes one flush; a poll owes none)
        watchdog("a wait with a deadline did not come back");
        gate(false);
        replay_mu.lock();
        const uint64_t a = part(kA, {kGated});
        replay_mu.unlock();
        (void)rec::take_flush_owed();
        const auto t0 = std::chrono::steady_clock::now();
        if (rec::g_rec.wait_part(a, rec::B_PART, 50000000ull)) fail("a wait for a held part came back met");
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ms < 45 || ms > 1000) fail("a 50 ms wait came back after " + std::to_string(ms) + " ms");
        if (!rec::take_flush_owed()) fail("a wait that ended unmet owed no flush to the next part's submit");
        if (rec::take_flush_owed()) fail("the flush owed twice");
        if (rec::settle_parts(rec::B_QUEUE_LOCK, 0)) fail("a poll of the parts came back met while one was held");
        if (rec::flush_owed()) fail("a poll owed a flush");
        gate(true);
        if (!rec::wait_part(a)) fail("the part not submitted once let go");
        if (rec::take_flush_owed()) fail("a met wait owed a flush");
    } else if (c == "target") {   // (the flush owed sent by the part waited for)
        watchdog("the parts were not submitted");
        gate(false);
        replay_mu.lock();
        part(kA, {kGated}, 0);
        part(kB, {2.0f}, 1);
        const uint64_t c3 = part(kC, {3.0f}, 2);
        replay_mu.unlock();
        (void)rec::take_flush_owed();
        if (rec::g_rec.wait_part(c3, rec::B_PART, 30000000ull)) fail("a wait for a held part came back met");
        gate(true);
        if (!rec::wait_part(c3)) fail("the parts not submitted once let go");
        if (g_owed[0] != 0 || g_owed[1] != 0) fail("a part before the one waited for sent the flush owed");
        if (g_owed[2] != 1) fail("the part waited for did not send the flush owed");
        if (rec::flush_owed()) fail("the flush still owed after the part waited for");
    } else {
        fail("no such case: " + c);
    }
    pass(c);
}

TEST_CASE("the hand-off by part") {
    const char* ok[] = {"handoff", "settle", "queue", "slot", "slot_begin", "slot_begin_off", "timeout", "target", "retired",
                        "retired_off", "retired_drain", "retired_unrun", "retired_unpublished", "retired_no_recorder", "retired_on",
                        "reaper_retired", "reaper_retired_off", "reaper_retired_parent_off", "reaper_retired_unrun",
                        "env_retired_on", "env_retired_off", "env_reaper_retired_on", "env_reaper_retired_off",
                        "env_slot_begin_on", "env_slot_begin_off", "slot_reuse_fence",
                        "slot_reuse_batch", "slot_reuse_batch_flushed"};
    const std::pair<const char*, const char*> fatal[] = {
        {"slot_fail_graphics_reset", "FATAL: recording slot graphics vkResetCommandPool failed (-1)"},
        {"slot_fail_upload_reset", "FATAL: recording slot upload vkResetCommandPool failed (-1)"},
        {"slot_fail_graphics_begin", "FATAL: recording slot graphics vkBeginCommandBuffer failed (-1)"},
        {"slot_fail_upload_begin", "FATAL: recording slot upload vkBeginCommandBuffer failed (-1)"},
        {"slot_fail_device_lost", "DEVICE LOST: recording slot graphics vkBeginCommandBuffer failed (-4)"}};
    const auto run = [](const std::string& c, std::string* out) {
        return in_child([&] {
            ScopedEnv r("RX_VK_RECORDER", c.starts_with("env_") ? "thread" : nullptr),
                t("RX_VK_RECORDER_RETIRED", c == "env_retired_off" ? "0" : nullptr),
                rr("RX_VK_REAPER_RETIRED", c == "env_reaper_retired_off" ? "0" : nullptr),
                s("RX_VK_RECORDER_SLOT_BEGIN", c == "env_slot_begin_off" ? "0" : nullptr), p("RX_VK_RECORDER_PARTS", nullptr);
            return run_case(c);
        }, out);
    };
    for (const char* c : ok) {
        std::string out;
        const int rc = run(c, &out);
        INFO(c, "\n", out);
        CHECK(rc == 0);
    }
    for (const auto& [c, line] : fatal) {
        std::string out;
        const int rc = run(c, &out);
        INFO(c, "\n", out);
        CHECK(rc == 3);
        CHECK(out.find(std::string(line) + "\n") != std::string::npos);
    }
}

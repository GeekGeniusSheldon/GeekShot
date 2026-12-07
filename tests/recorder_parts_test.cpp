// RX_VK_RECORDER_PARTS, the hand-off by part, against a fake Vulkan (tests/test_recorder_parts.py builds it with the real vk_work.h,
// vk_recorder.h and vk_internal.h's QueueMutex): the recorder thread takes a whole part and makes its end and submit itself, so the
// producer never waits for it at a part's end, and what needs a part submitted waits for that. Deterministic: the recorder is held
// in a gated packet instead of timed, and a watchdog (3 s) ends a wait that should not happen, as a failure.
//
//   recorder_parts_test <case>    exits 0 on success, 1 on assertion failure, 3 on an injected slot fatal
//
//   handoff  two parts posted while the recorder is held in the first's packets: the producer neither waits at the part's
//            end nor at replay_mu's release; the driver sees each part's calls, then its end and submit, on the recorder thread,
//            in order; a wait for the second part returns only once it is submitted
//   settle   a fence wait on another thread reaches the driver only after the part handed over before it is submitted
//   queue    a thread about to take the queue's lock waits for the parts handed over; a thread holding it while the recorder
//            waits for it at a part's submit does not wait for the recorder (no deadlock), and the part goes on once it is let go
//   slot     a slot whose part is submitted resets its pool with another packet still in flight (OwnSlot without
//            RX_VK_RECORDER_OWN)
//   slot_begin      vk_replay.cpp's SlotBegin posted (RX_VK_RECORDER_SLOT_BEGIN) with another packet in flight: the post does not
//                   wait and publishes the packet; the driver sees the slot's resets and begins on the recorder, after the packet ahead and before the
//                   recording's first command; the packet is not counted as a part
//   slot_begin_off  =0: not posted; the fallback (OwnSlot) makes them on the producer at once
//   slot_fail_*     driver failures stop the packet at the failing reset or begin
//   slot_reuse_*    real begin_recording and recording_wait with separate part and GPU gates
//   env_slot_begin_on/_off  RX_VK_RECORDER_SLOT_BEGIN as mode_init reads it from the environment
//   timeout  a wait for a part with a deadline comes back unmet in time and owes the next part's submit one flush of what is held
//            (RX_VK_BATCH: a waiter's flush that came before its part was held); a poll does not wait, and owes none
//   target   that flush is owed by the part the waiter waited for: the parts submitted before it do not send it
//   retired  a pooled target's image and view destroyed within rec::Retired reach the driver with a packet in flight; the same
//            destroy outside it, and a buffer's within it, wait for the packet; _off: RX_VK_RECORDER_RETIRED=0, both wait;
//            _drain: the same with RX_VK_RECORDER_PARTS=0; _unrun: the mark after a packet in flight (one written after
//            the image was pooled): the destroy waits for it. env_retired_on/_off: the switch as mode_init reads it
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#include "vk_work.h"
#include "part_adaptive_fast.h"

namespace mkwvk {
thread_local uint64_t work_epoch = 0;   // (vk_work.h's counts, as vk_texture.cpp defines them)
thread_local bool other_work_since_barrier = true;
bool gprof_glue_on() { return false; }   // (vk_work.h's profiler glue, off as with RX_VK_PASS_TIMING under 3)
GprofGlue::GprofGlue(VkCommandBuffer c, const char* l) : cmd(c), label(l) {}
GprofGlue::~GprofGlue() {}
const char* const call_kind_names[kCallKinds] = {};   // (vk_work.h's call counts, off as without RX_VK_CALL_COUNT)
std::atomic<uint64_t> call_counts[kCallKinds];
bool call_count_on() { return false; }
void logf(const char* fmt, ...) {
    char b[1024];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    std::printf("LOG: %s\n", b);
}
#include "queue_mutex.inc"   // (vk_internal.h's queue_lock_hook and QueueMutex, cut from it by the Python side)
} // namespace mkwvk
namespace rec = mkwvk::rec;

// ---- the fake driver: every call a no-op, but for those below, which log what reached it, in order, and on which thread
template <class F>
struct Fake;
template <class R, class... A>
struct Fake<R(VKAPI_PTR*)(A...)> {
    static R VKAPI_CALL call(A...) {
        if constexpr (!std::is_void_v<R>) return R{};
    }
};
namespace vkx {
#define RX_FAKE(f) PFN_##f f = Fake<PFN_##f>::call;
RX_REC_CALLS(RX_FAKE, RX_FAKE)
RX_FAKE(vkBeginCommandBuffer) RX_FAKE(vkEndCommandBuffer) RX_FAKE(vkResetCommandPool) RX_FAKE(vkQueueSubmit2) RX_FAKE(vkWaitForFences)
RX_FAKE(vkGetQueryPoolResults) RX_FAKE(vkDestroyBuffer) RX_FAKE(vkDestroyDevice) RX_FAKE(vkGetSemaphoreCounterValue)
RX_FAKE(vkWaitSemaphores) RX_FAKE(vkGetQueueCheckpointDataNV) RX_FAKE(vkGetDeviceFaultInfoEXT) RX_FAKE(vkResetDescriptorPool)
RX_FAKE(vkDestroyDescriptorPool) RX_FAKE(vkResetFences) RX_FAKE(vkDestroyImage) RX_FAKE(vkDestroyImageView)
#undef RX_FAKE
} // namespace vkx

static std::mutex g_mu;
static std::condition_variable g_cv;
static bool g_gate_open = true;          // (a line width of kGated runs only once the gate is open)
static bool g_in_gate = false;           // (the recorder held at the gate, inside a kGated packet)
static std::vector<std::string> g_log;   // (what reached the driver, in order)
static std::thread::id g_main_id;
static bool g_off_main = true;           // (every end and submit made off the main thread: the recorder's)
static int g_slot_fail_at = 0, g_slot_calls = 0;
static VkResult g_slot_failure = VK_ERROR_OUT_OF_HOST_MEMORY;
constexpr float kGated = 7.0f;

static void note(const std::string& what) {
    std::lock_guard lk(g_mu);
    g_log.push_back(what);
}
[[noreturn]] static void fail(const std::string& what);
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
// (slot_reuse_*: the reused slot's previous part, and its GPU work, the gates the release thread opens. A slot's resets and
// begins before its GPU work is done are a fault, whichever thread makes them and whatever order the log shows: each
// noted by kind, and the release thread fails on them when it opens the gate)
static std::atomic<uint64_t> g_reuse_ticket{0};
static std::atomic<bool> g_gpu_waiting{false}, g_gpu_done{false}, g_early_reset{false}, g_early_begin{false};
static void slot_gate_open(std::atomic<bool>& early) {
    if (g_reuse_ticket && !g_gpu_done) early = true;
}
static VkResult VKAPI_CALL fake_reset_pool(VkDevice, VkCommandPool p, VkCommandPoolResetFlags) {
    slot_gate_open(g_early_reset);
    note("reset " + name(p));
    return slot_result();
}
static void VKAPI_CALL fake_destroy_buffer(VkDevice, VkBuffer b, const VkAllocationCallbacks*) { note("destroy " + name(b)); }
static void VKAPI_CALL fake_destroy_image(VkDevice, VkImage i, const VkAllocationCallbacks*) { note("destroy image " + name(i)); }
static void VKAPI_CALL fake_destroy_view(VkDevice, VkImageView v, const VkAllocationCallbacks*) { note("destroy view " + name(v)); }
static bool g_begin_on_main = false;   // (a command buffer's begin made on the main thread, the producer)
static VkResult VKAPI_CALL fake_begin(VkCommandBuffer cb, const VkCommandBufferBeginInfo*) {
    slot_gate_open(g_early_begin);
    if (std::this_thread::get_id() == g_main_id) g_begin_on_main = true;
    note("begin " + name(cb));
    return slot_result();
}

namespace mkwvk {
[[noreturn]] void device_lost(const char* why);
[[noreturn]] void fatal_end(const char* why);
#include "slot_begin.inc"   // (vk_replay.cpp's SlotBegin, cut from it by the Python side)
} // namespace mkwvk

static void gate(bool open) {
    {
        std::lock_guard lk(g_mu);
        g_gate_open = open;
    }
    g_cv.notify_all();
}
static std::vector<std::string> log_now() {
    std::lock_guard lk(g_mu);
    return g_log;
}
static int at(const std::vector<std::string>& l, const std::string& what) {
    for (size_t i = 0; i < l.size(); i++)
        if (l[i] == what) return (int)i;
    return -1;
}
[[noreturn]] static void pass(const std::string& c) {   // (_Exit: the recorder thread may still wait on this file's mutexes)
    std::printf("PASS %s\n", c.c_str());
    std::fflush(stdout);
    std::_Exit(0);
}
[[noreturn]] static void fail(const std::string& what) {
    std::printf("FAIL: %s\n", what.c_str());
    for (const std::string& l : log_now()) std::printf("  driver: %s\n", l.c_str());
    std::fflush(stdout);
    std::_Exit(1);
}
[[noreturn]] static void slot_fatal(const char* path, const char* why) {
    if (!g_slot_fail_at || g_slot_calls != g_slot_fail_at || std::this_thread::get_id() == g_main_id)
        fail("slot failure did not reach the fatal path on the recorder at the injected operation");
    std::printf("%s: %s\n", path, why);
    std::fflush(stdout);
    std::_Exit(3);
}
void mkwvk::device_lost(const char* why) { slot_fatal("DEVICE LOST", why); }
void mkwvk::fatal_end(const char* why) { slot_fatal("FATAL", why); }
static void watchdog(const char* what) {   // (3 s, then the case fails: a wait that should not happen)
    std::thread([what] {
        std::this_thread::sleep_for(std::chrono::seconds(3));
        fail(std::string("watchdog: ") + what);
    }).detach();
}
static bool soon(bool (*ok)()) {   // (up to 2 s)
    for (int i = 0; i < 200; i++) {
        if (ok()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return ok();
}

static const VkCommandBuffer kA = (VkCommandBuffer)(uintptr_t)0xA0, kB = (VkCommandBuffer)(uintptr_t)0xB0,
                             kC = (VkCommandBuffer)(uintptr_t)0xC0;
static const VkDevice kDev = (VkDevice)(uintptr_t)0x20;
static const VkQueue kQueue = (VkQueue)(uintptr_t)0x30;
static rec::DrainingMutex replay_mu;
static mkwvk::QueueMutex queue_mu;   // (the replay's queue's: the one a part's submit takes, as dev.present_mu)

static const VkFence kSlotFence = (VkFence)(uintptr_t)0xF0;
static const VkSemaphore kBatchTimeline = (VkSemaphore)(uintptr_t)0xF1;
static constexpr uint64_t kBatchValue = 7;
static bool g_reuse_batch;

namespace mkwvk {
#include "recording_state.inc"
// Stand-ins for replay state and bookkeeping outside slot reuse.
static struct {
    VkDevice device = kDev;
    QueueMutex present_mu;
} dev;
static const VkSemaphore batch_tl = kBatchTimeline;
static uint64_t batch_flushed;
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
[[maybe_unused]] static int64_t st_wait_ns;   // (begin_recording's count, read by nothing here)
static uint64_t rec_part_next;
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
static void memory_recording_part(uint64_t) {}
static uint64_t completed() { return 0; }
static void memory_recording_value(uint64_t, uint64_t) {}
static void texture_complete_writes(uint64_t) {}
static void texture_begin_recording(VkCommandBuffer, uint64_t) {}
static void draw_begin_recording(int, VkCommandBuffer, uint64_t) {}
#define PROF(...) ((void)0)
#include "recording_reuse.inc"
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
    if (g_reuse_batch || device != kDev || n != 1 || fences[0] != kSlotFence || all != VK_TRUE)
        fail("the replay waited for the wrong slot fence");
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

static void reuse_slot(bool batched, bool already_flushed) {
    using namespace mkwvk;
    g_reuse_batch = batched;
    vkx::vkWaitForFences = reuse_wait_fence;
    vkx::vkWaitSemaphores = reuse_wait_batch;
    vkx::vkResetFences = reuse_reset_fence;
    replay_mu.lock();
    Recording& r = recordings[0];
    r.pool = (VkCommandPool)(uintptr_t)0xE0;
    r.upload_pool = (VkCommandPool)(uintptr_t)0xE1;
    r.cmd = kA;
    r.upload_bufs.push_back(kB);
    r.fence = kSlotFence;
    if (&begin_recording(1) != &r || r.value != 1) fail("first use did not mark the recording slot used");
    rec::t_prod->flush();
    if (!soon([] { return rec::g_rec.R.load() == rec::g_rec.W.load(); })) fail("the first recording did not reach the driver");
    {
        std::lock_guard lk(g_mu);
        g_log.clear();
    }

    gate(false);
    vkCmdSetLineWidth(kC, kGated);
    rec_ticket[0] = rec::post_part([batched, already_flushed] {
        Recording& r = recordings[0];   // (a global's: no capture, as clang's -Wunused-lambda-capture would have it)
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
        // (the recorder idle before the GPU work completes: a slot's startup posted early has reached the driver by then)
        if (!soon([] { return rec::g_rec.R.load() == rec::g_rec.W.load(); })) fail("the recorder did not go idle during the GPU wait");
        if (g_early_reset || g_early_begin)   // (each kind on its own: a gate lost in either fake shows)
            fail(std::string("the slot's resets and begins reached the driver before its GPU work completed (") +
                 (g_early_reset ? "a reset" : "no reset") + ", " + (g_early_begin ? "a begin" : "no begin") + ")");
        {
            std::lock_guard lk(g_mu);
            g_gpu_done = true;
        }
        g_cv.notify_all();
    });
    if (&begin_recording(2) != &r || r.value != 2 || r.submitted || r.batch)
        fail("reuse did not retire the previous submission and mark the slot used again");
    release.join();
    rec::t_prod->flush();
    if (!soon([] { return rec::g_rec.R.load() == rec::g_rec.W.load(); })) fail("the reused recording did not reach the driver");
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

static std::atomic<int> g_owed[3] = {-1, -1, -1};   // (target: each part's take_flush_owed(), as part_submit asks it)
/// A part's end and submit, as vk_replay.cpp's part_submit makes them: through vk_work.h's macros, under the queue's lock
struct PartEnd {
    VkCommandBuffer cb;
    int idx;   // (-1, or where it keeps whether its submit owed a flush)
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
/// (the producer) a part of cb: its line widths, then its end and submit handed over; the part's number
static uint64_t part(VkCommandBuffer cb, std::initializer_list<float> widths, int idx = -1) {
    for (float w : widths) vkCmdSetLineWidth(cb, w);
    const uint64_t t = rec::post_part(PartEnd{cb, idx});
    if (!t) fail("post_part did not take the part");
    return t;
}
/// (retired) a packet in flight, the recorder held in it, then call() on the producer: whether what call() made reached the
/// driver (`seen`) before the packet ran. A call that waits for the recorder lets the packet go itself (producer_waits)
static void producer_waits() {
    note("producer waits");
    gate(true);
}
static uint64_t g_mark = 0;   // (retired: the ring's mark as pool_put keeps it)
static bool before_packet(const std::string& seen, void (*call)(), bool publish = true) {   // (publish false: written, not flushed)
    {
        std::lock_guard lk(g_mu);
        g_log.clear();
    }
    gate(false);
    vkCmdSetLineWidth(kC, kGated);
    if (publish) {   // (the call made once the recorder is inside the packet: what it published of its position then)
        rec::t_prod->flush();
        if (!soon([] {
                std::lock_guard lk(g_mu);
                return g_in_gate;
            }))
            fail("the recorder did not reach the held packet");
    }
    call();
    gate(true);
    if (!soon([] { return rec::g_rec.R.load() == rec::g_rec.W.load(); })) fail("the recorder did not run the packet");
    const std::vector<std::string> l = log_now();
    const int s = at(l, seen), p = at(l, "line 192 7");
    if (s < 0 || p < 0) fail("the call (" + seen + ") or the packet never reached the driver");
    return s < p;
}
static void warm_up() {   // (the recorder started, idle)
    replay_mu.lock();
    vkCmdSetLineWidth(kC, 1.0f);
    rec::t_prod->flush();
    replay_mu.unlock();
    if (!soon([] { return rec::g_rec.R.load() == rec::g_rec.W.load(); })) fail("the recorder did not start");
    std::lock_guard lk(g_mu);
    g_log.clear();
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string c = argv[1];
    g_main_id = std::this_thread::get_id();
    vkx::vkCmdSetLineWidth = fake_line;
    vkx::vkEndCommandBuffer = fake_end;
    vkx::vkQueueSubmit2 = fake_submit;
    vkx::vkWaitForFences = fake_wait_fences;
    vkx::vkResetCommandPool = fake_reset_pool;
    vkx::vkDestroyBuffer = fake_destroy_buffer;
    vkx::vkDestroyImage = fake_destroy_image;
    vkx::vkDestroyImageView = fake_destroy_view;
    vkx::vkBeginCommandBuffer = fake_begin;
    rec::g_stats_log = false;
    rec::g_parts = c != "retired_drain";   // (retired_drain: RX_VK_RECORDER_PARTS=0's waits)
    rec::g_retired = c != "env_retired_on";   // (mode_init's on, for the cases that set the mode themselves; each env case
                                              // starts from the value it must not end with)
    rec::g_slot_begin = c != "env_slot_begin_on";   // (on, for the cases that set the mode themselves; each env case starts
                                                    // from the value it must not end with)
    rec::set_mode(rec::THREAD);
    mkwvk::queue_lock_hook = rec::queue_lock_event;
    warm_up();

    if (c.starts_with("slot_reuse_")) {
        watchdog("slot reuse did not complete");
        reuse_slot(c != "slot_reuse_fence", c == "slot_reuse_batch_flushed");
        pass(c);
    }
    if (c == "handoff") {
        watchdog("the producer waited for the recorder at a part's end, or a part was never submitted");
        gate(false);
        replay_mu.lock();
        const uint64_t a = part(kA, {1.0f, kGated});   // (the recorder held in it)
        const uint64_t b = part(kB, {2.0f});           // (made while the first part's packets have not all run)
        replay_mu.unlock();                            // (and no wait here either)
        if (rec::g_rec.prod_n.load()) fail("the producer waited for the recorder");
        if (rec::g_rec.parts_done.load()) fail("a part counted done while its packets were held");
        std::atomic<bool> back{false};
        std::thread t([&] { rec::wait_part(b), back = true; });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (back) fail("the wait for the second part came back before it was submitted");
        gate(true);
        t.join();
        const std::vector<std::string> l = log_now();
        const std::vector<std::string> want = {"line 160 1", "line 160 7", "end 160", "submit 160", "line 176 2", "end 176", "submit 176"};
        if (l != want) fail("the driver did not see each part's calls, then its end and submit, in order");
        if (!g_off_main) fail("a part's end or submit made on the producer, not the recorder");
        if (rec::g_rec.parts_done.load() < b || a + 1 != b) fail("the parts' numbers");
        pass(c);
    }
    if (c == "settle") {
        watchdog("the fence wait never came back");
        gate(false);
        replay_mu.lock();
        part(kA, {kGated});
        replay_mu.unlock();
        std::thread t([] {   // (a thread without replay_mu)
            const VkFence f = (VkFence)(uintptr_t)0xF0;
            vkWaitForFences(kDev, 1, &f, VK_TRUE, 0);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (at(log_now(), "fence wait") >= 0) fail("the fence wait reached the driver before the part's submit");
        gate(true);
        t.join();
        const std::vector<std::string> l = log_now();
        if (!(0 <= at(l, "submit 160") && at(l, "submit 160") < at(l, "fence wait"))) fail("the fence wait came before the part's submit");
        pass(c);
    }
    if (c == "queue") {
        watchdog("a deadlock between the queue's lock and the recorder");
        // (1) the lock's taker waits for the part handed over before it
        gate(false);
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
        {
            const std::vector<std::string> l = log_now();
            if (!(0 <= at(l, "submit 160") && at(l, "submit 160") < at(l, "locked"))) fail("the queue's lock taken before the part's submit");
        }
        // (2) a holder of the lock does not wait for a recorder that waits for it
        queue_mu.lock();
        std::thread p([] {   // (the producer, its part's submit to wait for the lock held above)
            replay_mu.lock();
            part(kB, {2.0f});
            vkCmdSetLineWidth(kC, 3.0f);   // (after the part: published only at the next one, or a boundary)
            rec::t_prod->flush();
            replay_mu.unlock();
        });
        p.join();
        if (!soon([] { return rec::g_rec.at_queue.load(); })) fail("the recorder did not come to the queue's lock");
        vkDestroyBuffer(kDev, (VkBuffer)(uintptr_t)0xD0, nullptr);   // (a boundary without replay_mu: waits for what was published)
        if (!rec::g_rec.escapes.load()) fail("the wait under the queue's lock was not given up");
        queue_mu.unlock();
        if (!soon([] { return rec::g_rec.parts_done.load() >= 2; })) fail("the part did not go on once the lock was let go");
        pass(c);
    }
    if (c == "slot") {
        watchdog("a slot's own reset waited for the recorder held in another packet");
        replay_mu.lock();
        const uint64_t a = part(kA, {1.0f});
        const uint64_t end_pos = rec::produced();   // (as post_part_submit keeps it)
        rec::wait_part(a);
        gate(false);
        vkCmdSetLineWidth(kC, kGated);   // (in flight, the recorder held in it)
        rec::t_prod->flush();
        rec::slot_begin(end_pos);
        {
            rec::OwnSlot own;
            vkResetCommandPool(kDev, (VkCommandPool)(uintptr_t)0xE0, 0);
        }
        rec::slot_done();
        if (at(log_now(), "reset 224") < 0) fail("the slot's reset did not reach the driver with a packet in flight");
        gate(true);
        replay_mu.unlock();
        pass(c);
    }
    if (c == "env_retired_on" || c == "env_retired_off") {   // (the switch as the renderer reads it: the Python side sets the env)
        if (rec::mode_init() != rec::THREAD) fail("RX_VK_RECORDER=thread not read");
        if (rec::g_retired != (c == "env_retired_on")) fail("RX_VK_RECORDER_RETIRED not read as the renderer reads it");
        pass(c);
    }
    if (c == "retired_unpublished") {   // (the packet written, not published yet, when the image was pooled: its mark is after it)
        watchdog("a destroy did not come back");
        rec::g_test_producer_waits = producer_waits;
        replay_mu.lock();
        if (before_packet("destroy image 226", [] {
                rec::Retired retired(rec::ring_mark());   // (pool_put's mark: the ring's write position, the packet before it)
                vkDestroyImage(kDev, (VkImage)(uintptr_t)0xE2, nullptr);
            }, false))
            fail("a destroy within Retired made before the recorder ran a packet written before its mark");
        if (before_packet("destroy view 225", [] {
                rec::Retired retired(rec::ring_mark());
                vkDestroyImageView(kDev, (VkImageView)(uintptr_t)0xE1, nullptr);
            }, false))
            fail("a view's destroy within Retired made before the recorder ran a packet written before its mark");
        replay_mu.unlock();
        pass(c);
    }
    if (c == "retired_on") {   // (do_present's keep: the recorder thread with the switch on and its ring not broken)
        if (!rec::retired_on()) fail("retired_on off with the recorder thread and the switch on");
        rec::g_retired = false;
        if (rec::retired_on()) fail("retired_on with RX_VK_RECORDER_RETIRED=0");
        rec::g_retired = true;
        rec::g_rec.broken.store(true);
        const bool broken_on = rec::retired_on();
        rec::g_rec.broken.store(false);
        if (broken_on) fail("retired_on with the recorder broken (every call made directly)");
        pass(c);
    }
    if (c == "retired_no_recorder") {   // (no producer on this thread, as with the recorder off: nothing to skip or read)
        if (rec::t_prod) fail("a producer on a thread that holds no replay lock");
        {
            rec::Retired retired(rec::ring_mark());
            if (rec::t_retired) fail("Retired with no producer skips a wait");
        }
        {
            rec::Retired retired(0);
            if (rec::t_retired) fail("Retired with no producer skips a wait");
        }
        pass(c);
    }
    if (c == "retired_unrun") {   // (a packet written before the image was pooled, still in the ring: the recorder not past its mark)
        watchdog("a destroy did not come back");
        rec::g_test_producer_waits = producer_waits;
        replay_mu.lock();
        if (before_packet("destroy image 226", [] {
                rec::Retired retired(rec::ring_mark());   // (pool_put's mark, after the held packet: none names the image after it,
                                                          // test_retired_sources' present check)
                vkDestroyImage(kDev, (VkImage)(uintptr_t)0xE2, nullptr);
            }))
            fail("a destroy within Retired made before the recorder ran past its mark");
        if (before_packet("destroy view 225", [] {
                rec::Retired retired(rec::ring_mark());
                vkDestroyImageView(kDev, (VkImageView)(uintptr_t)0xE1, nullptr);
            }))
            fail("a view's destroy within Retired made before the recorder ran past its mark");
        if (rec::t_retired) fail("Retired's scope outlived it");
        replay_mu.unlock();
        pass(c);
    }
    if (c == "retired" || c == "retired_off" || c == "retired_drain") {   // (RX_VK_RECORDER_RETIRED: a pooled target's destroys)
        watchdog("a destroy did not come back");
        const bool on = c != "retired_off";
        rec::g_retired = on;
        rec::g_test_producer_waits = producer_waits;
        replay_mu.lock();
        g_mark = rec::ring_mark();   // (pooled now, the recorder idle: past it from here on)
        const bool view = before_packet("destroy view 225", [] {
            rec::Retired retired(g_mark);
            vkDestroyImageView(kDev, (VkImageView)(uintptr_t)0xE1, nullptr);
        });
        const bool image = before_packet("destroy image 226", [] {
            rec::Retired retired(g_mark);
            vkDestroyImage(kDev, (VkImage)(uintptr_t)0xE2, nullptr);
        });
        if (on && !(view && image)) fail("a destroy within Retired waited for the recorder");
        if (!on && (view || image)) fail("RX_VK_RECORDER_RETIRED=0: a destroy within Retired made without the wait");
        if (before_packet("destroy image 226", [] { vkDestroyImage(kDev, (VkImage)(uintptr_t)0xE2, nullptr); }))
            fail("an image's destroy outside Retired made without the wait");
        if (before_packet("destroy view 225", [] { vkDestroyImageView(kDev, (VkImageView)(uintptr_t)0xE1, nullptr); }))
            fail("a view's destroy outside Retired made without the wait");
        if (before_packet("destroy 208", [] {
                rec::Retired retired(g_mark);
                vkDestroyBuffer(kDev, (VkBuffer)(uintptr_t)0xD0, nullptr);
            }))
            fail("a buffer's destroy within Retired made without the wait");
        if (rec::t_retired) fail("Retired's scope outlived it");
        replay_mu.unlock();
        pass(c);
    }
    if (c == "env_slot_begin_on" || c == "env_slot_begin_off") {   // (the switch as the renderer reads it: the Python side sets the env)
        if (rec::mode_init() != rec::THREAD) fail("RX_VK_RECORDER=thread not read");
        if (rec::g_slot_begin != (c == "env_slot_begin_on")) fail("RX_VK_RECORDER_SLOT_BEGIN not read as the renderer reads it");
        pass(c);
    }
    if (c == "slot_begin" || c == "slot_begin_off" || c.starts_with("slot_fail_")) {
        watchdog("a slot's resets and begins waited for the recorder held in another packet");
        const bool on = c != "slot_begin_off";
        if (c == "slot_fail_graphics_reset") g_slot_fail_at = 1;
        if (c == "slot_fail_upload_reset") g_slot_fail_at = 2;
        if (c == "slot_fail_graphics_begin" || c == "slot_fail_device_lost") g_slot_fail_at = 3;
        if (c == "slot_fail_upload_begin") g_slot_fail_at = 4;
        if (c == "slot_fail_device_lost") g_slot_failure = VK_ERROR_DEVICE_LOST;
        rec::g_slot_begin = on;
        replay_mu.lock();
        const uint64_t a = part(kA, {1.0f});
        const uint64_t end_pos = rec::produced();   // (as post_part_submit keeps it)
        rec::wait_part(a);
        const uint64_t done0 = rec::g_rec.parts_done.load(), sent0 = rec::g_rec.parts_sent.load();
        {
            std::lock_guard lk(g_mu);
            g_log.clear();
        }
        gate(false);
        vkCmdSetLineWidth(kC, kGated);   // (in flight, the recorder held in it)
        rec::t_prod->flush();
        rec::slot_begin(end_pos);
        const mkwvk::SlotBegin sb{kDev, (VkCommandPool)(uintptr_t)0xE0, (VkCommandPool)(uintptr_t)0xE1, kA, kB};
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
        if (!soon([] { return rec::g_rec.R.load() == rec::g_rec.W.load(); })) fail("the recorder did not run the packets");
        replay_mu.unlock();
        const std::vector<std::string> l = log_now();
        const std::vector<std::string> want =
            on ? std::vector<std::string>{"line 192 7", "reset 224", "reset 225", "begin 160", "begin 176", "line 160 5"}
               : std::vector<std::string>{"reset 224", "reset 225", "begin 160", "begin 176", "line 192 7", "line 160 5"};
        if (l != want) fail(on ? "the driver did not see the slot's resets and begins after the packet ahead and before the recording's first command"
                               : "the fallback's resets and begins did not reach the driver at once");
        if (g_begin_on_main == on) fail(on ? "the begins made on the producer, not the recorder" : "the fallback's begins not made on the producer");
        if (rec::g_rec.parts_done.load() != done0) fail("the slot's packet counted as a part");
        if (rec::g_rec.parts_sent.load() != sent0) fail("the slot's packet counted as a part sent (a wait for it never met)");
        pass(c);
    }
    if (c == "timeout") {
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
        if (rec::flush_owed()) fail("a poll owed a flush (the game polls many times a frame: every part would send the batch)");
        gate(true);
        if (!rec::wait_part(a)) fail("the part not submitted once let go");
        if (rec::take_flush_owed()) fail("a met wait owed a flush");
        pass(c);
    }
    if (c == "target") {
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
        pass(c);
    }
    fail("no such case: " + c);
}

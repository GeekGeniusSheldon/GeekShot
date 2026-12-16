// Skip Upscaler Wait's frame limiter rule (vk_replay.cpp skip_tail_on, _before_dispatch, _wait, cut): the game's wait ends
// once the GPU has done the frame up to its upscale, only where that part holds the frame's effects; else as before (-1).
#include "self_run.h"
#include "std_all.h"
#include <condition_variable>
#include <set>
#include <utility>
typedef int VkCommandBuffer;
static bool env1(const char* n) { const char* e = getenv(n); return e && *e == '1'; }
static std::atomic<int> logged{0};
static void logf(const char*, ...) { logged++; }
// (the device: VRAM mirrors, each part's uniform updates at its end, a part's end before a plain draw only; the row)
static bool memory_mirrors_on() { return env1("MIRRORS"); }
static struct { struct { bool split_ub_flush, split_before_draw; } policy; } dev = {{env1("UB"), env1("DRAWS_ONLY")}};
std::atomic<int> skip_tail_want{0};   // (the row, as the menu publishes it)
#include "cut/skip_tail_before_draw.inc"
// (the replay's state the rule reads)
struct Prog { uint64_t serial = 0; struct { uint64_t data = 0; } sd[1]; };
struct NvnState { bool has_prog = false; Prog prog; };
struct Rec { uint64_t part = 0; };
static Rec rec_one, *rec_cur = &rec_one;
static int rec_parts = 0;
static const int kMaxParts = 256;
static uint64_t rec_cur_value = 0;
static bool dump_on() { return false; }
static int splits = 0;
void split_part(VkCommandBuffer&) { splits++, rec_parts++, rec_cur->part++; }
std::atomic<uint64_t> skip_tail_serial{0}, skip_tail_code{0}, skip_tail_presented{0};
std::mutex rec_map_mu;
std::condition_variable rec_map_cv;
static std::map<uint64_t, uint64_t> value_rec;   // (value -> its first part)
static uint64_t in_place = 0;                    // (the newest part that read guest memory in place)
static uint64_t memory_in_place_part() { return in_place; }
static std::atomic<int> blocked_n{0};
// (the render thread's fences per queue, queue_fences.h: the values known as a queue's submission, and those recorded whole)
static bool queue_fences = false;
static std::set<uint64_t> known_values, whole_values;
static bool async_queue_fences_on() { return queue_fences; }
static struct { bool known(uint64_t f) { return known_values.count(f) != 0; } } fences_;
static auto& async_fences() { return fences_; }
static bool async_wait_whole(uint64_t f, uint64_t) { return whole_values.count(f) != 0; }
// (the render thread's queue: the jobs handed over with their values, and the newest done)
enum { FR_WAIT = 1 };
static bool async = false;
static bool async_on() { return async; }
static std::mutex q_mu;
static std::condition_variable q_idle, q_cv;
static std::deque<std::pair<uint64_t, uint64_t>> handed_values;
static uint64_t q_done = 0, gate_upto = 0;
static struct { int64_t fences = 0; } gate_st;
static bool gate_on() { return false; }
static void gate_need_value(uint64_t) {}
static void rt_ready_note() {}   // (RX_VK_RT_HOME's wake stamp and its rescue in the wait: test_rt_pin's)
template <class Cv, class P>
static bool rt_held_wait_until(std::unique_lock<std::mutex>& lk, Cv& cv, std::chrono::steady_clock::time_point end, P done) {
    return cv.wait_until(lk, end, done);
}
static uint64_t queue_flush_for(int, uint64_t) { return 0; }
// (the GPU: parts done up to gpu_done; vk_part_or_next_wait's answer for the part, as the timeline would give it)
static std::atomic<uint64_t> gpu_done{0};
static int vk_part_or_next_wait(uint64_t part, uint64_t timeout_ns) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeout_ns);
    while (gpu_done.load() < part) {
        if (!timeout_ns || std::chrono::steady_clock::now() >= end) return 0;
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    return 1;
}
bool skip_tail_on();
#include "cut/skip_tail_note.inc"
#include "cut/skip_tail_on.inc"
#include "cut/skip_tail_wait.inc"
static int fails = 0;
#define EXPECT(c, what) do { if (!(c)) { printf("FAIL: %s (line %d)\n", what, __LINE__); fails++; } } while (0)
static NvnState upscale_state(uint64_t serial, uint64_t code) { NvnState s; s.has_prog = true; s.prog.serial = serial; s.prog.sd[0].data = code; return s; }
static void reset() {
    { std::lock_guard lk(skip_tail_mu); skip_tail_parts.clear(); }
    value_rec.clear(), in_place = 0, blocked_n = 0, async = false, handed_values.clear(), q_done = 0;
    skip_tail_presented = 0, gpu_done = 0, rec_one.part = 1, rec_parts = 0, splits = 0;
}
// (frame `value` recorded up to its upscale: the upscale's dispatch in part `part`, which ends right before it)
static void frame_to_upscale(uint64_t value, uint64_t part) {
    VkCommandBuffer cmd = 0;
    rec_cur_value = value, rec_one.part = part;
    skip_tail_before_dispatch(cmd, upscale_state(7, 9));
}
static const uint64_t kLong = 2000000000ull, kShort = 3000000ull;   // (2 s; 3 ms)
static int run_case(const char* name) {
    const std::string mode = name;
    VkCommandBuffer cmd = 0;
    skip_tail_note_upscale(7, 9);   // (the gameplay upscale's program: serial 7, code 9)
    if (mode != "on") {   // (the row off, or a device that cannot: the old wait, and no part ended before the upscale)
        skip_tail_want = mode == "row-off" ? 0 : 1;
        reset();
        frame_to_upscale(5, 10);
        EXPECT(splits == 0, "no part ended before the upscale");
        gpu_done = 100;
        EXPECT(skip_tail_wait(5, 0) == -1 && skip_tail_wait(5, kShort) == -1, "the frame limiter waits as before");
        return fails ? 1 : 0;
    }
    skip_tail_want = 1;
    // the part ends right before the upscale's own program, and nowhere else
    reset();
    rec_cur_value = 5, rec_one.part = 10;
    skip_tail_before_dispatch(cmd, upscale_state(8, 9));
    skip_tail_before_dispatch(cmd, upscale_state(7, 3));
    NvnState none;
    skip_tail_before_dispatch(cmd, none);
    EXPECT(splits == 0, "another program's dispatch ends no part");
    skip_tail_before_dispatch(cmd, upscale_state(7, 9));
    EXPECT(splits == 1 && rec_one.part == 11, "the upscale's dispatch begins a part of its own");
    // the part done: the frame is done up to its upscale
    EXPECT(skip_tail_wait(5, 0) == 0, "a poll before the part is done: not yet (0)");
    EXPECT(skip_tail_wait(5, kShort) == -1, "a wait out of time: as before (-1)");
    gpu_done = 10;
    EXPECT(skip_tail_wait(5, 0) == 1 && skip_tail_wait(5, kLong) == 1, "the part before the upscale done: the frame waited for (1)");
    // the fence's own frame's part only: the frame before's or after's part is not this frame's
    reset();
    frame_to_upscale(4, 8);
    frame_to_upscale(6, 12);
    gpu_done = 100;
    EXPECT(skip_tail_wait(5, 0) == 0, "no part of frame 5 noted: a poll is not answered by frame 4's nor frame 6's part");
    value_rec[6] = 12;
    EXPECT(skip_tail_wait(5, 0) == -1, "frame 6 recorded with no part of frame 5: as before (-1)");
    // a frame with no upscale (a menu, a movie): its present replayed with no part noted
    reset();
    frame_to_upscale(4, 8);
    skip_tail_presented = 5;
    EXPECT(skip_tail_wait(5, kLong) == -1, "frame 5 presented with no upscale: as before (-1)");
    // nothing noted, nothing presented, out of time: as before, not a timeout to the game
    reset();
    EXPECT(skip_tail_wait(5, kShort) == -1, "no part and no present before the time is out: as before (-1)");
    // guest memory read in place after the part: the tail reads guest memory itself
    reset();
    frame_to_upscale(5, 10);
    gpu_done = 100;
    in_place = 12;
    EXPECT(skip_tail_wait(5, kLong) == -1, "guest memory read in place after the part: as before (-1)");
    in_place = 10;
    EXPECT(skip_tail_wait(5, kLong) == 1, "read in place no later than the part: the frame waited for (1)");
    // a submission stopped at an event wait (the rest of its recording not made): as before where a part since the frame before's
    // read guest memory in place
    reset();
    frame_to_upscale(4, 8);
    frame_to_upscale(5, 10);
    gpu_done = 100;
    blocked_n = 1, in_place = 9;
    EXPECT(skip_tail_wait(5, kLong) == -1, "stopped, memory read in place since the frame before's part: as before (-1)");
    in_place = 7;
    EXPECT(skip_tail_wait(5, kLong) == 1, "stopped, no memory read in place since the frame before's part: the frame waited for (1)");
    blocked_n = 0, in_place = 9;
    EXPECT(skip_tail_wait(5, kLong) == 1, "not stopped, read in place before the part: the frame waited for (1)");
    // the render thread's fences per queue: the frame's own submission stopped still or its tail not recorded yet, its tail's
    // reads in place not known: the stopped rule, as before only where a part since the frame before's read guest memory in place
    reset();
    frame_to_upscale(4, 8);
    frame_to_upscale(5, 10);
    gpu_done = 100;
    queue_fences = true, known_values = {5}, in_place = 9;
    EXPECT(skip_tail_wait(5, kLong) == -1, "not recorded whole, memory read in place since the frame before's part: as before (-1)");
    in_place = 7;
    EXPECT(skip_tail_wait(5, kLong) == 1, "not recorded whole, no memory read in place since the frame before's part: the frame waited for (1)");
    whole_values = {5}, in_place = 9;
    EXPECT(skip_tail_wait(5, kLong) == 1, "recorded whole, read in place before the part: the frame waited for (1)");
    known_values.clear(), whole_values.clear();
    EXPECT(skip_tail_wait(5, kLong) == 1, "not kept any more, as the main timeline has passed it: the frame waited for (1)");
    queue_fences = false;
    // the render thread: the frame's jobs handed over and run first
    reset();
    frame_to_upscale(5, 10);
    gpu_done = 100;
    async = true, handed_values = {{4, 99}, {5, 100}, {6, 101}};
    q_done = 99;
    EXPECT(skip_tail_wait(5, 0) == 0, "frame 5's last job not run: a poll is not yet (0)");
    EXPECT(skip_tail_wait(5, kShort) == -1, "frame 5's last job not run in time: as before (-1)");
    q_done = 100;
    EXPECT(skip_tail_wait(5, kLong) == 1, "frame 5's jobs run: the frame waited for (1)");
    // a limiter waiting hears a part noted on another thread
    reset();
    gpu_done = 100;
    {
        const auto t0 = std::chrono::steady_clock::now();
        std::thread note([] { std::this_thread::sleep_for(std::chrono::milliseconds(20)); frame_to_upscale(5, 10); });
        const int r = skip_tail_wait(5, kLong);
        note.join();
        const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        EXPECT(r == 1 && ms < 500, "a part noted while the limiter waits: heard, the frame waited for (1)");
    }
    // the newest 64 parts kept
    reset();
    for (uint64_t v = 1; v <= 70; v++) frame_to_upscale(v, 2 * v + 10);
    gpu_done = 1000;
    {
        std::lock_guard lk(skip_tail_mu);
        EXPECT(skip_tail_parts.size() == 64 && skip_tail_parts.front().first == 7, "the newest 64 parts kept");
    }
    EXPECT(skip_tail_wait(70, 0) == 1, "the newest frame's part found");
    return fails ? 1 : 0;
}

TEST_CASE("Skip Upscaler Wait: the frame waited for up to its upscale only where that part is known, as before elsewhere") {
    const struct { const char *mode, *mirrors, *ub, *draws_only; } runs[] = {
        {"on", "1", "1", "0"}, {"row-off", "1", "1", "0"}, {"no-mirrors", "0", "1", "0"}, {"no-ub", "1", "0", "0"}, {"intel", "1", "1", "1"}};
    for (const auto& r : runs) {
        ScopedEnv m("MIRRORS", r.mirrors), u("UB", r.ub), d("DRAWS_ONLY", r.draws_only);
        CAPTURE(r.mode);
        const SelfRun got = run_self(r.mode);
        CHECK_MESSAGE(got.status == 0, got.out);
    }
}

LS_SELF_MAIN(run_case)

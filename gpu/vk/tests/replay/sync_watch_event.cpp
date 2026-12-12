// RX_VK_SYNC_WATCH_EVENT (vk_replay.cpp sync_watch and its kick, update_blocked, event_signal_queued, GpuWaiter: cut):
// the watch of queues stopped at an event wait sleeps until there is something for it, not every millisecond. A process
// a case (the watch runs for good): idle, a CPU signal, a race, guest-memory events, a GPU wait, a restop, overflow,
// Threaded rendering, the switch off; then the switch's read and the submit's order.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include <climits>
#include <condition_variable>
#include <utility>
#include "hold_gpu.h"

static std::atomic<int> failures{0};
#define EXPECT(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); failures++; } } while (0)
namespace mkwvk {
int GetCurrentThread() { return 0; }
void SetThreadDescription(int, const wchar_t*) {}
std::atomic<int> sleeps{0};
void Sleep(int ms) { sleeps++; std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
bool switch_on = true;
bool env_on_or(const char* name, int) { EXPECT(!std::strcmp(name, "RX_VK_SYNC_WATCH_EVENT")); return switch_on; }
template <class... T> void logf(const char*, T...) {}
std::atomic<int> hold{60};
int hold_ms() { return hold; }
// (the game's settings at the start, game/settings_abi.h: hold_gpu_ms 0, Auto, its 1000 ms, as RX_VK_HOLD_GPU_MS unset was)
struct { int hold_gpu_ms = 0; } start_settings;
const auto& settings_start() { return start_settings; }
std::mutex sync_order_mu;
std::atomic<int> blocked_n{0};
std::chrono::steady_clock::time_point blocked_since;
std::atomic<uint64_t> ev_cpu_signals{0}, ev_cpu_settled{0};
std::atomic<bool> ev_wait_in_memory{false};
// (the order's stand-ins: a look, a drain)
using Clock = std::chrono::steady_clock;
std::atomic<int> looks{0}, drains{0};
std::atomic<int64_t> look_ns[4096], drain_ns{0};
int64_t ns_now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }
void burst_begin(uint64_t) {}
void schedule() {   // (a look: the CPU's signals settled)
    look_ns[looks.load() & 4095] = ns_now();
    looks++;
    ev_cpu_settled.store(ev_cpu_signals.load());
}
void burst_end() {}
struct QueueRun {
    bool waiting = false, mem = false;   // (stopped; at an event whose value is guest memory's)
    bool blocked() const { return waiting; }
};
std::unordered_map<uint64_t, QueueRun> qruns;
void drain(int) {
    drains++, drain_ns = ns_now();
    for (auto& [queue, q] : qruns) q.waiting = false;
}
bool waits_on_memory_event() {
    for (const auto& [queue, q] : qruns)
        if (q.waiting && q.mem) return true;
    return false;
}
struct nvn_tex {};
struct nvn_prog {};
std::mutex held_mu;
std::vector<nvn_tex> held_tex_releases;
std::vector<nvn_prog> held_prog_releases;
void do_texture_released(const nvn_tex*) {}
void do_program_released(const nvn_prog*) {}
// (event_signal_queued's: the replay on the submitting thread; the job half is never taken)
bool async_on() { return false; }
std::mutex ev_cpu_mu;
std::vector<std::pair<uint64_t, uint32_t>> ev_cpu_pending;
std::unordered_map<uint64_t, uint64_t> ev_cpu_captures;
std::atomic<bool> ev_cpu_any{false};
uint64_t memory_captures_begun() { return 0; }
enum { JOB_EVENT_SIGNAL = 1 };
struct Job {
    explicit Job(int k) : kind(k) {}
    int kind;
    uint64_t ev_gpu = 0, cap_seq = 0, queue = 0;
    uint32_t ev_value = 0;
    int id = 0;
};
std::mutex submit_order_mu;
bool bh_signal_meets(uint64_t, uint32_t) { return false; }
void memory_capture_submit() {}
uint64_t memory_check_capture_seq() { return 0; }
std::atomic<uint64_t> q_values{0};
struct { std::atomic<int64_t> sig_caps{0}; } bh_st;
void enqueue(Job&&) {}
std::condition_variable bh_signal_cv;
#include "cut/swe_kick.inc"
#include "cut/swe_fns.inc"
;
#include "cut/swe_signal.inc"
// ---- the cases' ways in: as the submit starts the watch, and as a queue stops and goes on (sync_order_mu held) ----
void start_watch() {
    order_watch_on.store(sync_watch_event_on(), std::memory_order_release);
    std::thread(sync_watch).detach();
}
void stop(uint64_t queue, bool mem = false) {
    std::lock_guard lk(sync_order_mu);
    qruns[queue].waiting = true, qruns[queue].mem = mem;
    update_blocked();
}
void go(uint64_t queue) {
    std::lock_guard lk(sync_order_mu);
    qruns[queue].waiting = false;
    update_blocked();
}
void signal() { event_signal_queued(0x100, 1); }
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
double ms_between(int64_t a_ns, int64_t b_ns) { return (b_ns - a_ns) / 1e6; }
int64_t ns_of(Clock::time_point t) { return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count(); }
template <class F> bool until(int ms, F f) {
    const auto t0 = Clock::now();
    while (!f()) {
        if (ms_since(t0) > ms) return false;
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    return true;
}
// (the watch in its sleep with nothing stopped, or in its timed one: its own counts, so a late thread cannot pass a check
// without the path it names)
void asleep_idle(int64_t n = 1) { EXPECT(until(2000, [n] { return st_watch_waits[0].load() >= n; })); }
void asleep_timed(int64_t n = 1) { EXPECT(until(2000, [n] { return st_watch_waits[1].load() >= n; })); }
void sleep_to(Clock::time_point t) { std::this_thread::sleep_until(t); }
}  // namespace mkwvk
using namespace mkwvk;
static int run_case(const char* name) {
    const std::string c = name;
    if (c == "idle") {
        start_watch();
        asleep_idle();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        EXPECT(sleeps == 0 && looks == 0);   // (nothing stopped: asleep)
        hold = 200;
        const auto t0 = Clock::now();
        stop(1);
        asleep_timed();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        EXPECT(looks == 0);
        EXPECT(until(2000, [] { return drains.load() == 1; }));
        EXPECT(ms_between(ns_of(t0), drain_ns) >= 199 && looks == 1);
        EXPECT(mkwvk::st_watch_kicks.load() == 1);
    } else if (c == "signal") {
        hold = 5000;
        start_watch();
        asleep_idle();
        stop(1);
        asleep_timed();
        const int before = looks;
        const auto t1 = Clock::now();
        signal();
        EXPECT(until(1000, [before] { return looks.load() > before; }));
        EXPECT(ms_since(t1) < 500 && looks == before + 1 && drains == 0);
    } else if (c == "race") {   // (the CPU's signal and the first queue stopping at once: one of the two sees the other)
        hold = 5000;
        start_watch();
        asleep_idle();
        for (int i = 0; i < 100; i++) {
            const int before = looks;
            std::atomic<int> ready{0};
            std::thread a([&] { ready++; while (ready.load() < 2) {} signal(); });
            std::thread b([&] { ready++; while (ready.load() < 2) {} stop(1); });
            a.join(), b.join();
            EXPECT(until(1000, [before] { return looks.load() > before; }));
            go(1);
            if (failures) break;
        }
        EXPECT(drains == 0);
    } else if (c == "memory") {   // (one queue stopped at a stream event, then another at one in guest memory)
        hold = 5000;
        start_watch();
        asleep_idle();
        stop(1);
        asleep_timed();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        EXPECT(looks == 0);
        const int at = looks, s0 = sleeps;
        stop(2, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const int n = looks - at, slept = sleeps - s0;
        EXPECT(n >= 5 && drains == 0);   // (a millisecond's sleep is up to a timer tick on Windows)
        EXPECT(slept >= n - 1);          // (each look after the first follows a millisecond's sleep: no spinning)
        double least = 1e9;
        for (int i = at + 1; i < at + n && i - at < 4000; i++) least = std::min(least, ms_between(look_ns[(i - 1) & 4095], look_ns[i & 4095]));
        EXPECT(least >= 0.9);
    } else if (c == "gpu_wait") {   // (a wait for the GPU begun and ended between two looks, before the first deadline)
        hold = 200;
        start_watch();
        asleep_idle();
        const auto t0 = Clock::now();
        stop(1);
        asleep_timed();
        sleep_to(t0 + std::chrono::milliseconds(20));
        int64_t ended;
        {
            GpuWaiter w(true);
            sleep_to(t0 + std::chrono::milliseconds(150));
            ended = ns_now();
        }
        sleep_to(t0 + std::chrono::milliseconds(280));
        EXPECT(drains == 0);   // (held: the wait ended less than hold_ms ago)
        EXPECT(until(2000, [] { return drains.load() == 1; }));
        EXPECT(ms_between(ended, drain_ns) >= 199);
    } else if (c == "restop") {   // (going on at 100 ms, stopping anew at 110: the deadline is 110 + hold_ms, not 0 + hold_ms)
        hold = 200;
        start_watch();
        asleep_idle();
        const auto t0 = Clock::now();
        stop(1);
        asleep_timed();
        sleep_to(t0 + std::chrono::milliseconds(100));
        go(1);
        sleep_to(t0 + std::chrono::milliseconds(110));
        const auto t1 = Clock::now();
        stop(2);
        sleep_to(t0 + std::chrono::milliseconds(260));
        EXPECT(looks == 0);
        EXPECT(until(2000, [] { return drains.load() == 1; }));
        EXPECT(ms_between(ns_of(t1), drain_ns) >= 199 && looks == 1);
    } else if (c == "overflow") {   // (RX_VK_HOLD_MS=2147483647)
        hold = INT_MAX;
        start_watch();
        asleep_idle();
        stop(1);
        asleep_timed();
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        EXPECT(looks == 0 && drains == 0);
    } else if (c == "threaded") {   // (the watch never started: Threaded rendering's job loop calls update_blocked too)
        for (int i = 0; i < 50; i++) stop(1), signal(), go(1);
        stop(1, true), stop(2), signal();
        EXPECT(mkwvk::st_watch_kicks.load() == 0 && blocked_since_ns.load() == 0);
    } else if (c == "off") {
        switch_on = false;
        start_watch();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        EXPECT(sleeps >= 5 && looks == 0);
        hold = 5000;
        stop(1), signal(), stop(2, true);
        EXPECT(mkwvk::st_watch_kicks.load() == 0 && blocked_since_ns.load() == 0);
    } else {
        std::fprintf(stderr, "no such case: %s\n", c.c_str());
        failures++;
    }
    if (!failures) std::printf("PASS %s\n", c.c_str());
    std::fflush(stdout), std::fflush(stderr);
    std::_Exit(failures ? 1 : 0);   // (the watch runs for good)
}

TEST_CASE("the watch sleeps until a queue stops, a signal comes or its deadline") {
    for (const char* c : {"idle", "signal", "race", "memory", "gpu_wait", "restop", "overflow", "threaded", "off"}) {
        ScopedEnv a("RX_VK_HOLD_GPU_MS", nullptr), b("RX_VK_HOLD_MS", nullptr), s("RX_VK_SYNC_WATCH_EVENT", nullptr);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, c, ": ", r.out);
    }
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp");
    const size_t at = src_at(replay, "static std::once_flag watch;");
    const std::string submit = replay.substr(at, src_at(replay, "std::vector<uint64_t> h(handles", at) - at);
    CHECK(src_at(submit, "order_watch_on.store(") < src_at(submit, "spawn_needed(\"order\", sync_watch)"));
}
LS_SELF_MAIN(run_case)

// Where the render thread may run on Windows (#838, #1776, #2240; RX_VK_RT_HOME, RX_VK_RT_HOME_MS): the real rt_pin.h and
// rt_place, rt_home_frame, bh_shown and the job queue's waits cut from vk_replay.cpp, the Windows calls faked, over made-up
// CPUs and a fake clock; built as on Windows (RT_FIXTURE_WIN32, RT_HOME_CLOCK), without the guard's clock, and elsewhere.
#include "check.h"
#define RT_PIN_STR(x) #x
#ifdef RT_PIN_PLAIN
#define RT_PIN_CUT(n) RT_PIN_STR(cut/n##_plain.inc)
#else
#define RT_PIN_CUT(n) RT_PIN_STR(cut/n.inc)
#endif
#include "longshot_env.h"
#include "std_all.h"
#include <condition_variable>
#include RT_PIN_CUT(rt_pin_h)

using DWORD = unsigned long;
using DWORD_PTR = uintptr_t;
using HANDLE = void*;
using BOOL = int;
using WORD = unsigned short;
using USHORT = unsigned short;
using ULONG = unsigned long;
using ULONG64 = unsigned long long;
using PULONG = ULONG*;
using BYTE = unsigned char;
#define WINAPI
enum CPU_SET_INFORMATION_TYPE { CpuSetInformation };
struct SYSTEM_CPU_SET_INFORMATION {   // (Windows' layout, winnt.h)
    DWORD Size;
    CPU_SET_INFORMATION_TYPE Type;
    union {
        struct {
            DWORD Id;
            WORD Group;
            BYTE LogicalProcessorIndex, CoreIndex, LastLevelCacheIndex, NumaNodeIndex, EfficiencyClass;
            union {
                BYTE AllFlags;
                struct {
                    BYTE Parked : 1, Allocated : 1, AllocatedToTargetProcess : 1, RealTime : 1, ReservedFlags : 4;
                };
            };
            union {
                DWORD Reserved;
                BYTE SchedulingClass;
            };
            unsigned long long AllocationTag;
        } CpuSet;
    };
};
using PSYSTEM_CPU_SET_INFORMATION = SYSTEM_CPU_SET_INFORMATION*;
struct GROUP_AFFINITY {
    uintptr_t Mask;
    WORD Group;
    WORD Reserved[3];
};

namespace fx {
int aff_calls, ideal_calls, proc_calls, fastest_calls, cycle_calls, idle_calls, wait_sum_calls, cpuset_calls;
int open_calls, sets_calls, game_plain, game_timed;   // (OpenThread, GetProcessDefaultCpuSets; the game threads' waits)
bool expired_holds;   // (a timed wait whose deadline is gone by returns at once, q_mu kept: libc++'s; else it lets q_mu go)
bool open_ok = true;
HANDLE aff_handle;   // (the thread SetThreadAffinityMask was last asked for)
std::vector<ULONG> proc_sets;   // (the process's default CPU sets' ids: none set when empty)
std::function<void()> game_wait;   // (a game thread's timed wait of 100 ms: what goes on meanwhile)
std::function<void(HANDLE, uint64_t)> on_aff;   // (what happens meanwhile, at an affinity call)
uint64_t aff_mask, g_proc, g_fastest, parked, aff_allow = ~0ull;
long ideal = -1;
bool aff_ok = true, idle_ok = true;
// (the fake clock, the thread's CPU time, its waits (of them in recording slots' waits), each logical processor's idle time: ns)
int64_t now_ns = 7'000'000'000, cpu_ns = 0, waited_ns = 0, slot_ns = 0, idle_ns[16];
// (the queue's fake waits: what the other threads do while the render thread sleeps, one step a sleep)
std::vector<std::function<void()>> steps;
size_t step = 0;
int sleeps = 0;
bool gate = false;
// (a move to move_to meets a hold of move_hold_ns: the clock goes on and both processors 14 and 15 run others meanwhile)
int64_t move_hold_ns = 0;
uint64_t move_to = 0;
std::string log;
int failures;
void reset() {
    aff_calls = ideal_calls = proc_calls = fastest_calls = cycle_calls = idle_calls = wait_sum_calls = cpuset_calls = 0;
    open_calls = sets_calls = game_plain = game_timed = 0, expired_holds = false, open_ok = true, aff_handle = nullptr, proc_sets.clear(), game_wait = nullptr;
    on_aff = nullptr;
    aff_mask = 0, ideal = -1, log.clear(), aff_ok = true, idle_ok = true, aff_allow = ~0ull;
}
}   // namespace fx

#define EXPECT(ok, ...) do { if (!(ok)) { char b_[8192]; std::snprintf(b_, sizeof b_, __VA_ARGS__); FAIL_CHECK(b_); fx::failures++; } } while (0)

static HANDLE GetCurrentThread() { return (HANDLE)1; }
static HANDLE GetCurrentProcess() { return (HANDLE)2; }
static DWORD_PTR SetThreadAffinityMask(HANDLE t, DWORD_PTR m) {   // (refused: aff_ok off, or a processor outside aff_allow)
    fx::aff_calls++, fx::aff_handle = t;
    if (fx::on_aff) fx::on_aff(t, (uint64_t)m);
    if (!fx::aff_ok || (m & ~fx::aff_allow)) return 0;
    fx::aff_mask = m;
    if (fx::move_hold_ns && m == fx::move_to) {
        fx::now_ns += fx::move_hold_ns;
        for (int i = 0; i < 14; i++) fx::idle_ns[i] += fx::move_hold_ns / 2;
        fx::move_hold_ns = 0;
    }
    return 1;
}
static DWORD SetThreadIdealProcessor(HANDLE, DWORD i) { fx::ideal_calls++, fx::ideal = (long)i; return 0; }
static BOOL GetProcessAffinityMask(HANDLE, DWORD_PTR* p, DWORD_PTR* s) { fx::proc_calls++, *p = *s = fx::g_proc; return 1; }
static BOOL GetThreadGroupAffinity(HANDLE, GROUP_AFFINITY* g) { g->Mask = (uintptr_t)fx::aff_mask, g->Group = 0; return 1; }
static DWORD GetLastError() { return 87; }
#define FALSE 0
constexpr DWORD THREAD_SET_INFORMATION = 0x20, THREAD_QUERY_INFORMATION = 0x40;
static DWORD GetCurrentThreadId() { return 77; }
static HANDLE OpenThread(DWORD access, BOOL, DWORD id) {   // (the render thread's own handle, for the waiting threads)
    fx::open_calls++;
    return fx::open_ok && id == 77 && access == (THREAD_SET_INFORMATION | THREAD_QUERY_INFORMATION) ? (HANDLE)5 : nullptr;
}
// (a 3 GHz TSC: the thread's cycle count, the idle counts and the TSC in its units, as they count on x86)
static BOOL QueryThreadCycleTime(HANDLE, ULONG64* c) { fx::cycle_calls++, *c = (ULONG64)fx::cpu_ns * 3; return 1; }
static BOOL QueryIdleProcessorCycleTimeEx(USHORT group, ULONG* len, ULONG64* out) {
    fx::idle_calls++;
    if (!fx::idle_ok || group != 0 || *len < 16 * sizeof(ULONG64)) return 0;
    for (int i = 0; i < 16; i++) out[i] = (ULONG64)fx::idle_ns[i] * 3;
    *len = 16 * sizeof(ULONG64);
    return 1;
}
static unsigned long long fx_rdtsc() { return (unsigned long long)fx::now_ns * 3; }
// (the queue's clock (std::chrono::steady_clock in the cut), its mutex and condition variables)
struct fx_steady {
    using duration = std::chrono::nanoseconds;
    using rep = duration::rep;
    using period = duration::period;
    using time_point = std::chrono::time_point<fx_steady>;
    static constexpr bool is_steady = true;
    static time_point now() { return time_point(duration(fx::now_ns)); }
};
struct FakeMutex {   // (held: q_mu's state; the queue (FxJobs) is only touched while it is held)
    bool held = false;
    void lock() {
        if (held) std::fprintf(stderr, "FAIL: q_mu taken twice\n"), std::exit(1);
        held = true;
    }
    void unlock() { held = false; }
    bool try_lock() { return held ? false : (held = true); }
};
std::cv_status fx_sleep(fx_steady::time_point until);
namespace std { using fx_mutex_alias = ::FakeMutex; namespace chrono { using fx_steady_alias = ::fx_steady; } }
struct FxCv {   // (the render thread's q_cv: a sleep runs the next step, the other threads meanwhile)
    int notes = 0;
    void notify_one() { notes++; }
    void notify_all() { notes++; }
    template <class L> void wait(L& l) { l.unlock(), fx_sleep(fx_steady::time_point::max()), l.lock(); }
    template <class L> std::cv_status wait_until(L& l, fx_steady::time_point t) {
        l.unlock();
        const std::cv_status r = fx_sleep(t);
        l.lock();
        return r;
    }
    template <class L, class P> bool wait_until(L& l, fx_steady::time_point t, P p) {
        while (!p())
            if (wait_until(l, t) == std::cv_status::timeout) return p();
        return true;
    }
    template <class L, class R, class Q, class P> bool wait_for(L& l, std::chrono::duration<R, Q> d, P p) {
        return wait_until(l, fx_steady::now() + d, p);
    }
};
struct FxCvGame {   // (the game's threads' q_space and q_idle: they return, but for a timed wait with fx::game_wait set)
    int notes = 0;
    void notify_one() { notes++; }
    void notify_all() { notes++; }
    template <class L, class P> void wait(L& l, P p) {   // (what goes on meanwhile, fx::game_wait, until p holds)
        fx::game_plain++;
        if (!l.owns_lock()) std::fprintf(stderr, "FAIL: a game thread's wait without q_mu\n"), std::exit(1);
        for (int n = 0; !p(); n++) {
            if (!fx::game_wait || n > 1000) std::fprintf(stderr, "FAIL: a game thread's plain wait that nothing ends\n"), std::exit(1);
            fx::game_wait();
        }
    }
    template <class L, class R, class Q, class P> bool wait_for(L& l, std::chrono::duration<R, Q> d, P p) {
        fx::game_timed++;
        if (!l.owns_lock()) std::fprintf(stderr, "FAIL: a game thread's wait without q_mu\n"), std::exit(1);
        if (!fx::game_wait) std::fprintf(stderr, "FAIL: a game thread's timed wait that nothing ends\n"), std::exit(1);
        fx::now_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(d).count();
        fx::game_wait();
        return p();
    }
    // (steps of 100 ms to t, until p holds; t gone by already: one step that takes no time, as a real wait lets q_mu go and
    // takes it again (sol's review), or with fx::expired_holds none, p's answer at once, q_mu kept, as libc++'s (sol's third))
    template <class L, class P> bool wait_until(L& l, fx_steady::time_point t, P p) {
        if (++fx::game_timed > 1000) std::fprintf(stderr, "FAIL: a game thread's timed wait called again and again (a spin)\n"), std::exit(1);
        if (!l.owns_lock()) std::fprintf(stderr, "FAIL: a game thread's wait without q_mu\n"), std::exit(1);
        if (!fx::game_wait) std::fprintf(stderr, "FAIL: a game thread's timed wait that nothing ends\n"), std::exit(1);
        if (fx::expired_holds && fx_steady::now() >= t) return p();
        while (!p()) {
            fx::now_ns = std::max<int64_t>(fx::now_ns, std::min<int64_t>(fx::now_ns + 100000000, t.time_since_epoch().count()));
            fx::game_wait();
            if (fx_steady::now() >= t) return p();
        }
        return true;
    }
};
// (the CPU sets: 16 logical processors in group 0, fx::parked's parked)
static BOOL fake_cpusets(PSYSTEM_CPU_SET_INFORMATION out, ULONG len, PULONG ret, HANDLE, ULONG) {
    fx::cpuset_calls++;
    *ret = 16 * sizeof(SYSTEM_CPU_SET_INFORMATION);
    if (len < *ret) return 0;
    for (int i = 0; i < 16; i++) {
        out[i] = SYSTEM_CPU_SET_INFORMATION{};
        out[i].Size = sizeof(SYSTEM_CPU_SET_INFORMATION), out[i].Type = CpuSetInformation;
        out[i].CpuSet.Id = 256 + i, out[i].CpuSet.Group = 0, out[i].CpuSet.LogicalProcessorIndex = (BYTE)i;
        out[i].CpuSet.CoreIndex = (BYTE)(i & ~1), out[i].CpuSet.Parked = (fx::parked >> i) & 1;
    }
    return 1;
}
static BOOL fake_proc_sets(HANDLE, PULONG ids, ULONG n, PULONG ret) {   // (GetProcessDefaultCpuSets)
    fx::sets_calls++;
    *ret = (ULONG)fx::proc_sets.size();
    if (n < *ret) return 0;
    for (size_t i = 0; i < fx::proc_sets.size(); i++) ids[i] = fx::proc_sets[i];
    return 1;
}
static void* GetModuleHandleA(const char*) { return (void*)3; }
static void* GetProcAddress(void*, const char* n) {
    return !strcmp(n, "GetSystemCpuSetInformation") ? (void*)&fake_cpusets : !strcmp(n, "GetProcessDefaultCpuSets") ? (void*)&fake_proc_sets
         : nullptr;
}

static void set_env(const char* k, const char* v) {
#ifdef _WIN32
    _putenv_s(k, v ? v : "");   // ("" takes it away)
#else
    if (v) setenv(k, v, 1); else unsetenv(k);
#endif
}

namespace mkwvk {
static void logf(const char* fmt, ...) {
    char b[2048];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    fx::log += b, fx::log += "\n";
}
static uint64_t fastest_kind_cpus() { fx::fastest_calls++; return fx::g_fastest; }
static int64_t fps_clock() { return fx::now_ns; }
static void fps_rt_wait_sum() { fx::wait_sum_calls++; }
static int64_t fps_rt_waited() { return fx::waited_ns; }
namespace fps_stats {
enum RenderPart { kRtWork, kRtGpu, kRtIdle, kRtParts };
enum { kWaitRender = 9 };
}
static int64_t fps_rt_waited(int k) {
    return k == fps_stats::kRtGpu ? fx::slot_ns : k == fps_stats::kRtIdle ? fx::waited_ns - fx::slot_ns : 0;
}
struct {
    std::atomic<int64_t> lag_ns{0}, lag_max{0}, depth{0}, room_ns{0}, room_n{0}, catchup_ns{0}, catchup_n{0};
} bh_st;
// (what the queue's cut needs: vk_replay.cpp's declarations, faked)
enum JobKind { JOB_SUBMIT, JOB_PRESENT, JOB_OTHER };
struct Job {
    JobKind kind = JOB_OTHER;
    uint64_t value = 0, queue = 0;
    fx_steady::time_point queued;
    int64_t game_at = 0, game_wait = 0;   // (a present's time on the game's thread, frame generation's: main's #2184)
};
FakeMutex q_mu;
struct FxJobs {   // (q_jobs: a deque that fails the fixture when touched without q_mu)
    std::deque<Job> d;
    std::deque<Job>& at(int line) {
        if (!q_mu.held) std::fprintf(stderr, "FAIL: q_jobs touched without q_mu (fixture line %d)\n", line), std::exit(1);
        return d;
    }
    bool empty() { return at(__LINE__).empty(); }
    size_t size() { return at(__LINE__).size(); }
    Job& front() { return at(__LINE__).front(); }
    void pop_front() { at(__LINE__).pop_front(); }
    void push_back(Job&& j) { at(__LINE__).push_back(std::move(j)); }
    void clear() { d.clear(); }
};
FxCv q_cv;
FxCvGame q_space, q_idle;
FxJobs q_jobs;
int q_presents = 0;
bool q_busy = false;
uint64_t q_handed = 0, q_done = 0;
uint64_t gate_upto = 0;
std::deque<std::pair<uint64_t, uint64_t>> gate_values;
std::deque<std::pair<uint64_t, uint64_t>> handed_values;   // (main's #3135: enqueue notes what skip_tail_wait waits for)
static bool skip_tail_on() { return false; }
struct {
    std::atomic<int64_t> timeouts, demands, fences;
} gate_st;
static bool gate_on() { return fx::gate; }
static std::chrono::milliseconds gate_ms() { return std::chrono::milliseconds(1000); }
std::atomic<int> blocked_n{0};
fx_steady::time_point blocked_since;
static int hold_ms() { return 50; }
std::atomic<uint64_t> q_values{0};
static int presents_ahead() { return 2; }
struct FpsWait {
    explicit FpsWait(int) {}
};
static int64_t bh_now() { return fx::now_ns; }
static void gf_note_value(uint64_t) {}
static bool async_queue_fences_on() { return false; }   // (RX_VK_ASYNC_QUEUE_FENCES: gpu/vk/tests/replay/queue_fences.cpp)
static uint64_t completed() { return 0; }
struct QueueFencesStub { void submitted(uint64_t, uint64_t, uint64_t (*)()) {} };
static QueueFencesStub async_fences() { return {}; }
static void replay_thread_main() {}
namespace cxx_escape {   // (main's #2170: enqueue starts the render thread through cxx_escape.h's spawn_needed; here as std::thread did)
template <class F> void spawn_needed(const char*, F&& f) { std::thread(f).detach(); }
}   // namespace cxx_escape
static bool async_on() { return true; }
std::mutex sync_order_mu;
static void burst_begin(int) {}
static void schedule() {}
static void burst_end() {}
static void update_blocked() {}
#define steady_clock fx_steady_alias   // (the queue on the fake clock and q_mu)
#define mutex fx_mutex_alias
#include RT_PIN_CUT(rt_pin_queue)
#undef steady_clock
#undef mutex
#ifdef RT_FIXTURE_WIN32
#define _WIN32 1
#else
#undef _WIN32   // (elsewhere: the cut code as Linux builds it, on any OS: a Windows compiler's own _WIN32 left out)
#endif
#define __rdtsc fx_rdtsc
#include RT_PIN_CUT(rt_pin_bh)
#include RT_PIN_CUT(rt_pin_guard)
#undef __rdtsc
#undef _WIN32
}   // namespace mkwvk
std::cv_status fx_sleep(fx_steady::time_point until) {
    fx::sleeps++;
    const int notes = mkwvk::q_cv.notes;
    if (fx::step < fx::steps.size()) fx::steps[fx::step++]();   // (the other threads meanwhile; then it runs again)
    if (mkwvk::q_cv.notes != notes) return std::cv_status::no_timeout;
    if (until == fx_steady::time_point::max()) {
        std::fprintf(stderr, "FAIL: the render thread asleep for ever (sleep %d)\n", fx::sleeps);
        std::exit(1);
    }
    if (fx_steady::now() < until) fx::now_ns = until.time_since_epoch().count();
    return std::cv_status::timeout;
}

using namespace mkwvk::rt_pin;
using Act = Guard::Act;

// (the base 87c0d7b4's replay_thread_main: the mask, the ideal processor and the lines it gave)
static Placement base_place(uint64_t m, bool windows, uint64_t fastest, uint64_t proc) {
    uint64_t use = m;
    if (windows) use |= fastest & proc;
    return {use, windows && use != m ? (int)(63 - __builtin_clzll(m)) : -1, use, false};
}
static std::string base_log(uint64_t m, uint64_t use, bool set = true) {
    char b[1024];
    if (!set) {
        std::snprintf(b, sizeof b, "vk: the replay thread was NOT kept to logical processors %#llx (error %lu): it runs where the "
                      "process may, beside the game's threads\n", (unsigned long long)use, 87ul);
        return b;
    }
    int n = std::snprintf(b, sizeof b, "vk: the replay thread runs on logical processors %#llx, kept from the game's threads%s\n",
                          (unsigned long long)m, use != m ? " (its ideal processor there; free to go to the other fastest cores when "
                          "another program takes it)" : "");
    if (use != m) std::snprintf(b + n, sizeof b - n, "vk: the replay thread may run on logical processors %#llx\n", (unsigned long long)use);
    return b;
}

struct Cpu {
    const char* name;
    std::vector<uint64_t> cores;   // (each core's logical processors)
    std::vector<int> cls;          // (each core's EfficiencyClass)
};
static Cpu uniform(const char* name, int cores, int smt) {
    Cpu c{name, {}, {}};
    for (int i = 0; i < cores; i++) c.cores.push_back(((1ull << smt) - 1) << (i * smt)), c.cls.push_back(0);
    return c;
}
// (hos_reserved_cpus' core: the last of the fastest kind; fastest_kind_cpus: that kind's logical processors)
static uint64_t reserved_of(const Cpu& c) {
    int best = -1;
    uint64_t last = 0;
    for (size_t i = 0; i < c.cores.size(); i++)
        if (c.cls[i] > best) best = c.cls[i], last = c.cores[i];
        else if (c.cls[i] == best && c.cores[i] > last) last = c.cores[i];
    return last;
}
static uint64_t fastest_of(const Cpu& c) {
    int best = -1;
    uint64_t m = 0;
    for (size_t i = 0; i < c.cores.size(); i++)
        if (c.cls[i] > best) best = c.cls[i], m = c.cores[i];
        else if (c.cls[i] == best) m |= c.cores[i];
    return m;
}
static uint64_t slower_of(const Cpu& c) {
    uint64_t all = 0;
    for (uint64_t m : c.cores) all |= m;
    return all & ~fastest_of(c);
}

static void guard_rule() {
    // (rt_pin::Guard alone, a fake clock in ns)
    const int64_t ms = 1000000, s = 1000 * ms;
    {
        Guard g;
        int64_t t = 100 * s;
        auto S = [&](double gone, double lost, double others) {
            t += (int64_t)(gone * ms);
            return g.sample(t, (int64_t)(gone * ms), (int64_t)(lost * ms), (int64_t)(others * ms));
        };
        EXPECT(S(23, 0.6, -20) == Act::None, "a normal window is not held");
        EXPECT(S(200, 180, -150) == Act::None && g.blocked == 1, "lost 180 ms with its core nearly idle (a load's blocking): no hold");
        EXPECT(g.top_lost == 180 * ms && g.top_others == 0,
              "the most-lost window's others at least 0, not the bound below zero (the i5-12400's -17.8 ms, round 3): %lld",
              (long long)g.top_others);
        EXPECT(S(30, 25, 0) == Act::None && g.blocked == 2,
              "lost 25 ms while one processor of its core ran the recorder it waited for (the core not all taken): no hold");
        EXPECT(S(23, 3, 20) == Act::None, "lost 3 ms: no hold");
        EXPECT(S(23, 0, 40) == Act::None, "its core busy by others while it lost nothing: no hold");
        EXPECT(S(1500, 100, 1500) == Act::None, "a 1.5 s window where it ran 1.4 s (a compile), its core busy: no hold");
        EXPECT(S(800, 750, 0) == Act::None, "an 800 ms window lost blocked, its core idle (a load): no hold");
        EXPECT(S(2000, 100, 1500) == Act::None, "a 2 s window with 100 ms lost a little at a time: no hold (half of it needed)");
        EXPECT(S(1000, 900, 300) == Act::None, "a 1 s window lost, its core taken only 300 ms: no hold (half of it needed)");
        EXPECT(S(1000, 300, 900) == Act::None, "a 1 s window, its core taken, but only 300 ms lost: no hold (half of it needed)");
        EXPECT(S(24, 2.5, 5) == Act::None && S(24, 2.5, 5) == Act::None, "small losses in two windows are not summed");
        EXPECT(g.holds == 0 && !g.wide, "nothing counted yet");
        EXPECT(S(40, 35, 35) == Act::Widen, "lost 35 ms with others on its core 35 ms: a hold");
        EXPECT(g.holds == 1 && g.hold_lost == 35 * ms && g.hold_others == 35 * ms && g.hold_stay == 2 * s, "the hold counted, 2 s");
        const int64_t held = t;
        EXPECT(S(40, 35, 70) == Act::None && g.holds == 1, "held again while wide: nothing, not counted");
        EXPECT(g.tick(held + 2 * s - 1) == Act::None, "still wide just before 2 s");
        EXPECT(g.tick(held + 2 * s) == Act::Home, "home at 2 s");
        t = held + 2 * s;
        EXPECT(g.tick(t + 13 * ms) == Act::None, "home: tick does nothing");
        // (holds 20 s apart at home: the stay doubles, 30 s at most)
        const int64_t want[] = {4, 8, 16, 30, 30};
        for (int64_t w : want) {
            t += 20 * s;
            EXPECT(S(40, 35, 35) == Act::Widen && g.hold_stay == w * s, "a hold 20 s after going home: %lld s, expected %lld s",
                  (long long)(g.hold_stay / s), (long long)w);
            EXPECT(g.tick(g.until - 1) == Act::None, "wide before the stay ends");
            t = g.until;
            EXPECT(g.tick(t) == Act::Home, "home after the stay");
        }
        t += 59 * s;
        EXPECT(S(40, 35, 35) == Act::Widen && g.hold_stay == 30 * s, "59 s at home: still 30 s");
        t = g.until;
        EXPECT(g.tick(t) == Act::Home, "home");
        for (int i = 0; i < 3000; i++) EXPECT(S(23, 0.5, -20) == Act::None, "normal windows");
        EXPECT(S(40, 35, 35) == Act::Widen && g.hold_stay == 2 * s, "a minute at home with no hold: 2 s again (%lld s)",
              (long long)(g.hold_stay / s));
        EXPECT(g.home_ns > 0 && g.wide_ns >= 2 * s + 4 * s + 8 * s + 16 * s + 30 * s + 30 * s + 30 * s, "the time home and wide");
        EXPECT(g.long_holds == 0, "no hold in a long window so far");
    }
    {
        // (BeanBot's review of #2240: another program holds both processors of its core 300 ms at a time, again and again;
        // each held present comes over 250 ms after the one before. Each time it is home: a hold, the stays doubling)
        Guard g;
        int64_t t = 100 * s;
        auto S = [&](double gone, double lost, double others) {
            t += (int64_t)(gone * ms);
            return g.sample(t, (int64_t)(gone * ms), (int64_t)(lost * ms), (int64_t)(others * ms));
        };
        const int64_t want[] = {2, 4, 8, 16, 30};
        for (int64_t w : want) {
            for (int i = 0; i < 20; i++) EXPECT(S(11.5, 0.3, -9) == Act::None, "normal windows");
            EXPECT(S(311.5, 300.3, 300) == Act::Widen && g.hold_stay == w * s,
                  "held 300 ms in a 311.5 ms window: a hold, %lld s (expected %lld s)", (long long)(g.hold_stay / s), (long long)w);
            EXPECT(g.hold_span == (int64_t)(311.5 * ms), "the hold's window");
            for (int i = 0; i < 3; i++) EXPECT(S(311.5, 300.3, 300) == Act::None, "held again while wide: nothing");
            t = g.until;
            EXPECT(g.tick(t) == Act::Home, "home after the stay");
        }
        EXPECT(g.holds == 5 && g.long_holds == 5, "five holds, each in a long window (%llu, %llu)", (unsigned long long)g.holds,
              (unsigned long long)g.long_holds);
        EXPECT(S(260, 250, 250) == Act::Widen, "held 250 ms in a 260 ms window (just over 250 ms): a hold");
        t = g.until;
        EXPECT(g.tick(t) == Act::Home, "home");
        t += 61 * s;
        EXPECT(S(250, 35, 35) == Act::Widen, "held 35 ms in a window of exactly 250 ms: RX_VK_RT_HOME_MS's bar, a hold");
    }
    {
        // (RX_VK_RT_HOME_MS at the top of its range, 1000: reached by a 1 s hold in its own window, not by 999 ms, never in a
        // window of 250 ms or less)
        Guard g;
        g.held_ns = 1000 * ms;
        EXPECT(g.need(250 * ms) == 1000 * ms && g.need(1500 * ms) == 1000 * ms && g.need(3000 * ms) == 1500 * ms, "need");
        EXPECT(g.sample(100 * s, 250 * ms, 240 * ms, 250 * ms) == Act::None, "1000 ms: nothing in a 250 ms window");
        EXPECT(g.sample(101 * s, 1100 * ms, 999 * ms, 1100 * ms) == Act::None, "999 ms lost with 1000 ms: not held");
        EXPECT(g.sample(102 * s, 1100 * ms, 1000 * ms, 999 * ms) == Act::None, "the core taken 999 ms with 1000 ms: not held");
        EXPECT(g.sample(103 * s, 1100 * ms, 1000 * ms, 1000 * ms) == Act::Widen, "a 1 s hold with RX_VK_RT_HOME_MS=1000: held");
        Guard h;
        h.held_ns = 250 * ms;
        EXPECT(h.need(250 * ms) == 250 * ms && h.need(251 * ms) == 250 * ms && h.need(600 * ms) == 300 * ms, "need at 250 ms");
    }
    {
        Guard g;
        g.held_ns = 10 * ms;   // (RX_VK_RT_HOME_MS=10)
        EXPECT(g.sample(100 * s, 23 * ms, 9 * ms, 20 * ms) == Act::None, "9 ms lost with 10 ms: not held");
        EXPECT(g.sample(100 * s + 30 * ms, 23 * ms, 11 * ms, 9 * ms) == Act::None, "11 ms lost, the core taken 9 ms, with 10 ms: not held");
        EXPECT(g.sample(101 * s, 23 * ms, 11 * ms, 20 * ms) == Act::Widen, "11 ms lost with 10 ms: held");
    }
    bool known = true;
    EXPECT(mode(nullptr, true) == Mode::Home, "unset on Windows: home with the guard (the default since 11-27)");
    EXPECT(mode(nullptr, false) == Mode::Free, "unset elsewhere than on Windows: as 0 (the switch does nothing there)");
    EXPECT(mode(nullptr, true, &known) == Mode::Home && known, "unset on Windows: known");
    for (const bool w : {true, false}) {
        EXPECT(mode("", w) == Mode::Free && mode(" ", w) == Mode::Free, "empty: free, not the default (env_on_or's off)");
        EXPECT(mode("0", w) == Mode::Free && mode("off", w) == Mode::Free && mode("No", w) == Mode::Free && mode("false", w) == Mode::Free,
              "0, off, no, false: free (the kill switch)");
        EXPECT(mode("1", w) == Mode::Home && mode("on", w) == Mode::Home && mode(" TRUE\t", w) == Mode::Home, "1, on, true: home");
        EXPECT(mode("strict", w) == Mode::Strict && mode(" Strict ", w) == Mode::Strict, "strict");
        EXPECT(mode("2", w, &known) == Mode::Free && !known, "2: not understood, free (never the default)");
        EXPECT(mode("auto", w, &known) == Mode::Free && !known, "auto (the 11-19 branch's): not understood, free");
        EXPECT(mode("1", w, &known) == Mode::Home && known, "known");
    }
    EXPECT(held_ms(nullptr) == 4 && held_ms("") == 4 && held_ms("10") == 10 && held_ms(" 7 ") == 7, "RX_VK_RT_HOME_MS");
    EXPECT(held_ms("1", &known) == 1 && known && held_ms("1000", &known) == 1000 && known && held_ms("250", &known) == 250 && known,
          "RX_VK_RT_HOME_MS at its range's ends");
    EXPECT(held_ms("0", &known) == 4 && !known && held_ms("1001", &known) == 4 && !known && held_ms("x", &known) == 4 && !known &&
          held_ms("5ms", &known) == 4 && !known && held_ms("99999999999", &known) == 4 && !known, "RX_VK_RT_HOME_MS out of range");
}

static void placement() {
    std::vector<Cpu> cpus = {uniform("8 cores, SMT", 8, 2), uniform("8 cores, SMT off", 8, 1), uniform("6 cores, SMT", 6, 2),
                             uniform("4 cores, SMT", 4, 2), uniform("a single core, SMT", 1, 2), uniform("a single core", 1, 1)};
    Cpu hybrid{"hybrid: 6 P-cores with SMT, 8 E-cores", {}, {}};
    for (int i = 0; i < 6; i++) hybrid.cores.push_back(3ull << (2 * i)), hybrid.cls.push_back(1);
    for (int i = 0; i < 8; i++) hybrid.cores.push_back(1ull << (12 + i)), hybrid.cls.push_back(0);
    cpus.push_back(hybrid);
    EXPECT(reserved_of(cpus[0]) == 0xc000 && reserved_of(hybrid) == 0xc00 && slower_of(hybrid) == 0xff000, "the made-up CPUs");
    const char* envs[] = {nullptr, "0", "1", "strict", "bogus", "on", " STRICT "};
    int runs = 0;
    for (const Cpu& c : cpus) {
        const uint64_t m = reserved_of(c), fastest = fastest_of(c);
        uint64_t all = 0;
        for (uint64_t k : c.cores) all |= k;
        const uint64_t procs[] = {all, all & ~c.cores[0], all & ~m};   // (all; kept off the first core; off the reserved one: #1776)
        for (const uint64_t proc : procs)
            for (const char* e : envs) {
                set_env("RX_VK_RT_HOME", e);
                set_env("RX_VK_RT_HOME_MS", nullptr);
                fx::g_proc = proc, fx::g_fastest = fastest;
                fx::reset();
                mkwvk::rt_home_on = false;
                mkwvk::rt_place(m);
                runs++;
#ifdef RT_FIXTURE_WIN32
                const bool windows = true;
#else
                const bool windows = false;
#endif
                const Mode md = mode(e, windows);
                const Placement was = base_place(m, windows, fastest, proc);
                const bool inside = proc && !(m & ~proc);
#ifdef RT_FIXTURE_NO_CLOCK
                const bool home_ok = md == Mode::Strict;   // (no guard's clock: 1 does as unset)
#else
                const bool home_ok = md != Mode::Free;
#endif
                const bool kept = windows && home_ok && inside;
                const Placement want = kept ? Placement{m, 63 - __builtin_clzll(m), was.wide, kKept} : was;
                const char* en = e ? e : "(unset)";
                EXPECT(fx::aff_calls == 1 && fx::aff_mask == want.mask, "%s, process %#llx, RX_VK_RT_HOME=%s: the mask %#llx, expected %#llx",
                      c.name, (unsigned long long)proc, en, (unsigned long long)fx::aff_mask, (unsigned long long)want.mask);
                EXPECT(fx::ideal_calls == (want.ideal >= 0) && (want.ideal < 0 || fx::ideal == want.ideal),
                      "%s, process %#llx, RX_VK_RT_HOME=%s: the ideal processor %ld (%d calls), expected %d", c.name,
                      (unsigned long long)proc, en, fx::ideal, fx::ideal_calls, want.ideal);
                EXPECT(!(fx::aff_mask & slower_of(c)), "%s, RX_VK_RT_HOME=%s: a slower core in the mask", c.name, en);
                EXPECT(!(fx::aff_mask & ~(m | proc)), "%s, RX_VK_RT_HOME=%s: a processor outside the process and the core", c.name, en);
                EXPECT(fx::proc_calls == (windows ? 1 : 0) && fx::fastest_calls == (windows ? 1 : 0),
                      "%s: the process's affinity and the fastest cores read as the base read them", c.name);
                const bool guard = kept && md == Mode::Home && was.wide != m;
#ifdef RT_FIXTURE_NO_CLOCK
                EXPECT(!mkwvk::rt_home_on, "no clock: no guard");
#else
                EXPECT(mkwvk::rt_home_on == guard && fx::wait_sum_calls == (guard ? 1 : 0),
                      "%s, process %#llx, RX_VK_RT_HOME=%s: the guard %s", c.name, (unsigned long long)proc, en,
                      mkwvk::rt_home_on ? "on" : "off");
                if (guard) EXPECT(mkwvk::rt_home.home == m && mkwvk::rt_home.wide == was.wide, "%s: the guard's masks", c.name);
#endif
                const std::string lines = base_log(m, want.mask);
                if (!e && !windows)
                    EXPECT(fx::log == base_log(m, was.mask), "%s, unset elsewhere: the base's lines exactly, got:\n%s", c.name, fx::log.c_str());
                else if (windows && e && !strcmp(e, "0"))   // (the kill switch: the base's placement and lines, and its one line)
                    EXPECT(fx::log == base_log(m, was.mask) + "vk: RX_VK_RT_HOME=0: free to move (the placement before the default was 1)\n",
                          "%s, process %#llx, RX_VK_RT_HOME=0: the base's lines exactly and the switch's, got:\n%s", c.name,
                          (unsigned long long)proc, fx::log.c_str());
                else {
                    EXPECT(fx::log.compare(0, lines.size(), lines) == 0, "%s, RX_VK_RT_HOME=%s: the two lines first", c.name, en);
                    if (windows) EXPECT(fx::log.find("vk: RX_VK_RT_HOME=") != std::string::npos, "%s, %s: the switch logged", c.name, en);
                    else EXPECT(fx::log.find("does nothing elsewhere") != std::string::npos, "%s, %s: elsewhere logged", c.name, en);
                    if (windows && !e)
                        EXPECT(fx::log.find("vk: RX_VK_RT_HOME=1 (unset: the default): ") != std::string::npos
                              && fx::log.find("RX_VK_RT_HOME=(null)") == std::string::npos, "%s, unset: the default said as 1:\n%s",
                              c.name, fx::log.c_str());
                    if (windows && home_ok && !inside)
                        EXPECT(fx::log.find("not all inside the process's affinity") != std::string::npos, "%s: #1776's case said", c.name);
                    if (windows && e && !strcmp(e, "bogus")) EXPECT(fx::log.find("not understood") != std::string::npos, "bogus said");
                }
                // (Windows refuses the mask: 0, and unset elsewhere, say what the base said, and 1 or unset arms nothing)
                fx::reset(), fx::aff_ok = false;
                mkwvk::rt_home_on = false;
                mkwvk::rt_place(m);
                if (!e && !windows)
                    EXPECT(fx::log == base_log(m, was.mask, false), "%s, unset elsewhere, refused: the base's line exactly, got:\n%s",
                          c.name, fx::log.c_str());
                EXPECT(!mkwvk::rt_home_on && fx::ideal_calls == 0, "%s, %s, refused: no guard, no ideal processor", c.name, en);
#ifdef RT_FIXTURE_WIN32
                EXPECT(fx::log.find("placement was refused") != std::string::npos && fx::log.find("is kept to") == std::string::npos,
                      "%s, RX_VK_RT_HOME=%s, refused: said, no placement claimed:\n%s", c.name, en, fx::log.c_str());
#endif
            }
    }
    // (a hybrid CPU whose reserved core is an efficiency core, as the host may pick under a launcher's mask: 1 and strict
    // refuse it, unset is the base's)
    for (const char* e : envs) {
        const uint64_t m = 1ull << 19, fastest = 0xfff, proc = 0xfffff;
        set_env("RX_VK_RT_HOME", e);
        fx::g_proc = proc, fx::g_fastest = fastest;
        fx::reset();
        mkwvk::rt_home_on = false;
        mkwvk::rt_place(m);
#ifdef RT_FIXTURE_WIN32
        const Placement was = base_place(m, true, fastest, proc);
#else
        const Placement was = base_place(m, false, fastest, proc);
#endif
        EXPECT(fx::aff_mask == was.mask && !mkwvk::rt_home_on, "an efficiency core reserved, RX_VK_RT_HOME=%s: the mask %#llx, "
              "expected %#llx", e ? e : "(unset)", (unsigned long long)fx::aff_mask, (unsigned long long)was.mask);
#ifndef RT_FIXTURE_WIN32
        if (!e) EXPECT(fx::log == base_log(m, was.mask), "an efficiency core reserved, unset elsewhere: the base's lines exactly");
#endif
#if defined(RT_FIXTURE_WIN32) && !defined(RT_FIXTURE_NO_CLOCK)
        if (mode(e, true) != Mode::Free)
            EXPECT(fx::log.find("not all of the fastest kind") != std::string::npos, "an efficiency core reserved, RX_VK_RT_HOME=%s: said",
                  e ? e : "(unset)");
#endif
        runs++;
    }
    set_env("RX_VK_RT_HOME", nullptr);
#if defined(RT_FIXTURE_WIN32) && !defined(RT_FIXTURE_NO_CLOCK)
    set_env("RX_VK_RT_HOME", "1");
    set_env("RX_VK_RT_HOME_MS", "12");
    fx::g_proc = 0xffff, fx::g_fastest = 0xffff;
    fx::reset(), mkwvk::rt_place(0xc000);
    EXPECT(mkwvk::rt_home_on && mkwvk::rt_home.guard.held_ns == 12000000, "RX_VK_RT_HOME_MS=12 reaches the guard");
    // (the default: RX_VK_RT_HOME unset is 1, the guard and RX_VK_RT_HOME_MS with it)
    set_env("RX_VK_RT_HOME", nullptr);
    fx::reset(), mkwvk::rt_home = mkwvk::RtHome{}, mkwvk::rt_home_on = false, mkwvk::rt_place(0xc000);
    EXPECT(mkwvk::rt_home_on && fx::aff_mask == 0xc000 && fx::ideal == 15 && mkwvk::rt_home.guard.held_ns == 12000000
          && mkwvk::rt_home.wide == 0xffff && fx::log.find("vk: RX_VK_RT_HOME=1 (unset: the default): the render thread is kept to "
          "logical processors 0xc000 (ideal processor 15); when it lost 12 ms") != std::string::npos,
          "unset on Windows: kept home with the guard, RX_VK_RT_HOME_MS=12 reaching it:\n%s", fx::log.c_str());
    set_env("RX_VK_RT_HOME_MS", nullptr), set_env("RX_VK_RT_HOME", nullptr);
#endif
#ifdef RT_FIXTURE_WIN32
    // (round 4: RX_VK_RT_HOME_MS not understood is said only where there is a guard: with 0 the base's lines and its one)
    set_env("RX_VK_RT_HOME", "0"), set_env("RX_VK_RT_HOME_MS", "bogus");
    fx::g_proc = 0xffff, fx::g_fastest = 0xffff;
    fx::reset(), mkwvk::rt_place(0xc000);
    EXPECT(fx::log == base_log(0xc000, 0xffff) + "vk: RX_VK_RT_HOME=0: free to move (the placement before the default was 1)\n",
          "RX_VK_RT_HOME=0, RX_VK_RT_HOME_MS=bogus: the base's lines and 0's alone, got:\n%s", fx::log.c_str());
    EXPECT(fx::sets_calls == 0, "RX_VK_RT_HOME=0: the CPU sets not read");
    set_env("RX_VK_RT_HOME", nullptr), set_env("RX_VK_RT_HOME_MS", nullptr);
#endif
    std::printf("placement: %zu CPUs, 3 process masks, %zu values, %d runs\n", cpus.size(), sizeof envs / sizeof envs[0], runs);
}

// (the queue as it was left by the render thread: nothing queued, every job done)
static void queue_reset() {
    using namespace mkwvk;
    q_jobs.clear(), q_presents = 0, q_busy = false, q_done = q_handed, gate_upto = q_handed, gate_values.clear(), blocked_n = 0;
    fx::steps.clear(), fx::step = 0, fx::gate = false;
}
static void hand(mkwvk::JobKind k) {   // (a game's thread hands a job over: the real enqueue)
    mkwvk::Job j;
    j.kind = k;
    mkwvk::enqueue(std::move(j));
}
static const int64_t kMsNs = 1000000;
// (the render thread's job wait, the real job_wait with the guard on, the steps the other threads' meanwhile: its wake delay)
static int64_t wake_of(std::vector<std::function<void()>> steps, bool present_held = false, bool* took = nullptr, bool guard = true) {
    using namespace mkwvk;
    fx::steps = std::move(steps), fx::step = 0;
    const int64_t k0 = rt_woke;
    Job j;
    bool have;
    {
        std::unique_lock lk(q_mu);
        have = job_wait(lk, j, present_held, guard);
    }
    if (have) q_done++;
    if (took) *took = have;
    EXPECT(!rt_wake_on && !rt_ready_set, "job_wait left its stamp set");
    EXPECT(fx::step == fx::steps.size(), "job_wait slept %zu times of %zu", fx::step, fx::steps.size());
    return rt_woke - k0;
}
static void queue_wake() {
    using namespace mkwvk;
    bool took = false;
    // (a job handed over to the idle thread, which starts 35 ms later: a wake delay of 35 ms)
    queue_reset();
    int64_t w = wake_of({[] { fx::now_ns += kMsNs; hand(JOB_SUBMIT); fx::now_ns += 35 * kMsNs; }}, false, &took);
    EXPECT(took && w == 35 * kMsNs, "handed over to the waiting thread, started 35 ms later: %lld ns", (long long)w);
    EXPECT(rt_woke_max >= 35 * kMsNs, "the longest wake: %lld", (long long)rt_woke_max);
    // (and 0.009 ms later, as in ordinary play)
    w = wake_of({[] { hand(JOB_SUBMIT); fx::now_ns += 9000; }}, false, &took);
    EXPECT(took && w == 9000, "started 0.009 ms later: %lld ns", (long long)w);
    // (the stamp once: a second job handed over in the same sleep does not move it)
    w = wake_of({[] { hand(JOB_SUBMIT); fx::now_ns += 4 * kMsNs; hand(JOB_PRESENT); fx::now_ns += 30 * kMsNs; }}, false, &took);
    EXPECT(took && w == 34 * kMsNs, "two jobs in one sleep: from the first, %lld ns", (long long)w);
    wake_of({}, false, &took);   // (the present, queued: no sleep)
    EXPECT(took && q_jobs.d.empty(), "the present taken");
    q_presents = 0;
    // (a submit 30 ms behind a running job: handed over while the thread ran, taken at once: nothing)
    hand(JOB_SUBMIT);
    fx::now_ns += 30 * kMsNs;
    const int s0 = fx::sleeps;
    w = wake_of({}, false, &took);
    EXPECT(took && w == 0 && fx::sleeps == s0, "30 ms behind a running job: no wake delay (%lld ns), no sleep", (long long)w);
    // (the guard off: nothing stamped)
    w = wake_of({[] { hand(JOB_SUBMIT); fx::now_ns += 35 * kMsNs; }}, false, &took, false);
    EXPECT(took && w == 0, "the guard off: nothing counted (%lld ns)", (long long)w);
    // (a wait that ends by its deadline with no job: the 2 ms of a held present, a stopped queue's hold_ms)
    w = wake_of({[] { fx::now_ns += 1 * kMsNs; }}, true, &took);
    EXPECT(!took && w == 0, "a held present's 2 ms, no job: nothing (%lld ns)", (long long)w);
    blocked_n = 1, blocked_since = fx_steady::now();
    w = wake_of({[] { fx::now_ns += 80 * kMsNs; }}, false, &took);
    EXPECT(!took && w == 0, "a stopped queue's wait ended by its deadline, late, with no job: nothing (%lld ns)", (long long)w);
    blocked_n = 0;
    // (a stopped queue's hold and the gate's deadline gone by while it ran: taken at once, nothing)
    queue_reset(), fx::gate = true;
    hand(JOB_SUBMIT);
    blocked_n = 1, blocked_since = fx_steady::now();
    fx::now_ns += 1500 * kMsNs;
    w = wake_of({}, false, &took);
    EXPECT(took && w == 0, "a stopped queue's wait and the gate's deadline gone by while it ran: nothing (%lld ns)", (long long)w);
    blocked_n = 0;
    // (the frame gate, RX_VK_FRAME_GATE=1: a submit waits for its present, handed over 8 ms later; it starts 0.01 ms after
    // that: 0.01 ms, not the 8 ms the submit waited at the gate)
    queue_reset(), fx::gate = true;
    w = wake_of({[] { hand(JOB_SUBMIT); }, [] { fx::now_ns += 8 * kMsNs; hand(JOB_PRESENT); fx::now_ns += 10000; }}, false, &took);
    EXPECT(took && w == 10000, "a submit 8 ms at the gate, its present then: 0.01 ms (%lld ns)", (long long)w);
    wake_of({}, false, &took);
    queue_reset(), fx::gate = true;
    // (the gate let on by a game's thread that waits for its fence (gate_needs_value) or for the queue (wait_queue_empty),
    // the thread then held 35 ms)
    w = wake_of({[] { hand(JOB_SUBMIT); }, [] { fx::now_ns += 5 * kMsNs; gate_need_value(q_values.load()); fx::now_ns += 35 * kMsNs; }},
                false, &took);
    EXPECT(took && w == 35 * kMsNs, "let on by gate_need_value, then held 35 ms: %lld ns", (long long)w);
    queue_reset(), fx::gate = true;
    rt_rescue = 0;   // (the plain wait: its catch-up stood in for and undone, so that the job is still the render thread's)
    w = wake_of({[] { hand(JOB_SUBMIT); }, [] {
        fx::now_ns += 5 * kMsNs;
        const uint64_t was = q_done;
        fx::game_wait = [] { q_done = q_handed; };
        wait_queue_empty();
        fx::game_wait = nullptr, q_done = was;
        fx::now_ns += 35 * kMsNs;
    }}, false, &took);
    EXPECT(took && w == 35 * kMsNs, "let on by wait_queue_empty, then held 35 ms: %lld ns", (long long)w);
    // (the gate's deadline (1000 ms) while it slept: from the deadline; held 35 ms past it: 35 ms)
    queue_reset(), fx::gate = true;
    hand(JOB_SUBMIT);
    fx::now_ns += 999 * kMsNs;
    w = wake_of({[] { fx::now_ns += 36 * kMsNs; }}, false, &took);
    EXPECT(took && w == 35 * kMsNs, "the gate's deadline while asleep, woken 35 ms past it: %lld ns", (long long)w);
    // (the deadline gone by while it ran: taken at once, nothing; not the 500 ms since the deadline)
    queue_reset(), fx::gate = true;
    hand(JOB_SUBMIT);
    fx::now_ns += 1500 * kMsNs;
    w = wake_of({}, false, &took);
    EXPECT(took && w == 0, "the gate's deadline gone by while it ran: nothing (%lld ns)", (long long)w);
    // (a held present's 2 ms wait whose end lets the gate's deadline count: from the wait's end, not the deadline before it)
    queue_reset(), fx::gate = true;
    hand(JOB_SUBMIT);
    fx::now_ns += 999 * kMsNs + 500000;
    w = wake_of({[] { fx::now_ns += 1 * kMsNs; }}, true, &took);   // (woken on time, 2 ms after it slept, 1.5 ms past the deadline)
    EXPECT(took && w == 0, "a held present's wait ended by time past the gate's deadline: nothing (%lld ns)", (long long)w);
    queue_reset();
    rt_woke_max = 0;
}

#if defined(RT_FIXTURE_WIN32) && !defined(RT_FIXTURE_NO_CLOCK)
// (time goes by gone_ms: the render thread on the CPU cpu_ms (on logical processor 15) and in its own waits wait_ms, other
// threads on its core's processors o14_ms and o15_ms; then a present, through the real bh_shown)
static void frame(double gone_ms, double cpu_ms, double wait_ms, double o14_ms, double o15_ms) {
    const int64_t gone = (int64_t)(gone_ms * 1e6), cpu = (int64_t)(cpu_ms * 1e6), o14 = (int64_t)(o14_ms * 1e6),
                  o15 = (int64_t)(o15_ms * 1e6);
    fx::now_ns += gone, fx::cpu_ns += cpu, fx::waited_ns += (int64_t)(wait_ms * 1e6);
    for (int i = 0; i < 14; i++) fx::idle_ns[i] += gone / 2;
    fx::idle_ns[14] += gone - o14;
    fx::idle_ns[15] += gone - cpu - o15 > 0 ? gone - cpu - o15 : 0;
    mkwvk::bh_shown(std::chrono::steady_clock::now());
}
static void frames_for(double seconds) {   // (normal frames: 11.5 ms, 9 on the CPU, 2.2 in its waits, others 1.5 on 14)
    const int64_t until = fx::now_ns + (int64_t)(seconds * 1e9);
    while (fx::now_ns < until) frame(11.5, 9.0, 2.2, 1.5, 0);
}
static void until_home() {   // (normal frames until it is home again, 40 s at most: a broken stay must not hang the check)
    const int64_t until = fx::now_ns + 40'000'000'000ll;
    while (fx::aff_mask != 0xc000 && fx::now_ns < until) frame(11.5, 9.0, 2.2, 1.5, 0);
    EXPECT(fx::aff_mask == 0xc000, "not home again within 40 s");
}
// (as frame, its waits a job wait through the real job_wait: the job handed over wait_ms - woke_ms into it, started woke_ms
// later; others on processor 15 o15_ms of the time it was ready and not running)
static void frame_job(double gone_ms, double cpu_ms, double wait_ms, double woke_ms, double o14_ms, double o15_ms) {
    queue_reset();
    const int64_t t0 = fx::now_ns;
    wake_of({[=] {
        fx::now_ns += (int64_t)((wait_ms - woke_ms) * 1e6);
        hand(mkwvk::JOB_SUBMIT);
        fx::now_ns += (int64_t)(woke_ms * 1e6);
    }}, false, nullptr, mkwvk::rt_home_on);
    fx::now_ns = t0;   // (frame's clock from the wait's start again: the wait is inside its gone_ms)
    frame(gone_ms, cpu_ms, wait_ms, o14_ms, o15_ms);
}
static void arm() {
    set_env("RX_VK_RT_HOME", "1");
    fx::g_proc = 0xffff, fx::g_fastest = 0xffff;
    fx::reset();
    mkwvk::rt_home = mkwvk::RtHome{};
    mkwvk::rt_home_on = false;
    mkwvk::rt_rescue = 0, mkwvk::rt_rescue_thread = nullptr;
    mkwvk::rt_place(0xc000);
    set_env("RX_VK_RT_HOME", nullptr);
}
static void guard_wired() {
    // (the 8-core CPU with SMT, RX_VK_RT_HOME=1: through rt_place, bh_shown and rt_home_frame)
    arm();
    EXPECT(mkwvk::rt_home_on && fx::aff_mask == 0xc000 && fx::ideal == 15, "kept home, ideal 15");
    frame(45, 8, 2, 45, 35);   // (held in the first second: the TSC's rate is not known yet, nothing judged)
    EXPECT(fx::aff_calls == 1 && fx::idle_calls == 0, "nothing judged or read before the TSC's rate");
    frames_for(1.2);
    EXPECT(mkwvk::rt_home.ns_per_tsc > 0.333 && mkwvk::rt_home.ns_per_tsc < 0.334, "the TSC's rate: %f", mkwvk::rt_home.ns_per_tsc);
    fx::reset();
    frames_for(30);
    const int reads = fx::idle_calls;
    EXPECT(reads > 1000 && reads < 1400, "the idle counts read about every 20 ms, not every present: %d in 30 s", reads);
    EXPECT(fx::cpuset_calls == 0, "the parked processors read only when it lost the time: %d reads", fx::cpuset_calls);
    frame(200, 20, 0, 5, 0);      // (a load's blocking: lost 180 ms, its core nearly idle)
    frames_for(0.1);
    frame(1500, 1400, 0, 1500, 50);   // (no present for 1.5 s: it compiled 1.4 s of it, its core busy: not lost)
    frames_for(0.1);
    frame(800, 50, 0, 100, 0);        // (no present for 800 ms: blocked, its core nearly idle)
    frames_for(0.1);
    frame(2000, 1700, 200, 2000, 300);   // (2 s: 100 ms lost a little at a time, the core taken together 100 ms: under half)
    frames_for(0.1);
    frame(1000, 50, 0, 1000, 300);    // (1 s lost, the core taken 300 ms: under half)
    frames_for(0.1);
    frame(40, 8, 30, 40, 0);      // (30 ms in its own wait, others on its core meanwhile)
    frames_for(0.1);
    frame(23, 18, 2, 23, 5);      // (others on its core, nothing lost)
    frames_for(0.1);
    frame(30, 5, 0, 30, 0);       // (25 ms waiting for the recorder, which ran on processor 14)
    frames_for(0.1);
    frame(40, 5, 0, 30, 10);      // (the recorder on 14, then another thread on 15, one after the other: each busy, never both)
    frames_for(0.1);
    frame(40, 5, 25, 35, 25);     // (25 ms in its own wait with both processors taken, 10 blocked with one: not held)
    frames_for(0.1);
    fx::parked = 0x4000;
    frame(45, 8, 2, 10, 35);      // (14 parked when read, but it ran others 10 ms in the window: not parked for it)
    fx::parked = 0;
    frames_for(0.1);
    EXPECT(fx::aff_calls == 0, "%d affinity calls over 30 s of normal frames, a load's block, long windows, a wait, a busy core, the "
          "recorder's wait, a taken core in its wait, a processor parked late", fx::aff_calls);
    EXPECT(fx::cpuset_calls >= 2, "the parked processors read when it lost the time");
    frame(45, 8, 2, 45, 35);      // (held 35 ms: both its core's processors taken by others)
    EXPECT(fx::aff_calls == 1 && fx::aff_mask == 0xffff, "held 35 ms: one call, to the wide mask (%d calls)", fx::aff_calls);
    EXPECT(fx::log.find("held off its core (hold 1)") != std::string::npos, "the hold logged: %s", fx::log.c_str());
    frames_for(1.9);
    EXPECT(fx::aff_calls == 1, "wide for 2 s: no call");
    frames_for(0.2);
    EXPECT(fx::aff_calls == 2 && fx::aff_mask == 0xc000, "home after 2 s: one call");
    frames_for(20);
    EXPECT(fx::aff_calls == 2, "home: no call");
    fx::parked = 0x4000;
    for (int i = 0; i < 4; i++) frame(11.5, 9.0, 2.2, 0, 1.5);   // (14 parked: idle through the window)
    frame(45, 8, 2, 0, 35);       // (held 35 ms on processor 15, 14 parked)
    fx::parked = 0;
    EXPECT(fx::aff_calls == 3 && fx::log.find("free to move to 0xffff for 4 s") != std::string::npos, "the 2nd hold, 14 parked: 4 s");
    frames_for(3.9);
    EXPECT(fx::aff_calls == 3, "wide for 4 s");
    frames_for(0.2);
    EXPECT(fx::aff_calls == 4 && fx::aff_mask == 0xc000, "home after 4 s");
    EXPECT(fx::log.find("vk: RX_VK_RT_HOME (600 presents): home ") != std::string::npos, "the 600 presents' line");
    EXPECT(fx::log.find("taken by others -") == std::string::npos, "a negative 'taken by others' in the log (round 3):\n%s",
          fx::log.c_str());
    // (and shown as 0, not as the bound's size: a long present in a blocked window says 0.0 ms)
    EXPECT(fx::log.find("its core taken by others 0.0 ms at least") != std::string::npos,
          "a blocked long present's 'taken by others' not shown as 0.0 ms (round 3):\n%s", fx::log.c_str());
    // (a count that goes backwards: free to move for the run, said)
    frames_for(1);
    fx::reset();
    fx::idle_ns[15] -= 1000000000;
    frames_for(0.1);
    EXPECT(!mkwvk::rt_home_on && fx::aff_calls == 1 && fx::aff_mask == 0xffff && fx::log.find("went backwards") != std::string::npos,
          "a count went backwards: free to move, as unset");
    fx::reset();
    for (int i = 0; i < 10; i++) frame(45, 8, 2, 45, 35);
    EXPECT(fx::cycle_calls == 0 && fx::idle_calls == 0 && fx::aff_calls == 0, "off: nothing read, nothing set");
    // (idle counts that cannot be read)
    arm();
    frames_for(1.2);
    fx::reset(), fx::idle_ok = false, fx::g_proc = 0;   // (and the process's affinity unreadable: threads in several groups)
    frames_for(0.1);
    fx::g_proc = 0xffff;
    EXPECT(!mkwvk::rt_home_on && fx::aff_mask == 0xffff && fx::log.find("could not be read") != std::string::npos,
          "the idle counts not read, the process's affinity unreadable: free to move to the wide mask, as unset");
    EXPECT(mkwvk::rt_rescue.load() == 0, "the guard gave up and freed it: the rescue off (state %d)", mkwvk::rt_rescue.load());
    // (an affinity call refused, the process's affinity narrowed since the start: the guard gives up, said)
    arm();
    frames_for(1.2);
    frames_for(1);
    fx::reset(), fx::aff_ok = false;
    frame(45, 8, 2, 45, 35);
    EXPECT(!mkwvk::rt_home_on && fx::log.find("failed") != std::string::npos && fx::log.find("could not be let free") != std::string::npos,
          "a refused affinity call: the guard gives up, said:\n%s", fx::log.c_str());
    EXPECT(mkwvk::rt_rescue.load() == 1, "the guard gave up but could not free it: the rescue still armed (state %d)",
          mkwvk::rt_rescue.load());
    fx::reset();
    for (int i = 0; i < 10; i++) frame(45, 8, 2, 45, 35);
    EXPECT(fx::idle_calls == 0, "after it gave up: nothing read");
    // (round 4, sol: its own widening was refused too, so it is tried again once a second at a present until it is made)
    EXPECT(fx::aff_calls == 0, "the widening tried again before a second (%d calls)", fx::aff_calls);
    frames_for(0.6);
    EXPECT(fx::aff_calls == 1 && fx::aff_mask == 0xffff && fx::log.find("after all") != std::string::npos,
          "a refused widening tried again a second later and made (%d calls, %#llx):\n%s", fx::aff_calls,
          (unsigned long long)fx::aff_mask, fx::log.c_str());
    frames_for(2);
    EXPECT(fx::aff_calls == 1, "made: not tried again (%d calls)", fx::aff_calls);
    // (a 15 ms hold right after a normal frame, within 10 s of a window that lost the time: judged alone, so caught; a
    // window of both frames would add the normal frame's idle sibling to the bound and miss it)
    arm();
    frames_for(1.2);
    frames_for(1);
    fx::reset();
    frame(200, 20, 0, 5, 0);       // (a load's blocking: no hold, every present a sample from here)
    frame(23, 18.5, 2.2, 1.5, 0);
    const int before = fx::idle_calls;
    frame(11.5, 9.0, 2.2, 1.5, 0);
    EXPECT(fx::idle_calls == before + 1, "after a window that lost the time: a sample at every present");
    frame(25, 8, 2, 25, 15);       // (held 15 ms, both processors taken)
    EXPECT(fx::aff_calls == 1 && fx::aff_mask == 0xffff, "a 15 ms hold after a normal frame: caught (%d calls)", fx::aff_calls);
    frames_for(2.1);
    EXPECT(fx::aff_calls == 2 && fx::aff_mask == 0xc000, "home after 2 s");
    const int at_home = fx::idle_calls;
    frames_for(0.5);
    EXPECT(fx::idle_calls - at_home >= 40, "back home: a sample at every present (%d in 0.5 s)", fx::idle_calls - at_home);
    frames_for(12);
    const int later = fx::idle_calls;
    frames_for(1);
    EXPECT(fx::idle_calls - later <= 52, "10 s later: every 20 ms again (%d in 1 s)", fx::idle_calls - later);
    // (the process's affinity narrowed to 0xfffe: the widening refused, then free to move within what is left)
    arm();
    frames_for(1.2);
    frames_for(1);
    fx::reset(), fx::aff_allow = 0xfffe, fx::g_proc = 0xfffe;
    frame(45, 8, 2, 45, 35);
    EXPECT(!mkwvk::rt_home_on && fx::aff_mask == 0xfffe && fx::log.find("free to move to 0xfffe") != std::string::npos,
          "the process's affinity narrowed: free to move within it (%#llx):\n%s", (unsigned long long)fx::aff_mask, fx::log.c_str());
    // (wide 0xc003, then the process's affinity 0xf000: none of the wide mask beside the core is left, so where it may run)
    set_env("RX_VK_RT_HOME", "1");
    fx::g_proc = 0xc003, fx::g_fastest = 0xffff;
    fx::reset();
    mkwvk::rt_home = mkwvk::RtHome{};
    mkwvk::rt_home_on = false;
    mkwvk::rt_place(0xc000);
    set_env("RX_VK_RT_HOME", nullptr);
    EXPECT(mkwvk::rt_home_on && mkwvk::rt_home.wide == 0xc003, "armed with wide 0xc003");
    frames_for(1.2);
    frames_for(1);
    fx::reset(), fx::aff_allow = 0xf000, fx::g_proc = 0xf000;
    frame(45, 8, 2, 45, 35);
    EXPECT(!mkwvk::rt_home_on && fx::aff_mask == 0xf000, "the wide mask's other core gone: free to move to the process's 0xf000, "
          "not kept home (%#llx):\n%s", (unsigned long long)fx::aff_mask, fx::log.c_str());
    fx::g_proc = 0xffff;
    // (11-22's step 3, in the 10 s of a sample at every present: a 62.1 ms window, 11.4 ms on the CPU, a job wait of 49.4 ms in which it woke 32.9 ms late, both
    // processors of its core taken by others 35 ms: the overlap bound over the window is -8.6 ms, but each processor was
    // busy with others longer than the wake: a hold)
    arm();
    frames_for(1.2);
    frames_for(1);
    fx::reset();
    frame(200, 20, 0, 5, 0);   // (a load's blocking: from here a sample at every present, as after going home)
    frame(11.5, 9.0, 2.2, 1.5, 0);
    frame_job(62.1, 11.4, 49.4, 32.9, 35, 35);
    EXPECT(fx::aff_calls == 1 && fx::aff_mask == 0xffff, "a 33 ms wake in a long window with waits, its core taken: a hold (%d calls)",
          fx::aff_calls);
    // (the per-processor rule's terms, each in the fine sampling after a load's block as above: the wake must reach
    // RX_VK_RT_HOME_MS, the least busy processor counts (not the most busy, not their sum), and its CPU time and its other
    // waits are taken out of it)
    const auto fine = [] {
        arm();
        frames_for(1.2);
        frames_for(1);
        fx::reset();
        frame(200, 20, 0, 5, 0);
        frame(11.5, 9.0, 2.2, 1.5, 0);
    };
    fine();
    frame_job(40, 5, 3.9, 3.9, 30, 10);   // (the recorder on 14 then another thread on 15, one after the other, a 3.9 ms wake)
    EXPECT(fx::aff_calls == 0, "a 3.9 ms wake (under RX_VK_RT_HOME_MS), each processor busy in turn: no hold (%d calls)", fx::aff_calls);
    fine();
    frame_job(45, 8, 37, 35, 40, 0);      // (a 35 ms wake; 14 taken 40 ms, 15 running only the thread itself)
    EXPECT(fx::aff_calls == 0, "a 35 ms wake with one processor of its core taken, the other free: no hold (%d calls)", fx::aff_calls);
    fine();
    frame_job(40, 5, 30, 5, 20, 20);      // (a 5 ms wake; both processors taken 20 ms, inside its 25 ms of waiting for work)
    EXPECT(fx::aff_calls == 0, "a 5 ms wake, its core taken only while it waited for work: no hold (%d calls)", fx::aff_calls);
    fine();
    frame_job(400, 20, 5, 5, 260, 260);   // (400 ms: 375 ms blocked, a 5 ms wake; each processor busy 260 ms, together 120)
    EXPECT(fx::aff_calls == 0, "a 400 ms window with a 5 ms wake, each processor busy but together only 120 ms: no hold (%d calls)",
          fx::aff_calls);
    fine();
    frame_job(400, 20, 230, 225, 260, 260);   // (400 ms: a 225 ms wake, each processor busy 260 ms with others)
    EXPECT(fx::aff_calls == 1 && fx::aff_mask == 0xffff, "a 400 ms window with a 225 ms wake, each processor taken: a hold (%d calls)",
          fx::aff_calls);
    fine();
    frame_job(62.1, 11.4, 21.5, 5, 35, 35);   // (as 11-22's step 3, but a 5 ms wake: the threshold is RX_VK_RT_HOME_MS, no more)
    EXPECT(fx::aff_calls == 1 && fx::aff_mask == 0xffff, "a 5 ms wake in a long window with waits, its core taken: a hold (%d calls)",
          fx::aff_calls);
    // (v3: a hold that starts while it waits for a job, through the real job_wait. Ordinary frames whose job comes 0.009 ms
    // after it is handed over, then one whose job starts 35 ms late with its core idle (Windows slow, nobody held it): no
    // hold; then 35 ms late with both processors of its core taken by others: a hold)
    arm();
    frames_for(1.2);
    frames_for(1);
    fx::reset();
    for (int i = 0; i < 900; i++) frame_job(11.5, 9.0, 2.2, 0.009, 1.5, 0);
    frame_job(45, 8, 37, 35, 0, 0);
    EXPECT(fx::aff_calls == 0 && mkwvk::rt_home.guard.blocked >= 1, "a late wake with its core idle: blocked, not held (%d calls)",
          fx::aff_calls);
    EXPECT(fx::log.find("woke 35.0 ms late in them") != std::string::npos && fx::log.find("at least: blocked, not held") != std::string::npos,
          "the long present's line: %s", fx::log.c_str());
    for (int i = 0; i < 20; i++) frame_job(11.5, 9.0, 2.2, 0.009, 1.5, 0);
    frame_job(45, 8, 37, 35, 45, 35);
    EXPECT(fx::aff_calls == 1 && fx::aff_mask == 0xffff && mkwvk::rt_home.guard.holds == 1,
          "held 35 ms in its job wait, its core taken: a hold (%d calls, %llu holds)", fx::aff_calls,
          (unsigned long long)mkwvk::rt_home.guard.holds);
    EXPECT(fx::log.find("at least: held, free to move") != std::string::npos, "the held present's line");
    // (v3: going home takes the readings: the first 45 ms frame after the return home with a 35 ms hold in it is a hold at
    // once, not only the second; the count 1 -> 2 at the first of them)
    until_home();
    EXPECT(mkwvk::rt_home.guard.holds == 1, "home after the stay");
    frame(45, 8, 2, 45, 35);
    EXPECT(mkwvk::rt_home.guard.holds == 2 && fx::aff_mask == 0xffff, "the first 45 ms frame with a 35 ms hold after going home: "
          "a hold (%llu holds)", (unsigned long long)mkwvk::rt_home.guard.holds);
    frame(45, 8, 2, 45, 35);
    EXPECT(mkwvk::rt_home.guard.holds == 2, "the second, wide: not counted");
    frames_for(8);
    EXPECT(fx::log.find("the longest wake from a job wait 35.00 ms") != std::string::npos, "the 600 presents' line: the longest wake");
    // (holds at once after each return home: stays 4 (above), 8, 16 s; home after the 16 s stay, more than kFineNs after the
    // hold, a sample at every present again)
    for (int stay : {8, 16}) {
        until_home();
        frame(45, 8, 2, 45, 35);
        EXPECT(fx::aff_mask == 0xffff && mkwvk::rt_home.guard.hold_stay == stay * 1000000000ll, "a hold: %d s (%lld)", stay,
              (long long)mkwvk::rt_home.guard.hold_stay);
    }
    until_home();
    const int home16 = fx::idle_calls;
    for (int i = 0; i < 10; i++) frame(11.5, 9.0, 2.2, 1.5, 0);
    EXPECT(fx::idle_calls - home16 == 10, "home after a 16 s stay: a sample at every present (%d in 10)", fx::idle_calls - home16);
    // (a hold, then the move home meets a 35 ms hold itself: the first window at home has it)
    frame(45, 8, 2, 45, 35);
    EXPECT(fx::aff_mask == 0xffff, "a hold");
    const uint64_t before_move = mkwvk::rt_home.guard.holds;
    fx::move_hold_ns = 35 * kMsNs, fx::move_to = 0xc000;
    until_home();
    EXPECT(!fx::move_hold_ns, "the move home met the hold");
    frame(11.5, 9.0, 2.2, 1.5, 0);
    EXPECT(mkwvk::rt_home.guard.holds == before_move + 1 && fx::aff_mask == 0xffff,
          "held 35 ms by the move home: a hold at the first present there (%llu holds)", (unsigned long long)mkwvk::rt_home.guard.holds);
    // (round 2, BeanBot's review of #2240: another program holds both processors of its core 300 ms at a time, again and
    // again, so each held present comes over 250 ms after the one before: a hold each time it is home, the stays doubling)
    arm();
    frames_for(1.2);
    frames_for(1);
    fx::reset();
    for (int stay : {2, 4, 8, 16}) {
        frames_for(0.5);
        const int calls = fx::aff_calls;
        frame(311.5, 9.0, 2.2, 311.5, 300);   // (held 300 ms: both processors taken by others)
        EXPECT(fx::aff_calls == calls + 1 && fx::aff_mask == 0xffff && mkwvk::rt_home.guard.hold_stay == stay * 1000000000ll,
              "held 300 ms at home: one call, wide for %d s (%d calls, %lld)", stay, fx::aff_calls - calls,
              (long long)mkwvk::rt_home.guard.hold_stay);
        frame(311.5, 9.0, 2.2, 311.5, 300);   // (held again while wide: nothing)
        EXPECT(fx::aff_calls == calls + 1, "held again while wide: no call");
        until_home();
    }
    EXPECT(mkwvk::rt_home.guard.holds == 4 && mkwvk::rt_home.guard.long_holds == 4, "four holds in long windows (%llu, %llu)",
          (unsigned long long)mkwvk::rt_home.guard.holds, (unsigned long long)mkwvk::rt_home.guard.long_holds);
    EXPECT(fx::log.find("its core taken by others 297.8 ms at least (over 250 ms: each 155.") != std::string::npos &&
          fx::log.find(" ms): held, free to move") != std::string::npos, "the long held present's line:\n%s", fx::log.c_str());
    EXPECT(fx::log.find("held off its core (hold 4): in 311.5 ms it lost 300.3 ms") != std::string::npos, "the 4th hold's line:\n%s",
          fx::log.c_str());
}
// (a game's thread hands a present over while the render thread is a frame behind: the real enqueue's wait for room, steps
// of 100 ms; ran: the share of each the render thread spends on the CPU; the wait ends after `steps` of them; until_ms:
// skip_tail_wait's wait for the job handed over, with that deadline (rt_held_wait_until). Returns at which step the render
// thread was widened (0: never))
static int starve_n;   // (the steps the last starve's wait took: it may end only once its predicate holds)
static bool starve_ok;   // (the deadline wait's answer: done before its deadline)
static int64_t starve_ns;   // (how long the last starve's wait took)
static int starve(double ran, int steps, bool idle = false, int off_at = 0, int on_at = 0, int64_t late_ns = 0, int until_ms = 0) {
    using namespace mkwvk;
    queue_reset();
    if (idle || until_ms) hand(JOB_SUBMIT);   // (handed over and not replayed: wait_queue_empty waits for it)
    else q_presents = presents_ahead();
    const int calls = fx::aff_calls;
    int n = 0, at = 0;
    fx::game_wait = [&] {
        fx::cpu_ns += (int64_t)(100e6 * ran);
        n++;
        if (!at && fx::aff_calls > calls && fx::aff_handle == (HANDLE)5) at = n;
        if (n == off_at) rt_rescue = 0;   // (the guard gave up meanwhile)
        if (n == on_at) rt_rescue = 1;    // (armed meanwhile)
        if (n == 2) fx::now_ns += late_ns;   // (a timeout that came late)
        if (n >= steps) {   // (the render thread caught up: the wait's own predicate ends it)
            if (idle || until_ms) q_done = q_handed;
            else q_presents = 0;
        }
        if (n > 60) std::fprintf(stderr, "FAIL: a game thread's wait never ended (%d steps)\n", n), std::exit(1);
    };
    const int64_t t0 = fx::now_ns;
    if (until_ms) {
        std::unique_lock lk(q_mu);
        const uint64_t upto = q_handed;
        starve_ok = rt_held_wait_until(lk, q_idle, fx_steady::now() + std::chrono::milliseconds(until_ms),
                                       [upto] { return q_done >= upto; });
    } else if (idle) wait_queue_empty();
    else hand(JOB_PRESENT);
    starve_ns = fx::now_ns - t0;
    fx::game_wait = nullptr;
    starve_n = n;
    queue_reset();
    return at;
}
static void rearm() {   // (RX_VK_RT_HOME unset, the 8-core CPU with SMT: placed, armed, its TSC rate known)
    using namespace mkwvk;
    set_env("RX_VK_RT_HOME", nullptr);
    fx::g_proc = 0xffff, fx::g_fastest = 0xffff;
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0, rt_rescue_thread = nullptr;
    rt_place(0xc000);
    frames_for(1.2);
}
static void rescue() {
    using namespace mkwvk;
    // (the default arms it, before its first pin)
    set_env("RX_VK_RT_HOME", nullptr);
    fx::g_proc = 0xffff, fx::g_fastest = 0xffff;
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0, rt_rescue_thread = nullptr;
    const int sn = q_space.notes, in = q_idle.notes;
    int at_pin = -1;
    fx::on_aff = [&](HANDLE t, uint64_t m) { if (t == (HANDLE)1 && m == 0xc000 && at_pin < 0) at_pin = rt_rescue.load(); };
    rt_place(0xc000);
    fx::on_aff = nullptr;
    EXPECT(rt_home_on && rt_rescue.load() == 1 && rt_rescue_thread == (HANDLE)5 && fx::open_calls == 1 && at_pin == 1,
          "the default arms the rescue before its pin (state %d, at the pin %d)", rt_rescue.load(), at_pin);
    EXPECT(q_space.notes > sn && q_idle.notes > in, "the arming wakes the game threads' waits (a plain one then times itself)");
    // (held off through the wait, from the start on (no TSC rate needed): it runs none of 1 s)
    fx::reset();
    const uint64_t r0 = rt_rescues.load();
    // (each window of 300 ms it stays held: widened again, as it must be when its own move home crossed the first widening
    // (sol's fourth review))
    int at = starve(0, 10);
    EXPECT(at == 5 && fx::aff_calls == 2 && fx::aff_mask == 0xffff && (rt_rescues.load() >> 32) == (r0 >> 32) + 2
          && (rt_rescues.load() & 0xffffffffull) == 300 && fx::game_timed == 10 && fx::game_plain == 0 && starve_n == 10,
          "held off while the game waits: widened at its 4th look (seen at the 5th step), and again at its 7th (at %d, %d calls, "
          "%llu rescues, %llu ms, %d timed waits)", at, fx::aff_calls, (unsigned long long)((rt_rescues.load() >> 32) - (r0 >> 32)),
          (unsigned long long)(rt_rescues.load() & 0xffffffffull), fx::game_timed);
    frame(11.5, 9.0, 2.2, 1.5, 0);
    EXPECT(rt_home.guard.wide && rt_home.guard.holds == 1 && rt_home.guard.rescues == 1 && rt_home.guard.hold_stay == 2000000000ll
          && fx::aff_calls == 3 && fx::aff_handle == (HANDLE)1 && fx::aff_mask == 0xffff
          && fx::log.find("could not present (hold 1, rescue 1): a game's thread waited for it 300 ms") != std::string::npos,
          "the rescue counted at the next present as a hold of 2 s, and the widening made its own (%d calls):\n%s", fx::aff_calls,
          fx::log.c_str());
    const int wide_calls = fx::aff_calls;
    const uint64_t wide_n = rt_rescues.load();
    starve(0, 10);
    frame(11.5, 9.0, 2.2, 1.5, 0);
    EXPECT(rt_home.guard.holds == 1 && rt_home.guard.wide && fx::aff_calls == wide_calls && rt_rescues.load() == wide_n,
          "wide: a block is no hold, no rescue (%llu holds, %d calls; sol's fifth review)", (unsigned long long)rt_home.guard.holds,
          fx::aff_calls - wide_calls);
    // (a rescue before every present while wide (a driver that blocks each present): the stay still ends)
    for (int i = 0; i < 300 && fx::aff_mask != 0xc000; i++) rt_rescues += 1ull << 32, frame(11.5, 9.0, 2.2, 1.5, 0);
    EXPECT(fx::aff_mask == 0xc000, "rescues at every present while wide: home after the stay all the same (%#llx)",
          (unsigned long long)fx::aff_mask);
    until_home();
    EXPECT(rt_rescue.load() == 1, "home again: still armed (state %d)", rt_rescue.load());
    // (through wait_queue_empty: the same; the stay doubled to 4 s)
    fx::reset();
    EXPECT(starve(0, 10, true) == 5 && starve_n == 10, "wait_queue_empty's wait: rescued (%d steps)", starve_n);
    frame(11.5, 9.0, 2.2, 1.5, 0);
    EXPECT(rt_home.guard.holds == 2 && rt_home.guard.hold_stay == 4000000000ll, "the second rescue: a 4 s stay");
    until_home();
    // (it ran: all of the wait, a third of it; a wait under 250 ms; a widening refused)
    fx::reset();
    const uint64_t r1 = rt_rescues.load();
    EXPECT(starve(1.0, 10) == 0 && starve(0.34, 10) == 0 && starve(0, 2) == 0 && fx::aff_calls == 0 && rt_rescues.load() == r1,
          "a thread that ran, a short wait: no rescue (%d calls)", fx::aff_calls);
    fx::aff_ok = false;
    starve(0, 10);
    EXPECT(rt_rescues.load() == r1, "a refused rescue: not counted");
    fx::aff_ok = true;
    // (a fifth of the time on the CPU: a rescue, the stay doubled to 8 s)
    fx::reset();
    EXPECT(starve(0.2, 10) == 5, "it ran a fifth: rescued");
    frame(11.5, 9.0, 2.2, 1.5, 0);
    EXPECT(rt_home.guard.holds == 3 && rt_home.guard.rescues == 3 && rt_home.guard.hold_stay == 8000000000ll,
          "the third rescue: an 8 s stay (%lld ns, %llu holds)", (long long)rt_home.guard.hold_stay,
          (unsigned long long)rt_home.guard.holds);
    // (a rescue whose widening the guard's own move home then undid: the render thread widens itself at its next present)
    bool fired = false;
    fx::on_aff = [&](HANDLE t, uint64_t m) { if (!fired && t == (HANDLE)1 && m == 0xc000) rt_rescues += 1ull << 32, fired = true; };
    const int64_t give = fx::now_ns + 40'000'000'000ll;
    while (!fired && fx::now_ns < give) frame(11.5, 9.0, 2.2, 1.5, 0);
    fx::on_aff = nullptr;
    EXPECT(fired && fx::aff_mask == 0xc000, "the move home after a rescue (%#llx)", (unsigned long long)fx::aff_mask);
    frame(11.5, 9.0, 2.2, 1.5, 0);
    EXPECT(fx::aff_mask == 0xffff && rt_home.guard.wide && rt_home.guard.rescues == 4,
          "a rescue crossed by the move home: wide again at the next present, counted (%#llx)", (unsigned long long)fx::aff_mask);
    until_home();
    // (the process's affinity narrowed since the start: the rescue within it; a waiting thread of another processor group:
    // the free placement's mask as it was)
    fx::reset(), fx::g_proc = 0xfffe, fx::aff_allow = 0xfffe;
    EXPECT(starve(0, 10) == 5 && fx::aff_mask == 0xfffe, "the process narrowed to 0xfffe: rescued within it (%#llx)",
          (unsigned long long)fx::aff_mask);
    fx::g_proc = 0xffff, fx::aff_allow = ~0ull;
    frame(11.5, 9.0, 2.2, 1.5, 0);
    until_home();
    fx::reset(), rt_home.group = 1, fx::g_proc = 0x3;
    starve(0, 10);
    EXPECT(fx::aff_mask == 0xffff, "a waiting thread in another group: the free placement as it was (%#llx)",
          (unsigned long long)fx::aff_mask);
    rt_home.group = 0, fx::g_proc = 0xffff;
    frame(11.5, 9.0, 2.2, 1.5, 0);
    until_home();
    // (a window of 300.5 ms: 301 ms in the count, rounded up)
    starve(0, 5, false, 0, 0, 500000);
    EXPECT((rt_rescues.load() & 0xffffffffull) == 301, "a 300.5 ms window: 301 ms (%llu)", (unsigned long long)(rt_rescues.load() & 0xffffffffull));
    frame(11.5, 9.0, 2.2, 1.5, 0);
    until_home();
    // (the guard gives up in a timed wait: the plain wait from then on, until done; armed during a plain wait: timed then)
    fx::reset();
    starve(0, 10, false, 4);   // (off at the step its 4th look would rescue at)
    EXPECT(fx::game_timed == 4 && fx::game_plain == 1 && fx::aff_calls == 0 && starve_n == 10, "the guard off in a timed wait: the "
          "plain wait then, until done (%d timed, %d plain, %d steps)", fx::game_timed, fx::game_plain, starve_n);
    fx::reset(), rt_rescue = 0;
    starve(0, 10, false, 0, 2);
    EXPECT(fx::game_plain == 1 && fx::game_timed == 8 && starve_n == 10, "armed during the plain wait: timed from then, until done "
          "(%d timed, %d plain, %d steps)", fx::game_timed, fx::game_plain, starve_n);
    rt_rescue = 1;
    // (the guard's own widening: rt_at_home cleared only after its move, so a hold in that gap is still a rescue's to see:
    // sol's sixth review)
    frame(11.5, 9.0, 2.2, 1.5, 0);   // (the rescues of the waits above, counted)
    until_home();
    frames_for(1);
    int at_widen = -1;
    fx::on_aff = [&](HANDLE t, uint64_t m) { if (t == (HANDLE)1 && m == 0xffff && at_widen < 0) at_widen = rt_at_home.load(); };
    frame(45, 8, 2, 45, 35);
    fx::on_aff = nullptr;
    EXPECT(at_widen == 1 && !rt_at_home.load() && rt_home.guard.wide, "the guard's widening: home still said at its move (%d), "
          "not after it", at_widen);
    until_home();
    EXPECT(rt_at_home.load(), "home again: said");
    // (skip_tail_wait's wait for its job, with a deadline: held off, rescued as the others; the deadline gone by first: out of
    // time, after 250 ms of steps; done at the deadline, or in the one wait it makes with its deadline gone by already: done
    // (sol's review); not armed: one wait, which the arming ends)
    rearm(), fx::reset();
    EXPECT(starve(0, 10, false, 0, 0, 0, 2000) == 5 && starve_n == 10 && starve_ok && fx::game_timed == 10 && starve_ns == 1000 * kMsNs,
          "the deadline wait held off: rescued at its 4th look, then done (%d steps, %d timed, %lld ns)", starve_n, fx::game_timed,
          (long long)starve_ns);
    rearm(), fx::reset();
    EXPECT(starve(0, 10, false, 0, 0, 0, 250) == 0 && starve_n == 3 && !starve_ok && starve_ns == 250 * kMsNs,
          "the deadline at 250 ms: out of time then, no rescue (%d steps, %lld ns)", starve_n, (long long)starve_ns);
    rearm(), fx::reset();
    EXPECT(starve(0, 3, false, 0, 0, 0, 300) == 0 && starve_n == 3 && starve_ok && starve_ns == 300 * kMsNs,
          "done at its deadline, 300 ms: done (%d steps, %lld ns)", starve_n, (long long)starve_ns);
    rearm(), fx::reset();
    const uint64_t r_end = rt_rescues.load() >> 32;
    EXPECT(starve(0, 10, false, 0, 0, 0, 400) == 0 && starve_n == 4 && !starve_ok && starve_ns == 400 * kMsNs
          && (rt_rescues.load() >> 32) == r_end + 1,
          "held off up to its deadline at 400 ms: rescued at its 4th look, the last (%d steps, %llu rescues)", starve_n,
          (unsigned long long)((rt_rescues.load() >> 32) - r_end));
    for (const int armed : {1, 0}) {
        rearm(), fx::reset(), rt_rescue = armed;
        EXPECT(starve(0, 1, false, 0, 0, 0, -1) == 0 && starve_n == 1 && starve_ok && starve_ns == 0,
              "its deadline gone by already (armed %d): one wait, done in it (%d steps, %lld ns)", armed, starve_n, (long long)starve_ns);
        rearm(), fx::reset(), rt_rescue = armed, fx::expired_holds = true;   // (libc++: that wait returns at once, q_mu kept)
        EXPECT(starve(0, 1, false, 0, 0, 0, -1) == 0 && starve_n == 0 && !starve_ok && starve_ns == 0 && fx::game_timed == 1,
              "its deadline gone by already, libc++'s wait (armed %d): one call, out of time at once (%d steps, %d timed)", armed,
              starve_n, fx::game_timed);
    }
    // (a step woken late, past its deadline: out of time then, as the one wait is; not another wait in which the job is done:
    // sol's third review. The 2nd step, to 200 ms of a 250 ms deadline, wakes at 360 ms; the job is done in a 3rd. Its look
    // still runs, and the render thread held off since the first, at 100 ms, is rescued there: sol's fifth)
    rearm(), fx::reset();
    const uint64_t r_late = rt_rescues.load() >> 32;
    EXPECT(starve(0, 3, false, 0, 0, 160 * kMsNs, 250) == 0 && starve_n == 2 && !starve_ok && starve_ns == 360 * kMsNs
          && (rt_rescues.load() >> 32) == r_late + 1,
          "a step woken past its deadline (360 of 250 ms): rescued at its look, out of time then (%d steps, %lld ns, %llu rescues)",
          starve_n, (long long)starve_ns, (unsigned long long)((rt_rescues.load() >> 32) - r_late));
    // (armed as the unarmed wait reaches its deadline, 250 ms: out of time then, as the one wait; not a step after it in which
    // the job is done (sol's fourth review))
    rearm(), fx::reset(), rt_rescue = 0;
    EXPECT(starve(0, 4, false, 0, 3, 0, 250) == 0 && starve_n == 3 && !starve_ok && fx::game_timed == 1 && starve_ns == 250 * kMsNs,
          "armed at its deadline: out of time then (%d steps, %d timed, %lld ns)", starve_n, fx::game_timed, (long long)starve_ns);
    rearm(), fx::reset(), rt_rescue = 0;
    starve(0, 10, false, 0, 3, 0, 2000);
    EXPECT(fx::game_timed == 1 + 7 && starve_n == 10 && starve_ok, "the deadline wait armed meanwhile: steps from then, until done "
          "(%d timed, %d steps)", fx::game_timed, starve_n);
    // (the guard off, 0: the plain wait, nothing armed)
    set_env("RX_VK_RT_HOME", "0");
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0;
    rt_place(0xc000);
    EXPECT(starve(0, 10) == 0 && fx::game_plain == 1 && fx::game_timed == 0 && rt_rescue.load() == 0 && fx::open_calls == 0
          && starve_n == 10, "RX_VK_RT_HOME=0: the plain wait (%d plain, %d timed)", fx::game_plain, fx::game_timed);
    // (no handle on the render thread: the guard without the rescue, said; its own moves leave it off)
    set_env("RX_VK_RT_HOME", nullptr);
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0, fx::open_ok = false;
    rt_place(0xc000);
    EXPECT(rt_home_on && rt_rescue.load() == 0 && fx::log.find("no handle on the render thread") != std::string::npos,
          "no handle: no rescue, said:\n%s", fx::log.c_str());
    frames_for(1.2);
    frame(45, 8, 2, 45, 35);   // (held: the guard's own move, then home again)
    EXPECT(rt_home.guard.wide && rt_rescue.load() == 0, "no handle: the guard's widening leaves the rescue off (state %d)", rt_rescue.load());
    until_home();
    EXPECT(rt_rescue.load() == 0, "no handle: going home leaves the rescue off (state %d)", rt_rescue.load());
    // (rt_home_off could not free it: the rescue still armed, and a rescue then ends the retries)
    rearm();
    fx::reset(), fx::aff_ok = false;
    frame(45, 8, 2, 45, 35);
    EXPECT(!rt_home_on && rt_rescue.load() == 1, "not freed: armed (state %d)", rt_rescue.load());
    fx::aff_ok = true;
    EXPECT(starve(0, 10) == 5, "not freed and held: rescued");
    frame(11.5, 9.0, 2.2, 1.5, 0);
    EXPECT(rt_rescue.load() == 0 && !rt_home.freeing && fx::log.find("a waiting game thread freed it") != std::string::npos,
          "the rescue ended the retries (state %d):\n%s", rt_rescue.load(), fx::log.c_str());
    // (the process's default CPU sets: 0-5 leave the reserved core out, so the default does as 0; all of them keep it)
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0;
    for (ULONG i = 0; i < 6; i++) fx::proc_sets.push_back(256 + i);
    rt_place(0xc000);
    EXPECT(!rt_home_on && rt_rescue.load() == 0 && fx::aff_mask == 0xffff && fx::ideal == 15 && fx::sets_calls == 1
          && fx::log.find("is not all in the process's CPU sets 0x3f: free to move, as 0") != std::string::npos,
          "CPU sets without the reserved core: as 0 (%#llx):\n%s", (unsigned long long)fx::aff_mask, fx::log.c_str());
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0;
    for (ULONG i = 0; i < 16; i++) fx::proc_sets.push_back(256 + i);
    rt_place(0xc000);
    EXPECT(rt_home_on && fx::aff_mask == 0xc000, "CPU sets with the reserved core: kept home (%#llx)", (unsigned long long)fx::aff_mask);
    // (more than 1024 ids: as many as it says)
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0;
    for (ULONG i = 0; i < 6; i++) fx::proc_sets.push_back(256 + i);
    for (ULONG i = 0; i < 1100; i++) fx::proc_sets.push_back(5000 + i);
    rt_place(0xc000);
    EXPECT(!rt_home_on && fx::aff_mask == 0xffff && fx::sets_calls == 2, "1106 CPU set ids without the reserved core: as 0 (%#llx, "
          "%d calls)", (unsigned long long)fx::aff_mask, fx::sets_calls);
    rt_rescue = 0;
}
#endif

TEST_CASE("rt_pin") {
    guard_rule();
    placement();
    queue_wake();
#if defined(RT_FIXTURE_WIN32) && !defined(RT_FIXTURE_NO_CLOCK)
    guard_wired();
    rescue();
#endif
    CHECK(fx::failures == 0);
}

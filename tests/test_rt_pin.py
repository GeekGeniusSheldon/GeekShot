"""Where the render thread may run on Windows (gpu/vk/rt_pin.h, gpu/vk/vk_replay.cpp rt_place, rt_home_frame): RX_VK_RT_HOME.

Since #838 the render thread on Windows prefers the core the host keeps free of the game's threads (its ideal processor) and
may run on every core of the fastest kind. RX_VK_RT_HOME=1 (unset on Windows since 11-27: the default) keeps it to that
core with a guard: when, between two presents at
least 20 ms apart, it lost RX_VK_RT_HOME_MS off the CPU outside its own waits AND every processor of its core it could run
on (the ones not parked) was taken by other threads together for at least as long as that (a lower bound from their idle
counts), it was held off, and it may move as before for 2 s, doubled for each hold within a minute at home, 30 s at most.
Blocked in the driver, on a lock or on the recorder thread on its core's other processor: no hold. strict keeps it there
with no guard. 0 (the kill switch) must give exactly what the base gave, on every CPU; unset must give 1 on Windows and,
elsewhere than on Windows, exactly what the base gave: there nothing changes whatever the switch says.

The placement: the real rt_pin.h and the real rt_place cut from vk_replay.cpp, with the Windows calls it makes stubbed,
built three ways (as on Windows, as on Windows on a CPU without the guard's clock, and as elsewhere), over made-up CPUs: one
kind with SMT (8 cores, 16 logical processors), SMT off, a hybrid one (6 performance cores with SMT, 8 efficiency cores),
6 and 4 cores, a single core; each with the process on every processor, kept off the first core, and kept off the reserved
core (a launcher's affinity mask: #1776's case), and a hybrid one whose reserved core is an efficiency core (1 and strict
refuse it). 0, and unset elsewhere than on Windows: the base's mask, ideal processor and log lines, exactly (0 adds its one
line), also when Windows refuses the mask. Unset on Windows: 1's placement and guard, its lines naming the default.

The guard: rt_pin::Guard with a fake clock (lost 35 ms with its core taken by others 35 ms: a hold; lost 180 ms with the core
idle, a load's blocking: none; lost 25 ms with one processor taken (the recorder): none; lost 3 ms: none; the core taken
while nothing was lost: none; a window over 250 ms judged with each fact over half of it (a compile where it ran, a load
where it blocked, a second of small losses, a second lost with the core taken only 300 ms: none; another program holding
its core 300 ms at a time, again and again: a hold each time it is home, the stays doubling; RX_VK_RT_HOME_MS=1000 reached
by a 1 s hold, not by 999 ms);
small losses in two windows are not summed; stays 2, 4, 8, 16, 30, 30 s for holds 20 s apart at home, back to 2 s after a
minute at home), and through the real bh_shown, rt_home_frame and rt_place with a fake clock, cycle count, waits and the
processors' idle counts and parked processors: widening and going home are one affinity call each, never one a present;
the waiting for the recorder on the core's other processor is no hold, a hold with that processor parked is one; a count
that cannot be read or goes backwards, or an affinity call that fails, leaves the thread free to move, as unset. And the
real FpsRtWait, fps_rt_wait_sum and fps_rt_waited cut from vk_fps.cpp: the render thread's waits summed once asked, with
the counter's Breakdown off, by kind, and on no other thread.

v3 (11-22): the wake from the job wait. The real job_wait, gate_open, gate_ready, rt_ready_note, gate_need_value, enqueue and
wait_queue_empty cut from vk_replay.cpp, on a fake mutex, condition variable and clock: a job handed over to the waiting
thread that starts 35 ms later: a 35 ms wake delay, and through rt_home_frame a hold when every processor of its core was
taken meanwhile, none when the core was idle (Windows slow to wake it, nobody held it); a job handed over while it ran (30 ms
behind a running job), a present 8 ms at the frame gate behind its submit, a wait that ends by its deadline with no job: none
counted; the gate's deadline: from the deadline, never from before the thread slept; the stamp once, by each of the three
places that let a job go. And going home takes the readings: after a return home, a 45 ms frame with a 35 ms hold is a hold
at once (the count 1 -> 2 at the first of them); the lines for presents over 40 ms after the one before.
Round 2 (BeanBot's review of #2240): windows over 250 ms are judged, each fact over half the window; through rt_home_frame,
long windows where it compiled, blocked or lost a little at a time are no hold, and 300 ms holds again and again widen it
at each return home, with the stays 2, 4, 8, 16 s; round 3: the log never shows "taken by others" below zero (the
i5-12400's -17.8 ms was the raw lower bound of a window with a processor free); in a long window a short wake delay does not let each processor's
own busy time stand in for the core taken together (sol's review of round 2); the present's fence wait (FpsRtWait of kind
-1) is summed in the waits and not in the counter's render lane.

Round 4 (sol's review of the default, 11-27): a hold that never lets the render thread present is seen by the game's
thread that waits for it (rt_held_wait, rt_rescue_look, through the real enqueue; main's skip_tail_wait with its deadline,
rt_held_wait_until, the same, and out of time at its deadline): held off through 250 ms or more of the
wait (it ran under a quarter of it), it is widened, once, and the guard counts that hold at the next present with the stay
doubling; a thread that ran (all of the wait, a third of it), a wait under 250 ms, a thread already wide: no rescue; the
guard off (0): the plain wait, as before; rt_home_off and a missing thread handle leave the rescue off; a refused widening
in rt_home_off is tried again a second later; the process's default CPU sets without the reserved core: 1 and the
default do as 0 (0 reads none of them); RX_VK_RT_HOME_MS not understood is said only where there is a guard. Round 5 (sol's second
review): the rescue from the arming on (no TSC rate needed), through wait_queue_empty too (its predicate evaluated); going
home publishes the rescue before the move, and a rescue between the two widens it again; a rescue's mask within the
process's affinity now; a waiting thread's compare-and-swap that loses to the guard giving up leaves it off; the arming
wakes the waits; a timed wait goes back to the plain one when the guard gives up; with no handle the guard's own moves
leave the rescue off; rt_home_off that could not free it keeps the rescue armed, and a rescue then ends its retries; CPU
sets of more than 1024 ids.

Broken variants that must fail: fact 2 left out (11-20's rule); the stay latched after three holds; the stay not doubled;
no 30 s cap; no reset after a quiet minute; a window over 250 ms not judged (v3: 300 ms holds missed), judged by
RX_VK_RT_HOME_MS alone (its small losses add up), needing all of itself, or each fact's half-window bar left out; unset made 0
on Windows (the default lost), unset made 1 elsewhere, 0 or a value not understood taken as the default, rt_place reading
unset as 0, the default's lines not naming it; round 4's: no rescue, a rescue without the cycle count, a rescue from the first look, a
rescue not counted by the guard, a rescue counted without its stay, a rescue while wide, the move home not re-arming it,
rt_home_off leaving it armed, a timed wait with the guard off, the CPU sets not read, a refused widening not tried again,
RX_VK_RT_HOME_MS's line with the guard off; round 5's: home published after the move, no widening again after a rescue
at the move, a rescue with the mask of the start, a lost compare-and-swap stored anyway, no wake at the arming, a timed
wait that keeps timing after the guard gave up, the state set without a handle, rt_home_off's failure disarming the rescue,
the retry ignoring a rescue, CPU sets over 1024 ids ignored, wait_queue_empty's predicate off by one; the placement
pinning outside the
process's affinity; an efficiency core kept; rt_home_frame setting the affinity at every present; others taken from the
time alone (no idle counts); fact 2 as the processors' sum (the recorder's case); fact 2 not taking its waits out; a
processor parked when read taken as parked the whole window; parked processors not taken out; the waits not taken out; a
failed affinity call ignored; rt_home_off widening to the mask refused before, keeping the thread home when nothing of
the wide mask is left, or giving up with the process's affinity unreadable; no sample at every present after a window
that lost the time; bh_shown no longer calling the guard; fps_rt_wait_sum doing nothing;
FpsRtWait not summing; FpsRtWait not timed with the Breakdown off; the waits by kind not summed. v3's: the wake taken from
every job's hand-over (11-21's proposal: ordinary play holds); the wake delay left in the waits (v2: a hold in the wait
missed); the readings not taken when it goes home (v2); no stamp at enqueue, at gate_need_value, at wait_queue_empty; a
stamp while the gate is shut; the gate's deadline without the wait's floor; the stamp not cleared when the wait ends.

python -I -B tests/test_rt_pin.py [--cxx clang++]
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import block, between  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#include "longshot_env.h"
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "rt_pin.h"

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

#define CHECK(ok, ...) do { if (!(ok)) { std::fprintf(stderr, "FAIL line %d: ", __LINE__); std::fprintf(stderr, __VA_ARGS__); \
    std::fprintf(stderr, "\n"); fx::failures++; } } while (0)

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
    uint64_t value = 0;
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
@QCUT@
@BH@
@CUT@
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
        CHECK(S(23, 0.6, -20) == Act::None, "a normal window is not held");
        CHECK(S(200, 180, -150) == Act::None && g.blocked == 1, "lost 180 ms with its core nearly idle (a load's blocking): no hold");
        CHECK(g.top_lost == 180 * ms && g.top_others == 0,
              "the most-lost window's others at least 0, not the bound below zero (the i5-12400's -17.8 ms, round 3): %lld",
              (long long)g.top_others);
        CHECK(S(30, 25, 0) == Act::None && g.blocked == 2,
              "lost 25 ms while one processor of its core ran the recorder it waited for (the core not all taken): no hold");
        CHECK(S(23, 3, 20) == Act::None, "lost 3 ms: no hold");
        CHECK(S(23, 0, 40) == Act::None, "its core busy by others while it lost nothing: no hold");
        CHECK(S(1500, 100, 1500) == Act::None, "a 1.5 s window where it ran 1.4 s (a compile), its core busy: no hold");
        CHECK(S(800, 750, 0) == Act::None, "an 800 ms window lost blocked, its core idle (a load): no hold");
        CHECK(S(2000, 100, 1500) == Act::None, "a 2 s window with 100 ms lost a little at a time: no hold (half of it needed)");
        CHECK(S(1000, 900, 300) == Act::None, "a 1 s window lost, its core taken only 300 ms: no hold (half of it needed)");
        CHECK(S(1000, 300, 900) == Act::None, "a 1 s window, its core taken, but only 300 ms lost: no hold (half of it needed)");
        CHECK(S(24, 2.5, 5) == Act::None && S(24, 2.5, 5) == Act::None, "small losses in two windows are not summed");
        CHECK(g.holds == 0 && !g.wide, "nothing counted yet");
        CHECK(S(40, 35, 35) == Act::Widen, "lost 35 ms with others on its core 35 ms: a hold");
        CHECK(g.holds == 1 && g.hold_lost == 35 * ms && g.hold_others == 35 * ms && g.hold_stay == 2 * s, "the hold counted, 2 s");
        const int64_t held = t;
        CHECK(S(40, 35, 70) == Act::None && g.holds == 1, "held again while wide: nothing, not counted");
        CHECK(g.tick(held + 2 * s - 1) == Act::None, "still wide just before 2 s");
        CHECK(g.tick(held + 2 * s) == Act::Home, "home at 2 s");
        t = held + 2 * s;
        CHECK(g.tick(t + 13 * ms) == Act::None, "home: tick does nothing");
        // (holds 20 s apart at home: the stay doubles, 30 s at most)
        const int64_t want[] = {4, 8, 16, 30, 30};
        for (int64_t w : want) {
            t += 20 * s;
            CHECK(S(40, 35, 35) == Act::Widen && g.hold_stay == w * s, "a hold 20 s after going home: %lld s, expected %lld s",
                  (long long)(g.hold_stay / s), (long long)w);
            CHECK(g.tick(g.until - 1) == Act::None, "wide before the stay ends");
            t = g.until;
            CHECK(g.tick(t) == Act::Home, "home after the stay");
        }
        t += 59 * s;
        CHECK(S(40, 35, 35) == Act::Widen && g.hold_stay == 30 * s, "59 s at home: still 30 s");
        t = g.until;
        CHECK(g.tick(t) == Act::Home, "home");
        for (int i = 0; i < 3000; i++) CHECK(S(23, 0.5, -20) == Act::None, "normal windows");
        CHECK(S(40, 35, 35) == Act::Widen && g.hold_stay == 2 * s, "a minute at home with no hold: 2 s again (%lld s)",
              (long long)(g.hold_stay / s));
        CHECK(g.home_ns > 0 && g.wide_ns >= 2 * s + 4 * s + 8 * s + 16 * s + 30 * s + 30 * s + 30 * s, "the time home and wide");
        CHECK(g.long_holds == 0, "no hold in a long window so far");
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
            for (int i = 0; i < 20; i++) CHECK(S(11.5, 0.3, -9) == Act::None, "normal windows");
            CHECK(S(311.5, 300.3, 300) == Act::Widen && g.hold_stay == w * s,
                  "held 300 ms in a 311.5 ms window: a hold, %lld s (expected %lld s)", (long long)(g.hold_stay / s), (long long)w);
            CHECK(g.hold_span == (int64_t)(311.5 * ms), "the hold's window");
            for (int i = 0; i < 3; i++) CHECK(S(311.5, 300.3, 300) == Act::None, "held again while wide: nothing");
            t = g.until;
            CHECK(g.tick(t) == Act::Home, "home after the stay");
        }
        CHECK(g.holds == 5 && g.long_holds == 5, "five holds, each in a long window (%llu, %llu)", (unsigned long long)g.holds,
              (unsigned long long)g.long_holds);
        CHECK(S(260, 250, 250) == Act::Widen, "held 250 ms in a 260 ms window (just over 250 ms): a hold");
        t = g.until;
        CHECK(g.tick(t) == Act::Home, "home");
        t += 61 * s;
        CHECK(S(250, 35, 35) == Act::Widen, "held 35 ms in a window of exactly 250 ms: RX_VK_RT_HOME_MS's bar, a hold");
    }
    {
        // (RX_VK_RT_HOME_MS at the top of its range, 1000: reached by a 1 s hold in its own window, not by 999 ms, never in a
        // window of 250 ms or less)
        Guard g;
        g.held_ns = 1000 * ms;
        CHECK(g.need(250 * ms) == 1000 * ms && g.need(1500 * ms) == 1000 * ms && g.need(3000 * ms) == 1500 * ms, "need");
        CHECK(g.sample(100 * s, 250 * ms, 240 * ms, 250 * ms) == Act::None, "1000 ms: nothing in a 250 ms window");
        CHECK(g.sample(101 * s, 1100 * ms, 999 * ms, 1100 * ms) == Act::None, "999 ms lost with 1000 ms: not held");
        CHECK(g.sample(102 * s, 1100 * ms, 1000 * ms, 999 * ms) == Act::None, "the core taken 999 ms with 1000 ms: not held");
        CHECK(g.sample(103 * s, 1100 * ms, 1000 * ms, 1000 * ms) == Act::Widen, "a 1 s hold with RX_VK_RT_HOME_MS=1000: held");
        Guard h;
        h.held_ns = 250 * ms;
        CHECK(h.need(250 * ms) == 250 * ms && h.need(251 * ms) == 250 * ms && h.need(600 * ms) == 300 * ms, "need at 250 ms");
    }
    {
        Guard g;
        g.held_ns = 10 * ms;   // (RX_VK_RT_HOME_MS=10)
        CHECK(g.sample(100 * s, 23 * ms, 9 * ms, 20 * ms) == Act::None, "9 ms lost with 10 ms: not held");
        CHECK(g.sample(100 * s + 30 * ms, 23 * ms, 11 * ms, 9 * ms) == Act::None, "11 ms lost, the core taken 9 ms, with 10 ms: not held");
        CHECK(g.sample(101 * s, 23 * ms, 11 * ms, 20 * ms) == Act::Widen, "11 ms lost with 10 ms: held");
    }
    bool known = true;
    CHECK(mode(nullptr, true) == Mode::Home, "unset on Windows: home with the guard (the default since 11-27)");
    CHECK(mode(nullptr, false) == Mode::Free, "unset elsewhere than on Windows: as 0 (the switch does nothing there)");
    CHECK(mode(nullptr, true, &known) == Mode::Home && known, "unset on Windows: known");
    for (const bool w : {true, false}) {
        CHECK(mode("", w) == Mode::Free && mode(" ", w) == Mode::Free, "empty: free, not the default (env_on_or's off)");
        CHECK(mode("0", w) == Mode::Free && mode("off", w) == Mode::Free && mode("No", w) == Mode::Free && mode("false", w) == Mode::Free,
              "0, off, no, false: free (the kill switch)");
        CHECK(mode("1", w) == Mode::Home && mode("on", w) == Mode::Home && mode(" TRUE\t", w) == Mode::Home, "1, on, true: home");
        CHECK(mode("strict", w) == Mode::Strict && mode(" Strict ", w) == Mode::Strict, "strict");
        CHECK(mode("2", w, &known) == Mode::Free && !known, "2: not understood, free (never the default)");
        CHECK(mode("auto", w, &known) == Mode::Free && !known, "auto (the 11-19 branch's): not understood, free");
        CHECK(mode("1", w, &known) == Mode::Home && known, "known");
    }
    CHECK(held_ms(nullptr) == 4 && held_ms("") == 4 && held_ms("10") == 10 && held_ms(" 7 ") == 7, "RX_VK_RT_HOME_MS");
    CHECK(held_ms("1", &known) == 1 && known && held_ms("1000", &known) == 1000 && known && held_ms("250", &known) == 250 && known,
          "RX_VK_RT_HOME_MS at its range's ends");
    CHECK(held_ms("0", &known) == 4 && !known && held_ms("1001", &known) == 4 && !known && held_ms("x", &known) == 4 && !known &&
          held_ms("5ms", &known) == 4 && !known && held_ms("99999999999", &known) == 4 && !known, "RX_VK_RT_HOME_MS out of range");
}

static void placement() {
    std::vector<Cpu> cpus = {uniform("8 cores, SMT", 8, 2), uniform("8 cores, SMT off", 8, 1), uniform("6 cores, SMT", 6, 2),
                             uniform("4 cores, SMT", 4, 2), uniform("a single core, SMT", 1, 2), uniform("a single core", 1, 1)};
    Cpu hybrid{"hybrid: 6 P-cores with SMT, 8 E-cores", {}, {}};
    for (int i = 0; i < 6; i++) hybrid.cores.push_back(3ull << (2 * i)), hybrid.cls.push_back(1);
    for (int i = 0; i < 8; i++) hybrid.cores.push_back(1ull << (12 + i)), hybrid.cls.push_back(0);
    cpus.push_back(hybrid);
    CHECK(reserved_of(cpus[0]) == 0xc000 && reserved_of(hybrid) == 0xc00 && slower_of(hybrid) == 0xff000, "the made-up CPUs");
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
                CHECK(fx::aff_calls == 1 && fx::aff_mask == want.mask, "%s, process %#llx, RX_VK_RT_HOME=%s: the mask %#llx, expected %#llx",
                      c.name, (unsigned long long)proc, en, (unsigned long long)fx::aff_mask, (unsigned long long)want.mask);
                CHECK(fx::ideal_calls == (want.ideal >= 0) && (want.ideal < 0 || fx::ideal == want.ideal),
                      "%s, process %#llx, RX_VK_RT_HOME=%s: the ideal processor %ld (%d calls), expected %d", c.name,
                      (unsigned long long)proc, en, fx::ideal, fx::ideal_calls, want.ideal);
                CHECK(!(fx::aff_mask & slower_of(c)), "%s, RX_VK_RT_HOME=%s: a slower core in the mask", c.name, en);
                CHECK(!(fx::aff_mask & ~(m | proc)), "%s, RX_VK_RT_HOME=%s: a processor outside the process and the core", c.name, en);
                CHECK(fx::proc_calls == (windows ? 1 : 0) && fx::fastest_calls == (windows ? 1 : 0),
                      "%s: the process's affinity and the fastest cores read as the base read them", c.name);
                const bool guard = kept && md == Mode::Home && was.wide != m;
#ifdef RT_FIXTURE_NO_CLOCK
                CHECK(!mkwvk::rt_home_on, "no clock: no guard");
#else
                CHECK(mkwvk::rt_home_on == guard && fx::wait_sum_calls == (guard ? 1 : 0),
                      "%s, process %#llx, RX_VK_RT_HOME=%s: the guard %s", c.name, (unsigned long long)proc, en,
                      mkwvk::rt_home_on ? "on" : "off");
                if (guard) CHECK(mkwvk::rt_home.home == m && mkwvk::rt_home.wide == was.wide, "%s: the guard's masks", c.name);
#endif
                const std::string lines = base_log(m, want.mask);
                if (!e && !windows)
                    CHECK(fx::log == base_log(m, was.mask), "%s, unset elsewhere: the base's lines exactly, got:\n%s", c.name, fx::log.c_str());
                else if (windows && e && !strcmp(e, "0"))   // (the kill switch: the base's placement and lines, and its one line)
                    CHECK(fx::log == base_log(m, was.mask) + "vk: RX_VK_RT_HOME=0: free to move (the placement before the default was 1)\n",
                          "%s, process %#llx, RX_VK_RT_HOME=0: the base's lines exactly and the switch's, got:\n%s", c.name,
                          (unsigned long long)proc, fx::log.c_str());
                else {
                    CHECK(fx::log.compare(0, lines.size(), lines) == 0, "%s, RX_VK_RT_HOME=%s: the two lines first", c.name, en);
                    if (windows) CHECK(fx::log.find("vk: RX_VK_RT_HOME=") != std::string::npos, "%s, %s: the switch logged", c.name, en);
                    else CHECK(fx::log.find("does nothing elsewhere") != std::string::npos, "%s, %s: elsewhere logged", c.name, en);
                    if (windows && !e)
                        CHECK(fx::log.find("vk: RX_VK_RT_HOME=1 (unset: the default): ") != std::string::npos
                              && fx::log.find("RX_VK_RT_HOME=(null)") == std::string::npos, "%s, unset: the default said as 1:\n%s",
                              c.name, fx::log.c_str());
                    if (windows && home_ok && !inside)
                        CHECK(fx::log.find("not all inside the process's affinity") != std::string::npos, "%s: #1776's case said", c.name);
                    if (windows && e && !strcmp(e, "bogus")) CHECK(fx::log.find("not understood") != std::string::npos, "bogus said");
                }
                // (Windows refuses the mask: 0, and unset elsewhere, say what the base said, and 1 or unset arms nothing)
                fx::reset(), fx::aff_ok = false;
                mkwvk::rt_home_on = false;
                mkwvk::rt_place(m);
                if (!e && !windows)
                    CHECK(fx::log == base_log(m, was.mask, false), "%s, unset elsewhere, refused: the base's line exactly, got:\n%s",
                          c.name, fx::log.c_str());
                CHECK(!mkwvk::rt_home_on && fx::ideal_calls == 0, "%s, %s, refused: no guard, no ideal processor", c.name, en);
#ifdef RT_FIXTURE_WIN32
                CHECK(fx::log.find("placement was refused") != std::string::npos && fx::log.find("is kept to") == std::string::npos,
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
        CHECK(fx::aff_mask == was.mask && !mkwvk::rt_home_on, "an efficiency core reserved, RX_VK_RT_HOME=%s: the mask %#llx, "
              "expected %#llx", e ? e : "(unset)", (unsigned long long)fx::aff_mask, (unsigned long long)was.mask);
#ifndef RT_FIXTURE_WIN32
        if (!e) CHECK(fx::log == base_log(m, was.mask), "an efficiency core reserved, unset elsewhere: the base's lines exactly");
#endif
#if defined(RT_FIXTURE_WIN32) && !defined(RT_FIXTURE_NO_CLOCK)
        if (mode(e, true) != Mode::Free)
            CHECK(fx::log.find("not all of the fastest kind") != std::string::npos, "an efficiency core reserved, RX_VK_RT_HOME=%s: said",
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
    CHECK(mkwvk::rt_home_on && mkwvk::rt_home.guard.held_ns == 12000000, "RX_VK_RT_HOME_MS=12 reaches the guard");
    // (the default: RX_VK_RT_HOME unset is 1, the guard and RX_VK_RT_HOME_MS with it)
    set_env("RX_VK_RT_HOME", nullptr);
    fx::reset(), mkwvk::rt_home = mkwvk::RtHome{}, mkwvk::rt_home_on = false, mkwvk::rt_place(0xc000);
    CHECK(mkwvk::rt_home_on && fx::aff_mask == 0xc000 && fx::ideal == 15 && mkwvk::rt_home.guard.held_ns == 12000000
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
    CHECK(fx::log == base_log(0xc000, 0xffff) + "vk: RX_VK_RT_HOME=0: free to move (the placement before the default was 1)\n",
          "RX_VK_RT_HOME=0, RX_VK_RT_HOME_MS=bogus: the base's lines and 0's alone, got:\n%s", fx::log.c_str());
    CHECK(fx::sets_calls == 0, "RX_VK_RT_HOME=0: the CPU sets not read");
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
    CHECK(!rt_wake_on && !rt_ready_set, "job_wait left its stamp set");
    CHECK(fx::step == fx::steps.size(), "job_wait slept %zu times of %zu", fx::step, fx::steps.size());
    return rt_woke - k0;
}
static void queue_wake() {
    using namespace mkwvk;
    bool took = false;
    // (a job handed over to the idle thread, which starts 35 ms later: a wake delay of 35 ms)
    queue_reset();
    int64_t w = wake_of({[] { fx::now_ns += kMsNs; hand(JOB_SUBMIT); fx::now_ns += 35 * kMsNs; }}, false, &took);
    CHECK(took && w == 35 * kMsNs, "handed over to the waiting thread, started 35 ms later: %lld ns", (long long)w);
    CHECK(rt_woke_max >= 35 * kMsNs, "the longest wake: %lld", (long long)rt_woke_max);
    // (and 0.009 ms later, as in ordinary play)
    w = wake_of({[] { hand(JOB_SUBMIT); fx::now_ns += 9000; }}, false, &took);
    CHECK(took && w == 9000, "started 0.009 ms later: %lld ns", (long long)w);
    // (the stamp once: a second job handed over in the same sleep does not move it)
    w = wake_of({[] { hand(JOB_SUBMIT); fx::now_ns += 4 * kMsNs; hand(JOB_PRESENT); fx::now_ns += 30 * kMsNs; }}, false, &took);
    CHECK(took && w == 34 * kMsNs, "two jobs in one sleep: from the first, %lld ns", (long long)w);
    wake_of({}, false, &took);   // (the present, queued: no sleep)
    CHECK(took && q_jobs.d.empty(), "the present taken");
    q_presents = 0;
    // (a submit 30 ms behind a running job: handed over while the thread ran, taken at once: nothing)
    hand(JOB_SUBMIT);
    fx::now_ns += 30 * kMsNs;
    const int s0 = fx::sleeps;
    w = wake_of({}, false, &took);
    CHECK(took && w == 0 && fx::sleeps == s0, "30 ms behind a running job: no wake delay (%lld ns), no sleep", (long long)w);
    // (the guard off: nothing stamped)
    w = wake_of({[] { hand(JOB_SUBMIT); fx::now_ns += 35 * kMsNs; }}, false, &took, false);
    CHECK(took && w == 0, "the guard off: nothing counted (%lld ns)", (long long)w);
    // (a wait that ends by its deadline with no job: the 2 ms of a held present, a stopped queue's hold_ms)
    w = wake_of({[] { fx::now_ns += 1 * kMsNs; }}, true, &took);
    CHECK(!took && w == 0, "a held present's 2 ms, no job: nothing (%lld ns)", (long long)w);
    blocked_n = 1, blocked_since = fx_steady::now();
    w = wake_of({[] { fx::now_ns += 80 * kMsNs; }}, false, &took);
    CHECK(!took && w == 0, "a stopped queue's wait ended by its deadline, late, with no job: nothing (%lld ns)", (long long)w);
    blocked_n = 0;
    // (a stopped queue's hold and the gate's deadline gone by while it ran: taken at once, nothing)
    queue_reset(), fx::gate = true;
    hand(JOB_SUBMIT);
    blocked_n = 1, blocked_since = fx_steady::now();
    fx::now_ns += 1500 * kMsNs;
    w = wake_of({}, false, &took);
    CHECK(took && w == 0, "a stopped queue's wait and the gate's deadline gone by while it ran: nothing (%lld ns)", (long long)w);
    blocked_n = 0;
    // (the frame gate, RX_VK_FRAME_GATE=1: a submit waits for its present, handed over 8 ms later; it starts 0.01 ms after
    // that: 0.01 ms, not the 8 ms the submit waited at the gate)
    queue_reset(), fx::gate = true;
    w = wake_of({[] { hand(JOB_SUBMIT); }, [] { fx::now_ns += 8 * kMsNs; hand(JOB_PRESENT); fx::now_ns += 10000; }}, false, &took);
    CHECK(took && w == 10000, "a submit 8 ms at the gate, its present then: 0.01 ms (%lld ns)", (long long)w);
    wake_of({}, false, &took);
    queue_reset(), fx::gate = true;
    // (the gate let on by a game's thread that waits for its fence (gate_needs_value) or for the queue (wait_queue_empty),
    // the thread then held 35 ms)
    w = wake_of({[] { hand(JOB_SUBMIT); }, [] { fx::now_ns += 5 * kMsNs; gate_need_value(q_values.load()); fx::now_ns += 35 * kMsNs; }},
                false, &took);
    CHECK(took && w == 35 * kMsNs, "let on by gate_need_value, then held 35 ms: %lld ns", (long long)w);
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
    CHECK(took && w == 35 * kMsNs, "let on by wait_queue_empty, then held 35 ms: %lld ns", (long long)w);
    // (the gate's deadline (1000 ms) while it slept: from the deadline; held 35 ms past it: 35 ms)
    queue_reset(), fx::gate = true;
    hand(JOB_SUBMIT);
    fx::now_ns += 999 * kMsNs;
    w = wake_of({[] { fx::now_ns += 36 * kMsNs; }}, false, &took);
    CHECK(took && w == 35 * kMsNs, "the gate's deadline while asleep, woken 35 ms past it: %lld ns", (long long)w);
    // (the deadline gone by while it ran: taken at once, nothing; not the 500 ms since the deadline)
    queue_reset(), fx::gate = true;
    hand(JOB_SUBMIT);
    fx::now_ns += 1500 * kMsNs;
    w = wake_of({}, false, &took);
    CHECK(took && w == 0, "the gate's deadline gone by while it ran: nothing (%lld ns)", (long long)w);
    // (a held present's 2 ms wait whose end lets the gate's deadline count: from the wait's end, not the deadline before it)
    queue_reset(), fx::gate = true;
    hand(JOB_SUBMIT);
    fx::now_ns += 999 * kMsNs + 500000;
    w = wake_of({[] { fx::now_ns += 1 * kMsNs; }}, true, &took);   // (woken on time, 2 ms after it slept, 1.5 ms past the deadline)
    CHECK(took && w == 0, "a held present's wait ended by time past the gate's deadline: nothing (%lld ns)", (long long)w);
    queue_reset();
    rt_woke_max = 0;
    std::printf("the job wait's wake: ok\n");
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
    CHECK(fx::aff_mask == 0xc000, "not home again within 40 s");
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
    CHECK(mkwvk::rt_home_on && fx::aff_mask == 0xc000 && fx::ideal == 15, "kept home, ideal 15");
    frame(45, 8, 2, 45, 35);   // (held in the first second: the TSC's rate is not known yet, nothing judged)
    CHECK(fx::aff_calls == 1 && fx::idle_calls == 0, "nothing judged or read before the TSC's rate");
    frames_for(1.2);
    CHECK(mkwvk::rt_home.ns_per_tsc > 0.333 && mkwvk::rt_home.ns_per_tsc < 0.334, "the TSC's rate: %f", mkwvk::rt_home.ns_per_tsc);
    fx::reset();
    frames_for(30);
    const int reads = fx::idle_calls;
    CHECK(reads > 1000 && reads < 1400, "the idle counts read about every 20 ms, not every present: %d in 30 s", reads);
    CHECK(fx::cpuset_calls == 0, "the parked processors read only when it lost the time: %d reads", fx::cpuset_calls);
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
    CHECK(fx::aff_calls == 0, "%d affinity calls over 30 s of normal frames, a load's block, long windows, a wait, a busy core, the "
          "recorder's wait, a taken core in its wait, a processor parked late", fx::aff_calls);
    CHECK(fx::cpuset_calls >= 2, "the parked processors read when it lost the time");
    frame(45, 8, 2, 45, 35);      // (held 35 ms: both its core's processors taken by others)
    CHECK(fx::aff_calls == 1 && fx::aff_mask == 0xffff, "held 35 ms: one call, to the wide mask (%d calls)", fx::aff_calls);
    CHECK(fx::log.find("held off its core (hold 1)") != std::string::npos, "the hold logged: %s", fx::log.c_str());
    frames_for(1.9);
    CHECK(fx::aff_calls == 1, "wide for 2 s: no call");
    frames_for(0.2);
    CHECK(fx::aff_calls == 2 && fx::aff_mask == 0xc000, "home after 2 s: one call");
    frames_for(20);
    CHECK(fx::aff_calls == 2, "home: no call");
    fx::parked = 0x4000;
    for (int i = 0; i < 4; i++) frame(11.5, 9.0, 2.2, 0, 1.5);   // (14 parked: idle through the window)
    frame(45, 8, 2, 0, 35);       // (held 35 ms on processor 15, 14 parked)
    fx::parked = 0;
    CHECK(fx::aff_calls == 3 && fx::log.find("free to move to 0xffff for 4 s") != std::string::npos, "the 2nd hold, 14 parked: 4 s");
    frames_for(3.9);
    CHECK(fx::aff_calls == 3, "wide for 4 s");
    frames_for(0.2);
    CHECK(fx::aff_calls == 4 && fx::aff_mask == 0xc000, "home after 4 s");
    CHECK(fx::log.find("vk: RX_VK_RT_HOME (600 presents): home ") != std::string::npos, "the 600 presents' line");
    CHECK(fx::log.find("taken by others -") == std::string::npos, "a negative 'taken by others' in the log (round 3):\n%s",
          fx::log.c_str());
    // (and shown as 0, not as the bound's size: a long present in a blocked window says 0.0 ms)
    CHECK(fx::log.find("its core taken by others 0.0 ms at least") != std::string::npos,
          "a blocked long present's 'taken by others' not shown as 0.0 ms (round 3):\n%s", fx::log.c_str());
    // (a count that goes backwards: free to move for the run, said)
    frames_for(1);
    fx::reset();
    fx::idle_ns[15] -= 1000000000;
    frames_for(0.1);
    CHECK(!mkwvk::rt_home_on && fx::aff_calls == 1 && fx::aff_mask == 0xffff && fx::log.find("went backwards") != std::string::npos,
          "a count went backwards: free to move, as unset");
    fx::reset();
    for (int i = 0; i < 10; i++) frame(45, 8, 2, 45, 35);
    CHECK(fx::cycle_calls == 0 && fx::idle_calls == 0 && fx::aff_calls == 0, "off: nothing read, nothing set");
    // (idle counts that cannot be read)
    arm();
    frames_for(1.2);
    fx::reset(), fx::idle_ok = false, fx::g_proc = 0;   // (and the process's affinity unreadable: threads in several groups)
    frames_for(0.1);
    fx::g_proc = 0xffff;
    CHECK(!mkwvk::rt_home_on && fx::aff_mask == 0xffff && fx::log.find("could not be read") != std::string::npos,
          "the idle counts not read, the process's affinity unreadable: free to move to the wide mask, as unset");
    CHECK(mkwvk::rt_rescue.load() == 0, "the guard gave up and freed it: the rescue off (state %d)", mkwvk::rt_rescue.load());
    // (an affinity call refused, the process's affinity narrowed since the start: the guard gives up, said)
    arm();
    frames_for(1.2);
    frames_for(1);
    fx::reset(), fx::aff_ok = false;
    frame(45, 8, 2, 45, 35);
    CHECK(!mkwvk::rt_home_on && fx::log.find("failed") != std::string::npos && fx::log.find("could not be let free") != std::string::npos,
          "a refused affinity call: the guard gives up, said:\n%s", fx::log.c_str());
    CHECK(mkwvk::rt_rescue.load() == 1, "the guard gave up but could not free it: the rescue still armed (state %d)",
          mkwvk::rt_rescue.load());
    fx::reset();
    for (int i = 0; i < 10; i++) frame(45, 8, 2, 45, 35);
    CHECK(fx::idle_calls == 0, "after it gave up: nothing read");
    // (round 4, sol: its own widening was refused too, so it is tried again once a second at a present until it is made)
    CHECK(fx::aff_calls == 0, "the widening tried again before a second (%d calls)", fx::aff_calls);
    frames_for(0.6);
    CHECK(fx::aff_calls == 1 && fx::aff_mask == 0xffff && fx::log.find("after all") != std::string::npos,
          "a refused widening tried again a second later and made (%d calls, %#llx):\n%s", fx::aff_calls,
          (unsigned long long)fx::aff_mask, fx::log.c_str());
    frames_for(2);
    CHECK(fx::aff_calls == 1, "made: not tried again (%d calls)", fx::aff_calls);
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
    CHECK(fx::idle_calls == before + 1, "after a window that lost the time: a sample at every present");
    frame(25, 8, 2, 25, 15);       // (held 15 ms, both processors taken)
    CHECK(fx::aff_calls == 1 && fx::aff_mask == 0xffff, "a 15 ms hold after a normal frame: caught (%d calls)", fx::aff_calls);
    frames_for(2.1);
    CHECK(fx::aff_calls == 2 && fx::aff_mask == 0xc000, "home after 2 s");
    const int at_home = fx::idle_calls;
    frames_for(0.5);
    CHECK(fx::idle_calls - at_home >= 40, "back home: a sample at every present (%d in 0.5 s)", fx::idle_calls - at_home);
    frames_for(12);
    const int later = fx::idle_calls;
    frames_for(1);
    CHECK(fx::idle_calls - later <= 52, "10 s later: every 20 ms again (%d in 1 s)", fx::idle_calls - later);
    // (the process's affinity narrowed to 0xfffe: the widening refused, then free to move within what is left)
    arm();
    frames_for(1.2);
    frames_for(1);
    fx::reset(), fx::aff_allow = 0xfffe, fx::g_proc = 0xfffe;
    frame(45, 8, 2, 45, 35);
    CHECK(!mkwvk::rt_home_on && fx::aff_mask == 0xfffe && fx::log.find("free to move to 0xfffe") != std::string::npos,
          "the process's affinity narrowed: free to move within it (%#llx):\n%s", (unsigned long long)fx::aff_mask, fx::log.c_str());
    // (wide 0xc003, then the process's affinity 0xf000: none of the wide mask beside the core is left, so where it may run)
    set_env("RX_VK_RT_HOME", "1");
    fx::g_proc = 0xc003, fx::g_fastest = 0xffff;
    fx::reset();
    mkwvk::rt_home = mkwvk::RtHome{};
    mkwvk::rt_home_on = false;
    mkwvk::rt_place(0xc000);
    set_env("RX_VK_RT_HOME", nullptr);
    CHECK(mkwvk::rt_home_on && mkwvk::rt_home.wide == 0xc003, "armed with wide 0xc003");
    frames_for(1.2);
    frames_for(1);
    fx::reset(), fx::aff_allow = 0xf000, fx::g_proc = 0xf000;
    frame(45, 8, 2, 45, 35);
    CHECK(!mkwvk::rt_home_on && fx::aff_mask == 0xf000, "the wide mask's other core gone: free to move to the process's 0xf000, "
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
    CHECK(fx::aff_calls == 1 && fx::aff_mask == 0xffff, "a 33 ms wake in a long window with waits, its core taken: a hold (%d calls)",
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
    CHECK(fx::aff_calls == 0, "a 3.9 ms wake (under RX_VK_RT_HOME_MS), each processor busy in turn: no hold (%d calls)", fx::aff_calls);
    fine();
    frame_job(45, 8, 37, 35, 40, 0);      // (a 35 ms wake; 14 taken 40 ms, 15 running only the thread itself)
    CHECK(fx::aff_calls == 0, "a 35 ms wake with one processor of its core taken, the other free: no hold (%d calls)", fx::aff_calls);
    fine();
    frame_job(40, 5, 30, 5, 20, 20);      // (a 5 ms wake; both processors taken 20 ms, inside its 25 ms of waiting for work)
    CHECK(fx::aff_calls == 0, "a 5 ms wake, its core taken only while it waited for work: no hold (%d calls)", fx::aff_calls);
    fine();
    frame_job(400, 20, 5, 5, 260, 260);   // (400 ms: 375 ms blocked, a 5 ms wake; each processor busy 260 ms, together 120)
    CHECK(fx::aff_calls == 0, "a 400 ms window with a 5 ms wake, each processor busy but together only 120 ms: no hold (%d calls)",
          fx::aff_calls);
    fine();
    frame_job(400, 20, 230, 225, 260, 260);   // (400 ms: a 225 ms wake, each processor busy 260 ms with others)
    CHECK(fx::aff_calls == 1 && fx::aff_mask == 0xffff, "a 400 ms window with a 225 ms wake, each processor taken: a hold (%d calls)",
          fx::aff_calls);
    fine();
    frame_job(62.1, 11.4, 21.5, 5, 35, 35);   // (as 11-22's step 3, but a 5 ms wake: the threshold is RX_VK_RT_HOME_MS, no more)
    CHECK(fx::aff_calls == 1 && fx::aff_mask == 0xffff, "a 5 ms wake in a long window with waits, its core taken: a hold (%d calls)",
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
    CHECK(fx::aff_calls == 0 && mkwvk::rt_home.guard.blocked >= 1, "a late wake with its core idle: blocked, not held (%d calls)",
          fx::aff_calls);
    CHECK(fx::log.find("woke 35.0 ms late in them") != std::string::npos && fx::log.find("at least: blocked, not held") != std::string::npos,
          "the long present's line: %s", fx::log.c_str());
    for (int i = 0; i < 20; i++) frame_job(11.5, 9.0, 2.2, 0.009, 1.5, 0);
    frame_job(45, 8, 37, 35, 45, 35);
    CHECK(fx::aff_calls == 1 && fx::aff_mask == 0xffff && mkwvk::rt_home.guard.holds == 1,
          "held 35 ms in its job wait, its core taken: a hold (%d calls, %llu holds)", fx::aff_calls,
          (unsigned long long)mkwvk::rt_home.guard.holds);
    CHECK(fx::log.find("at least: held, free to move") != std::string::npos, "the held present's line");
    // (v3: going home takes the readings: the first 45 ms frame after the return home with a 35 ms hold in it is a hold at
    // once, not only the second; the count 1 -> 2 at the first of them)
    until_home();
    CHECK(mkwvk::rt_home.guard.holds == 1, "home after the stay");
    frame(45, 8, 2, 45, 35);
    CHECK(mkwvk::rt_home.guard.holds == 2 && fx::aff_mask == 0xffff, "the first 45 ms frame with a 35 ms hold after going home: "
          "a hold (%llu holds)", (unsigned long long)mkwvk::rt_home.guard.holds);
    frame(45, 8, 2, 45, 35);
    CHECK(mkwvk::rt_home.guard.holds == 2, "the second, wide: not counted");
    frames_for(8);
    CHECK(fx::log.find("the longest wake from a job wait 35.00 ms") != std::string::npos, "the 600 presents' line: the longest wake");
    // (holds at once after each return home: stays 4 (above), 8, 16 s; home after the 16 s stay, more than kFineNs after the
    // hold, a sample at every present again)
    for (int stay : {8, 16}) {
        until_home();
        frame(45, 8, 2, 45, 35);
        CHECK(fx::aff_mask == 0xffff && mkwvk::rt_home.guard.hold_stay == stay * 1000000000ll, "a hold: %d s (%lld)", stay,
              (long long)mkwvk::rt_home.guard.hold_stay);
    }
    until_home();
    const int home16 = fx::idle_calls;
    for (int i = 0; i < 10; i++) frame(11.5, 9.0, 2.2, 1.5, 0);
    CHECK(fx::idle_calls - home16 == 10, "home after a 16 s stay: a sample at every present (%d in 10)", fx::idle_calls - home16);
    // (a hold, then the move home meets a 35 ms hold itself: the first window at home has it)
    frame(45, 8, 2, 45, 35);
    CHECK(fx::aff_mask == 0xffff, "a hold");
    const uint64_t before_move = mkwvk::rt_home.guard.holds;
    fx::move_hold_ns = 35 * kMsNs, fx::move_to = 0xc000;
    until_home();
    CHECK(!fx::move_hold_ns, "the move home met the hold");
    frame(11.5, 9.0, 2.2, 1.5, 0);
    CHECK(mkwvk::rt_home.guard.holds == before_move + 1 && fx::aff_mask == 0xffff,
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
        CHECK(fx::aff_calls == calls + 1 && fx::aff_mask == 0xffff && mkwvk::rt_home.guard.hold_stay == stay * 1000000000ll,
              "held 300 ms at home: one call, wide for %d s (%d calls, %lld)", stay, fx::aff_calls - calls,
              (long long)mkwvk::rt_home.guard.hold_stay);
        frame(311.5, 9.0, 2.2, 311.5, 300);   // (held again while wide: nothing)
        CHECK(fx::aff_calls == calls + 1, "held again while wide: no call");
        until_home();
    }
    CHECK(mkwvk::rt_home.guard.holds == 4 && mkwvk::rt_home.guard.long_holds == 4, "four holds in long windows (%llu, %llu)",
          (unsigned long long)mkwvk::rt_home.guard.holds, (unsigned long long)mkwvk::rt_home.guard.long_holds);
    CHECK(fx::log.find("its core taken by others 297.8 ms at least (over 250 ms: each 155.") != std::string::npos &&
          fx::log.find(" ms): held, free to move") != std::string::npos, "the long held present's line:\n%s", fx::log.c_str());
    CHECK(fx::log.find("held off its core (hold 4): in 311.5 ms it lost 300.3 ms") != std::string::npos, "the 4th hold's line:\n%s",
          fx::log.c_str());
    std::printf("guard wired: ok\n");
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
    CHECK(rt_home_on && rt_rescue.load() == 1 && rt_rescue_thread == (HANDLE)5 && fx::open_calls == 1 && at_pin == 1,
          "the default arms the rescue before its pin (state %d, at the pin %d)", rt_rescue.load(), at_pin);
    CHECK(q_space.notes > sn && q_idle.notes > in, "the arming wakes the game threads' waits (a plain one then times itself)");
    // (held off through the wait, from the start on (no TSC rate needed): it runs none of 1 s)
    fx::reset();
    const uint64_t r0 = rt_rescues.load();
    // (each window of 300 ms it stays held: widened again, as it must be when its own move home crossed the first widening
    // (sol's fourth review))
    int at = starve(0, 10);
    CHECK(at == 5 && fx::aff_calls == 2 && fx::aff_mask == 0xffff && (rt_rescues.load() >> 32) == (r0 >> 32) + 2
          && (rt_rescues.load() & 0xffffffffull) == 300 && fx::game_timed == 10 && fx::game_plain == 0 && starve_n == 10,
          "held off while the game waits: widened at its 4th look (seen at the 5th step), and again at its 7th (at %d, %d calls, "
          "%llu rescues, %llu ms, %d timed waits)", at, fx::aff_calls, (unsigned long long)((rt_rescues.load() >> 32) - (r0 >> 32)),
          (unsigned long long)(rt_rescues.load() & 0xffffffffull), fx::game_timed);
    frame(11.5, 9.0, 2.2, 1.5, 0);
    CHECK(rt_home.guard.wide && rt_home.guard.holds == 1 && rt_home.guard.rescues == 1 && rt_home.guard.hold_stay == 2000000000ll
          && fx::aff_calls == 3 && fx::aff_handle == (HANDLE)1 && fx::aff_mask == 0xffff
          && fx::log.find("could not present (hold 1, rescue 1): a game's thread waited for it 300 ms") != std::string::npos,
          "the rescue counted at the next present as a hold of 2 s, and the widening made its own (%d calls):\n%s", fx::aff_calls,
          fx::log.c_str());
    const int wide_calls = fx::aff_calls;
    const uint64_t wide_n = rt_rescues.load();
    starve(0, 10);
    frame(11.5, 9.0, 2.2, 1.5, 0);
    CHECK(rt_home.guard.holds == 1 && rt_home.guard.wide && fx::aff_calls == wide_calls && rt_rescues.load() == wide_n,
          "wide: a block is no hold, no rescue (%llu holds, %d calls; sol's fifth review)", (unsigned long long)rt_home.guard.holds,
          fx::aff_calls - wide_calls);
    // (a rescue before every present while wide (a driver that blocks each present): the stay still ends)
    for (int i = 0; i < 300 && fx::aff_mask != 0xc000; i++) rt_rescues += 1ull << 32, frame(11.5, 9.0, 2.2, 1.5, 0);
    CHECK(fx::aff_mask == 0xc000, "rescues at every present while wide: home after the stay all the same (%#llx)",
          (unsigned long long)fx::aff_mask);
    until_home();
    CHECK(rt_rescue.load() == 1, "home again: still armed (state %d)", rt_rescue.load());
    // (through wait_queue_empty: the same; the stay doubled to 4 s)
    fx::reset();
    CHECK(starve(0, 10, true) == 5 && starve_n == 10, "wait_queue_empty's wait: rescued (%d steps)", starve_n);
    frame(11.5, 9.0, 2.2, 1.5, 0);
    CHECK(rt_home.guard.holds == 2 && rt_home.guard.hold_stay == 4000000000ll, "the second rescue: a 4 s stay");
    until_home();
    // (it ran: all of the wait, a third of it; a wait under 250 ms; a widening refused)
    fx::reset();
    const uint64_t r1 = rt_rescues.load();
    CHECK(starve(1.0, 10) == 0 && starve(0.34, 10) == 0 && starve(0, 2) == 0 && fx::aff_calls == 0 && rt_rescues.load() == r1,
          "a thread that ran, a short wait: no rescue (%d calls)", fx::aff_calls);
    fx::aff_ok = false;
    starve(0, 10);
    CHECK(rt_rescues.load() == r1, "a refused rescue: not counted");
    fx::aff_ok = true;
    // (a fifth of the time on the CPU: a rescue, the stay doubled to 8 s)
    fx::reset();
    CHECK(starve(0.2, 10) == 5, "it ran a fifth: rescued");
    frame(11.5, 9.0, 2.2, 1.5, 0);
    CHECK(rt_home.guard.holds == 3 && rt_home.guard.rescues == 3 && rt_home.guard.hold_stay == 8000000000ll,
          "the third rescue: an 8 s stay (%lld ns, %llu holds)", (long long)rt_home.guard.hold_stay,
          (unsigned long long)rt_home.guard.holds);
    // (a rescue whose widening the guard's own move home then undid: the render thread widens itself at its next present)
    bool fired = false;
    fx::on_aff = [&](HANDLE t, uint64_t m) { if (!fired && t == (HANDLE)1 && m == 0xc000) rt_rescues += 1ull << 32, fired = true; };
    const int64_t give = fx::now_ns + 40'000'000'000ll;
    while (!fired && fx::now_ns < give) frame(11.5, 9.0, 2.2, 1.5, 0);
    fx::on_aff = nullptr;
    CHECK(fired && fx::aff_mask == 0xc000, "the move home after a rescue (%#llx)", (unsigned long long)fx::aff_mask);
    frame(11.5, 9.0, 2.2, 1.5, 0);
    CHECK(fx::aff_mask == 0xffff && rt_home.guard.wide && rt_home.guard.rescues == 4,
          "a rescue crossed by the move home: wide again at the next present, counted (%#llx)", (unsigned long long)fx::aff_mask);
    until_home();
    // (the process's affinity narrowed since the start: the rescue within it; a waiting thread of another processor group:
    // the free placement's mask as it was)
    fx::reset(), fx::g_proc = 0xfffe, fx::aff_allow = 0xfffe;
    CHECK(starve(0, 10) == 5 && fx::aff_mask == 0xfffe, "the process narrowed to 0xfffe: rescued within it (%#llx)",
          (unsigned long long)fx::aff_mask);
    fx::g_proc = 0xffff, fx::aff_allow = ~0ull;
    frame(11.5, 9.0, 2.2, 1.5, 0);
    until_home();
    fx::reset(), rt_home.group = 1, fx::g_proc = 0x3;
    starve(0, 10);
    CHECK(fx::aff_mask == 0xffff, "a waiting thread in another group: the free placement as it was (%#llx)",
          (unsigned long long)fx::aff_mask);
    rt_home.group = 0, fx::g_proc = 0xffff;
    frame(11.5, 9.0, 2.2, 1.5, 0);
    until_home();
    // (a window of 300.5 ms: 301 ms in the count, rounded up)
    starve(0, 5, false, 0, 0, 500000);
    CHECK((rt_rescues.load() & 0xffffffffull) == 301, "a 300.5 ms window: 301 ms (%llu)", (unsigned long long)(rt_rescues.load() & 0xffffffffull));
    frame(11.5, 9.0, 2.2, 1.5, 0);
    until_home();
    // (the guard gives up in a timed wait: the plain wait from then on, until done; armed during a plain wait: timed then)
    fx::reset();
    starve(0, 10, false, 4);   // (off at the step its 4th look would rescue at)
    CHECK(fx::game_timed == 4 && fx::game_plain == 1 && fx::aff_calls == 0 && starve_n == 10, "the guard off in a timed wait: the "
          "plain wait then, until done (%d timed, %d plain, %d steps)", fx::game_timed, fx::game_plain, starve_n);
    fx::reset(), rt_rescue = 0;
    starve(0, 10, false, 0, 2);
    CHECK(fx::game_plain == 1 && fx::game_timed == 8 && starve_n == 10, "armed during the plain wait: timed from then, until done "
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
    CHECK(at_widen == 1 && !rt_at_home.load() && rt_home.guard.wide, "the guard's widening: home still said at its move (%d), "
          "not after it", at_widen);
    until_home();
    CHECK(rt_at_home.load(), "home again: said");
    // (skip_tail_wait's wait for its job, with a deadline: held off, rescued as the others; the deadline gone by first: out of
    // time, after 250 ms of steps; done at the deadline, or in the one wait it makes with its deadline gone by already: done
    // (sol's review); not armed: one wait, which the arming ends)
    rearm(), fx::reset();
    CHECK(starve(0, 10, false, 0, 0, 0, 2000) == 5 && starve_n == 10 && starve_ok && fx::game_timed == 10 && starve_ns == 1000 * kMsNs,
          "the deadline wait held off: rescued at its 4th look, then done (%d steps, %d timed, %lld ns)", starve_n, fx::game_timed,
          (long long)starve_ns);
    rearm(), fx::reset();
    CHECK(starve(0, 10, false, 0, 0, 0, 250) == 0 && starve_n == 3 && !starve_ok && starve_ns == 250 * kMsNs,
          "the deadline at 250 ms: out of time then, no rescue (%d steps, %lld ns)", starve_n, (long long)starve_ns);
    rearm(), fx::reset();
    CHECK(starve(0, 3, false, 0, 0, 0, 300) == 0 && starve_n == 3 && starve_ok && starve_ns == 300 * kMsNs,
          "done at its deadline, 300 ms: done (%d steps, %lld ns)", starve_n, (long long)starve_ns);
    rearm(), fx::reset();
    const uint64_t r_end = rt_rescues.load() >> 32;
    CHECK(starve(0, 10, false, 0, 0, 0, 400) == 0 && starve_n == 4 && !starve_ok && starve_ns == 400 * kMsNs
          && (rt_rescues.load() >> 32) == r_end + 1,
          "held off up to its deadline at 400 ms: rescued at its 4th look, the last (%d steps, %llu rescues)", starve_n,
          (unsigned long long)((rt_rescues.load() >> 32) - r_end));
    for (const int armed : {1, 0}) {
        rearm(), fx::reset(), rt_rescue = armed;
        CHECK(starve(0, 1, false, 0, 0, 0, -1) == 0 && starve_n == 1 && starve_ok && starve_ns == 0,
              "its deadline gone by already (armed %d): one wait, done in it (%d steps, %lld ns)", armed, starve_n, (long long)starve_ns);
        rearm(), fx::reset(), rt_rescue = armed, fx::expired_holds = true;   // (libc++: that wait returns at once, q_mu kept)
        CHECK(starve(0, 1, false, 0, 0, 0, -1) == 0 && starve_n == 0 && !starve_ok && starve_ns == 0 && fx::game_timed == 1,
              "its deadline gone by already, libc++'s wait (armed %d): one call, out of time at once (%d steps, %d timed)", armed,
              starve_n, fx::game_timed);
    }
    // (a step woken late, past its deadline: out of time then, as the one wait is; not another wait in which the job is done:
    // sol's third review. The 2nd step, to 200 ms of a 250 ms deadline, wakes at 360 ms; the job is done in a 3rd. Its look
    // still runs, and the render thread held off since the first, at 100 ms, is rescued there: sol's fifth)
    rearm(), fx::reset();
    const uint64_t r_late = rt_rescues.load() >> 32;
    CHECK(starve(0, 3, false, 0, 0, 160 * kMsNs, 250) == 0 && starve_n == 2 && !starve_ok && starve_ns == 360 * kMsNs
          && (rt_rescues.load() >> 32) == r_late + 1,
          "a step woken past its deadline (360 of 250 ms): rescued at its look, out of time then (%d steps, %lld ns, %llu rescues)",
          starve_n, (long long)starve_ns, (unsigned long long)((rt_rescues.load() >> 32) - r_late));
    // (armed as the unarmed wait reaches its deadline, 250 ms: out of time then, as the one wait; not a step after it in which
    // the job is done (sol's fourth review))
    rearm(), fx::reset(), rt_rescue = 0;
    CHECK(starve(0, 4, false, 0, 3, 0, 250) == 0 && starve_n == 3 && !starve_ok && fx::game_timed == 1 && starve_ns == 250 * kMsNs,
          "armed at its deadline: out of time then (%d steps, %d timed, %lld ns)", starve_n, fx::game_timed, (long long)starve_ns);
    rearm(), fx::reset(), rt_rescue = 0;
    starve(0, 10, false, 0, 3, 0, 2000);
    CHECK(fx::game_timed == 1 + 7 && starve_n == 10 && starve_ok, "the deadline wait armed meanwhile: steps from then, until done "
          "(%d timed, %d steps)", fx::game_timed, starve_n);
    // (the guard off, 0: the plain wait, nothing armed)
    set_env("RX_VK_RT_HOME", "0");
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0;
    rt_place(0xc000);
    CHECK(starve(0, 10) == 0 && fx::game_plain == 1 && fx::game_timed == 0 && rt_rescue.load() == 0 && fx::open_calls == 0
          && starve_n == 10, "RX_VK_RT_HOME=0: the plain wait (%d plain, %d timed)", fx::game_plain, fx::game_timed);
    // (no handle on the render thread: the guard without the rescue, said; its own moves leave it off)
    set_env("RX_VK_RT_HOME", nullptr);
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0, fx::open_ok = false;
    rt_place(0xc000);
    CHECK(rt_home_on && rt_rescue.load() == 0 && fx::log.find("no handle on the render thread") != std::string::npos,
          "no handle: no rescue, said:\n%s", fx::log.c_str());
    frames_for(1.2);
    frame(45, 8, 2, 45, 35);   // (held: the guard's own move, then home again)
    CHECK(rt_home.guard.wide && rt_rescue.load() == 0, "no handle: the guard's widening leaves the rescue off (state %d)", rt_rescue.load());
    until_home();
    CHECK(rt_rescue.load() == 0, "no handle: going home leaves the rescue off (state %d)", rt_rescue.load());
    // (rt_home_off could not free it: the rescue still armed, and a rescue then ends the retries)
    rearm();
    fx::reset(), fx::aff_ok = false;
    frame(45, 8, 2, 45, 35);
    CHECK(!rt_home_on && rt_rescue.load() == 1, "not freed: armed (state %d)", rt_rescue.load());
    fx::aff_ok = true;
    CHECK(starve(0, 10) == 5, "not freed and held: rescued");
    frame(11.5, 9.0, 2.2, 1.5, 0);
    CHECK(rt_rescue.load() == 0 && !rt_home.freeing && fx::log.find("a waiting game thread freed it") != std::string::npos,
          "the rescue ended the retries (state %d):\n%s", rt_rescue.load(), fx::log.c_str());
    // (the process's default CPU sets: 0-5 leave the reserved core out, so the default does as 0; all of them keep it)
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0;
    for (ULONG i = 0; i < 6; i++) fx::proc_sets.push_back(256 + i);
    rt_place(0xc000);
    CHECK(!rt_home_on && rt_rescue.load() == 0 && fx::aff_mask == 0xffff && fx::ideal == 15 && fx::sets_calls == 1
          && fx::log.find("is not all in the process's CPU sets 0x3f: free to move, as 0") != std::string::npos,
          "CPU sets without the reserved core: as 0 (%#llx):\n%s", (unsigned long long)fx::aff_mask, fx::log.c_str());
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0;
    for (ULONG i = 0; i < 16; i++) fx::proc_sets.push_back(256 + i);
    rt_place(0xc000);
    CHECK(rt_home_on && fx::aff_mask == 0xc000, "CPU sets with the reserved core: kept home (%#llx)", (unsigned long long)fx::aff_mask);
    // (more than 1024 ids: as many as it says)
    fx::reset(), rt_home = RtHome{}, rt_home_on = false, rt_rescue = 0;
    for (ULONG i = 0; i < 6; i++) fx::proc_sets.push_back(256 + i);
    for (ULONG i = 0; i < 1100; i++) fx::proc_sets.push_back(5000 + i);
    rt_place(0xc000);
    CHECK(!rt_home_on && fx::aff_mask == 0xffff && fx::sets_calls == 2, "1106 CPU set ids without the reserved core: as 0 (%#llx, "
          "%d calls)", (unsigned long long)fx::aff_mask, fx::sets_calls);
    rt_rescue = 0;
    std::printf("the rescue: ok\n");
}
#endif

int main() {
    guard_rule();
    placement();
    queue_wake();
#if defined(RT_FIXTURE_WIN32) && !defined(RT_FIXTURE_NO_CLOCK)
    guard_wired();
    rescue();
#endif
    if (fx::failures) return 1;
    std::printf("rt_pin: ok\n");
    return 0;
}
'''

ANCHOR_FACT2 = "if (others < at_least) {"
ANCHOR_HOME = "if (!wide || now - until < 0) return Act::None;"
ANCHOR_STAY = "stay = stay * 2 < kStayMaxNs ? stay * 2 : kStayMaxNs;"
ANCHOR_QUIET = "if (now - home_since >= kQuietNs) stay = kStayNs;"
ANCHOR_NEED = "const int64_t at_least = need(gone);"
ANCHOR_NEED_RULE = "return gone > kWindowNs && gone / 2 > held_ns ? gone / 2 : held_ns;"
ANCHOR_FACT1 = "if (lost < at_least) return Act::None;"
ANCHOR_UNSET = "constexpr Mode unset_mode(bool windows) { return windows ? Mode::Home : Mode::Free; }"
ANCHOR_OFF = 'if (a == b || is(a, b, "0") || is(a, b, "off") || is(a, b, "false") || is(a, b, "no")) return Mode::Free;'
ANCHOR_UNKNOWN = "if (known) *known = false;\n    return Mode::Free;"
ANCHOR_PLACE_MODE = "rt_pin::Mode mode = rt_pin::mode(env, windows, &known);"
ANCHOR_SAY = 'const char* v = env ? env : "1 (unset: the default)";'
ANCHOR_RESCUE = "if (to && SetThreadAffinityMask(rt_rescue_thread, (DWORD_PTR)to)) {"
ANCHOR_INSIDE = "if (!proc || (reserved & ~proc)) return {wide, wide_ideal, wide, kOutsideProcess};"
ANCHOR_FASTEST = "if (reserved & ~fastest) return {wide, wide_ideal, wide, kNotFastest};"
ANCHOR_ACT = "if (act != rt_pin::Guard::Act::None) {"
ANCHOR_OTHERS = "(int64_t)((busy - dc - (double)(__builtin_popcountll(use) - 1) * dt) * h.ns_per_tsc) - waited;"
ANCHOR_SUM = " - (double)(__builtin_popcountll(use) - 1) * dt"
ANCHOR_OTHERS_WAIT = " * h.ns_per_tsc) - waited;"
ANCHOR_IDLE_PARKED = "parked &= ~(1ull << i);   // (1 ms short: not idle)"
ANCHOR_OFF_TO = "uint64_t to = rt_home.wide & (uint64_t)proc;"
ANCHOR_OFF_HOME = "if (!(to & ~rt_home.home)) to = (uint64_t)proc;"
ANCHOR_OFF_ZERO = "if (!to) to = rt_home.wide;"
ANCHOR_FINE = " || now - h.fine_until < 0) {"
ANCHOR_PARKED = "if (parked != h.home) use &= ~parked;"
ANCHOR_LOST = "lost = gone - cpu - waited;"
ANCHOR_WOKE = "waited = (fps_rt_waited() - h.w0) - woke;"
ANCHOR_HOME_READ = "if (act == rt_pin::Guard::Act::Home) rt_home_keep(h, now, c, idle, tsc);"
# (the queue's cut, after its clock is the fixture's)
Q_START = "/// (longshot, RX_VK_RT_HOME=1) The render thread's wake from its job wait"
Q_END = "// (the render thread's log, every 600 presents"
QA_HANDED = "if (have && rt_ready_set) {"
QA_SINCE = "fx_steady::now() - rt_ready_at"
QA_ENQUEUE = "    q_cv.notify_one();\n    rt_ready_note();"
QA_NEED = "            q_cv.notify_all();\n            rt_ready_note();"
QA_EMPTY = "        q_cv.notify_all();\n        rt_ready_note();"
QA_BLOCKED_FLOOR = "rt_wake_floor = std::max(blocked_since + std::chrono::milliseconds(hold_ms()), fx_steady::now());"
QA_OPEN = "if (rt_wake_on && !rt_ready_set && gate_open()) rt_ready_at"
QA_FLOOR = "rt_ready_at = std::max(rt_wake_floor, q_jobs.front().queued + gate_ms()), rt_ready_set = true;"
QA_CLEAR_IN = "rt_wake_on = guard, rt_ready_set = false;"
QA_CLEAR_OUT = "        rt_wake_on = false, rt_ready_set = false;\n    }\n    return have;"
ANCHOR_FAILED = "return rt_home_off(why);"
ANCHOR_BH = "    rt_home_frame();\n}"
BH_START = "void rt_home_frame();   // (longshot, RX_VK_RT_HOME=1's guard"


WAIT_FIXTURE = r'''
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <thread>
namespace mkwvk {
namespace fps_stats {
enum RenderPart { kRtWork, kRtGpu, kRtIdle, kRtParts };
}
namespace fs = fps_stats;
static int64_t now_ns = 1000;
static bool breakdown = false;
static int clock_reads = 0;
static int64_t fps_clock() { clock_reads++; return now_ns; }
static bool fps_breakdown_on() { return breakdown; }
@DECL@;
std::atomic<int64_t> rt_wait[fs::kRtParts];
std::atomic<bool> rt_running{false};
@TLS@
@FUNCS@
}   // namespace mkwvk
using namespace mkwvk;
static int failures;
#define CHECK(ok, what) do { if (!(ok)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, what); failures++; } } while (0)
static void wait_ms(int kind, int ms) {
    FpsRtWait w(kind);
    now_ns += ms * 1000000ll;
}
int main() {
    wait_ms(fs::kRtIdle, 5);
    CHECK(fps_rt_waited() == 0, "before the render thread: nothing summed");
    fps_render_thread();
    wait_ms(fs::kRtIdle, 5);
    CHECK(fps_rt_waited() == 0, "the render thread, the sum not asked for: nothing summed");
    breakdown = true;
    const int reads = clock_reads;
    wait_ms(-1, 1);   // (the guard's own kind, the Breakdown on, the guard's sum off: nothing timed)
    CHECK(clock_reads == reads && rt_wait[fs::kRtWork].load() == 0, "kind -1 with the guard's sum off: no clock read");
    breakdown = false;
    fps_rt_wait_sum();
    wait_ms(fs::kRtIdle, 5);
    CHECK(fps_rt_waited() == 5000000 && rt_wait[fs::kRtIdle].load() == 0, "asked, the Breakdown off: 5 ms summed, the lane untouched");
    breakdown = true;
    wait_ms(fs::kRtGpu, 3);
    CHECK(fps_rt_waited() == 8000000 && rt_wait[fs::kRtGpu].load() == 3000000, "the Breakdown on: summed and the lane's too");
    CHECK(fps_rt_waited(fs::kRtIdle) == 5000000 && fps_rt_waited(fs::kRtGpu) == 3000000 && fps_rt_waited(fs::kRtWork) == 0,
          "by kind: 5 ms for jobs, 3 ms for slots");
    wait_ms(-1, 4);   // (the present's fence: the guard's wait alone)
    CHECK(fps_rt_waited() == 12000000 && fps_rt_waited(fs::kRtIdle) == 5000000 && fps_rt_waited(fs::kRtGpu) == 3000000 &&
          rt_wait[fs::kRtWork].load() == 0 && rt_wait[fs::kRtGpu].load() == 3000000 && rt_wait[fs::kRtIdle].load() == 0,
          "kind -1: summed in all, not by kind, not in the lane");
    int64_t other = -1;
    std::thread t([&] { fps_rt_wait_sum(); wait_ms(fs::kRtIdle, 7); other = fps_rt_waited(); });
    t.join();
    CHECK(other == 0 && fps_rt_waited() == 12000000, "another thread: nothing summed there, the render thread's sum unchanged");
    if (failures) return 1;
    std::printf("the render thread's waits summed: ok\n");
    return 0;
}
'''
WAIT_SUM = "void fps_rt_wait_sum() { rt_wait_sum = on_render_thread; }"
WAIT_ADD = "        rt_waited += ns;\n"
WAIT_T0 = "if (lane || rt_wait_sum) t0 = fps_clock();"
WAIT_KIND = "if (kind >= 0 && kind < fs::kRtParts) rt_waited_kind[kind] += ns;"


def wait_parts():
    """the real FpsRtWait declaration (vk_fps.h), the render thread's thread-locals and the functions (vk_fps.cpp)"""
    fps = (ROOT / "gpu/vk/vk_fps.cpp").read_text(encoding="utf-8")
    hdr = (ROOT / "gpu/vk/vk_fps.h").read_text(encoding="utf-8")
    decl = block(hdr, "struct FpsRtWait {")
    tls = between(fps, "thread_local bool on_render_thread = false;", "\nstd::mutex ring_mu;")
    funcs = between(fps, "void fps_render_thread() {", "FpsFenceWait::FpsFenceWait(")
    for anchor in (WAIT_SUM, WAIT_ADD, WAIT_T0, WAIT_KIND):
        need(funcs.count(anchor) == 1, "vk_fps.cpp: the anchor %r is not there once" % anchor)
    return decl, tls, funcs


def run_wait(cxx, folder, decl, tls, funcs):
    folder.mkdir(parents=True, exist_ok=True)
    src, exe = folder / "wait.cpp", folder / "wait.exe"
    src.write_text(WAIT_FIXTURE.replace("@DECL@", decl).replace("@TLS@", tls).replace("@FUNCS@", funcs), encoding="utf-8")
    built = subprocess.run([cxx, "-std=c++17", "-O1", str(src), "-o", str(exe)], capture_output=True, text=True, timeout=300)
    if built.returncode:
        raise SystemExit("FAIL: the wait fixture does not build:\n" + built.stdout + built.stderr)
    ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
    return ran.returncode == 0, ran.stdout + ran.stderr


def need(cond, why):
    if not cond:
        raise SystemExit("FAIL: " + why)


def replaced(text, anchor, new, where):
    need(text.count(anchor) == 1, "%s: the anchor %r is not there once" % (where, anchor))
    return text.replace(anchor, new)


def run_fixture(cxx, folder, cut, bh, kind, header=None, qcut=""):
    """Compile and run the fixture in folder, kind: win, win-noclock or other (rt_pin.h: the real one, or header written
    beside the fixture). (ok, output)"""
    folder.mkdir(parents=True, exist_ok=True)
    if header is not None:
        (folder / "rt_pin.h").write_text(header, encoding="utf-8")
    src = folder / "fixture.cpp"
    src.write_text(FIXTURE.replace("@CUT@", cut).replace("@BH@", bh).replace("@QCUT@", qcut), encoding="utf-8")
    exe = folder / ("fixture_%s.exe" % kind)
    cmd = [cxx, "-std=c++17", "-O1", "-I", str(folder), "-I", str(ROOT / "gpu/vk/compat"), "-I", str(ROOT / "gpu/vk"), str(src),
           "-o", str(exe)]
    if kind.startswith("win"):
        cmd[1:1] = ["-DRT_FIXTURE_WIN32"]
    if kind == "win":
        cmd[1:1] = ["-DRT_HOME_CLOCK"]
    if kind == "win-noclock":
        cmd[1:1] = ["-DRT_FIXTURE_NO_CLOCK"]
    built = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
    if built.returncode:
        raise SystemExit("FAIL: the fixture does not build:\n" + built.stdout + built.stderr)
    ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
    return ran.returncode == 0, ran.stdout + ran.stderr


def check_source():
    replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    need('#include "rt_pin.h"' in replay, "vk_replay.cpp no longer includes rt_pin.h")
    main = block(replay, "void replay_thread_main() {")
    head = main[:main.index("for (;;)")]
    need("rt_place(m)" in head and "host->reserved_cpus()" in head, "replay_thread_main must give the reserved core's mask to rt_place")
    # (round 3, sol: with no core kept free, RX_VK_RT_HOME on does nothing, and the start says so; unset on Windows is on)
    need("    if (m) rt_place(m);\n    else if (const char* v = getenv(\"RX_VK_RT_HOME\"); rt_pin::mode(v, rt_windows) != rt_pin::Mode::Free)\n"
         "        logf(\"vk: RX_VK_RT_HOME=%s: the host keeps no core free for the render thread on this PC, so it moves freely, as 0\",\n"
         "             v ? v : \"1 (unset: the default)\");" in head,
         "replay_thread_main does not say that RX_VK_RT_HOME (on by default on Windows) does nothing when the host keeps no core free")
    need(replay.count("#ifdef _WIN32\nconstexpr bool rt_windows = true;   // (RX_VK_RT_HOME unset reads as 1 here, as 0 elsewhere: "
                      "rt_pin::unset_mode)\n#else\nconstexpr bool rt_windows = false;\n#endif\n") == 1
         and replay.count("constexpr bool rt_windows =") == 2,
         "rt_windows is not true on Windows and false elsewhere (RX_VK_RT_HOME's default follows it; sol's review)")
    # (round 4: the game's threads' waits for the render thread are rt_held_wait, which looks for a hold between steps; main's
    # skip_tail_wait (#3135) waits with a deadline: rt_held_wait_until)
    need(replay.count("rt_held_wait(lk, q_space, ") == 1 and replay.count("rt_held_wait(lk, q_idle, ") == 1
         and replay.count("rt_held_wait_until(lk, q_idle, end, done)") == 1
         and "rt_held_wait_until(lk, q_idle, end, done)" in block(replay, "int skip_tail_wait(")
         and "q_space.wait" not in replay and "q_idle.wait" not in replay,
         "the game's threads wait for the render thread outside rt_held_wait (a hold that keeps it from presenting goes unseen)")
    need(replay.count("SetThreadAffinityMask(rt_rescue_thread") == 1 and replay.count("rt_rescues.store(") == 1
         and "SetThreadAffinityMask(rt_rescue_thread" in block(replay, "void rt_rescue_look(RtRescue& r) {"),
         "another thread than the render thread changes its affinity elsewhere than in rt_rescue_look")
    need("SetThreadAffinityMask" not in main and "SetThreadIdealProcessor" not in main,
         "replay_thread_main sets the render thread's processors itself again: rt_place and rt_home_frame are what this check covers")
    # (the render thread's affinity is changed by the render thread alone: rt_place from replay_thread_main, rt_home_frame from
    # bh_shown, which only replay_thread_main's two presents call)
    need(replay.count("rt_place(") == 2 and main.count("rt_place(") == 1, "rt_place is called somewhere else than the render thread's start")
    calls = re.findall(r"(?<!void )\brt_home_frame\(\);", replay)
    bh = block(replay, "void bh_shown(")
    need(len(calls) == 1 and "rt_home_frame();" in bh, "rt_home_frame is called somewhere else than bh_shown")
    need(replay.count("bh_shown(") == 3 and main.count("bh_shown(") == 2,
         "bh_shown (which runs the guard) is called somewhere else than the render thread's two presents")
    need(replay.count("rt_home_off(") == 6, "rt_home_off is called somewhere else than rt_home_frame")
    # (v3: the render thread's job wait is job_wait, called once from its wait block; the three places that let a job go
    # stamp the moment (rt_ready_note) before they wake it; the stamp is written only there, in gate_ready and in job_wait,
    # all under q_mu)
    need(replay.count("job_wait(") == 2 and main.count("have = job_wait(lk, j, present_held, rt_home_on);") == 1,
         "job_wait is not the render thread's one job wait")
    wait_block = main[main.index("for (;;)"):]
    wait_block = wait_block[:wait_block.index("if (!have) {")]
    need("q_cv.wait" not in wait_block and "FpsRtWait rt_idle(fps_stats::kRtIdle);" in wait_block,
         "the render thread's wait block waits outside job_wait, or no longer inside its job wait's FpsRtWait")
    need(replay.count("q_cv.wait") == 4 and block(replay, "bool job_wait(").count("q_cv.wait") == 4,
         "q_cv is waited for outside job_wait")
    enq, need_v, empty = block(replay, "void enqueue(Job&& j) {"), block(replay, "void gate_need_value(uint64_t f) {"), \
        block(replay, "void wait_queue_empty() {")
    skip = block(replay, "int skip_tail_wait(")
    need(replay.count("rt_ready_note()") == 5 and enq.count("q_cv.notify_one();\n    rt_ready_note();") == 1
         and need_v.count("q_cv.notify_all();\n            rt_ready_note();") == 1
         and empty.count("q_cv.notify_all();\n        rt_ready_note();") == 1
         and skip.count("q_cv.notify_all();\n                rt_ready_note();") == 1,
         "rt_ready_note is not the last thing each of the four places does after q_cv's notify, under q_mu")
    for fn, text, lock in (("enqueue", enq, "std::unique_lock lk(q_mu);"), ("gate_need_value", need_v, "std::lock_guard lk(q_mu);"),
                           ("wait_queue_empty", empty, "std::unique_lock lk(q_mu);"), ("skip_tail_wait", skip, "std::unique_lock lk(q_mu);")):
        need(lock in text and text.index(lock) < text.index("rt_ready_note();"), "%s stamps outside q_mu" % fn)
    need(replay.count("q_cv.notify") == 4, "q_cv is notified somewhere else than the four places")
    decl = "bool rt_wake_on = false, rt_ready_set = false;"
    need(replay.count(decl) == 1, "vk_replay.cpp: the wake's state is not declared as it was")
    for name in ("rt_ready_at =", "rt_ready_set = true", "rt_wake_on ="):
        where = [fn for fn in ("void rt_ready_note() {", "bool gate_ready() {", "bool job_wait(") if name in block(replay, fn)]
        need(replay.replace(decl, "").count(name) == sum(block(replay, fn).count(name) for fn in where),
             "%s is written outside rt_ready_note, gate_ready and job_wait" % name)
    cut = between(replay, "/// (longshot) RX_VK_RT_HOME=1's guard (rt_pin::Guard)", "void replay_thread_main() {")
    place = block(cut, "void rt_place(uint64_t m) {")
    need(place.count("SetThreadAffinityMask(GetCurrentThread()") == 1 and place.count("SetThreadIdealProcessor(") == 1,
         "rt_place sets the affinity and the ideal processor once each")
    frame = block(cut, "void rt_home_frame() {\n")
    need(frame.count("SetThreadAffinityMask(GetCurrentThread()") == 2 and ANCHOR_ACT in frame
         and frame.index(ANCHOR_ACT) < frame.index("SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)to)")
         and frame.count("SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)rt_free_mask()))") == 1,
         "rt_home_frame sets the affinity at the guard's act, and else only to make a waiting thread's rescue its own")
    fps = (ROOT / "gpu/vk/vk_fps.cpp").read_text(encoding="utf-8")
    need("rt_waited += ns" in block(fps, "FpsRtWait::~FpsRtWait() {"), "FpsRtWait no longer sums the render thread's waits for the guard")
    fence = ("    const VkResult copy_ready = [&] { FpsRtWait rt_fence(-1); return vkWaitForFences(dev.device, 1, &f.done, VK_TRUE, "
             "UINT64_MAX); }();")
    need(replay.count(fence) == 1 and replay.count("FpsRtWait rt_fence(") == 1,
         "the present's fence wait is not inside its own FpsRtWait(-1) scope (the guard would take a long one for lost time)")
    # (the present path's other marked waits: the blocking acquire, the presenter's drain and hand-off, the acquired image's
    # fence; each before its wait, in the function that waits)
    acq = ("    if (!was_held) { FpsRtWait rt_acquire(-1); res = vkAcquireNextImageKHR(dev.device, dev.swapchain, acquire_timeout, "
           "acquire_semaphore, acquire_fence, &index); }")
    present = block(replay, "void present_image_with_trial(VkImage src, uint32_t sw, uint32_t sh, const int crop[4], VkImageView view,\n"
                            "                              bool source_srgb, bool allow_scale, OutputTrialSource trial, VkFormat framegen_format) {")
    need(present.count(acq) == 1 and replay.count("FpsRtWait rt_acquire(") == 1 and present.count("vkAcquireNextImageKHR(") == 1,
         "the present's blocking vkAcquireNextImageKHR is not inside its own FpsRtWait(-1) scope, in the one statement "
         "(acquire_ahead's acquire, with no timeout, does not wait)")
    pw = block(replay, "bool presenter_wait_idle(")
    need(pw.count("FpsRtWait rt_presenter(-1);") == 1 and "    if (!presenter.busy) return true;\n    FpsRtWait rt_presenter(-1);" in pw,
         "presenter_wait_idle's waits are not inside its own FpsRtWait(-1) scope, opened at the function's level before them")
    imf = block(replay, "static bool image_free(")
    need(imf.count("FpsRtWait rt_image(-1);") == 1
         and re.search(r"\n        FpsRtWait rt_image\(-1\);[^\n]*\n        r = vkWaitForFences\(dev\.device, 1, &acquire_fence, "
                       r"VK_TRUE, timeout_ns\);", imf),
         "image_free's fence wait is not inside its own FpsRtWait(-1) scope, the statement right before it")
    docs = (ROOT / "docs/dev/reference/threads.md").read_text(encoding="utf-8")
    need("`RX_VK_RT_HOME` unset or `1`, the default" in docs and "`RX_VK_RT_HOME=0` (the kill switch)" in docs,
         "docs/dev/reference/threads.md does not say RX_VK_RT_HOME's default (on Windows, unset is 1) and its kill switch (0)")
    sw = (ROOT / "gpu/vk/switches.def").read_text(encoding="utf-8")
    need('SW(RX_VK_RT_HOME, hw, enum, "Windows: 1,' in sw and "0 (off, false, no, empty) is the kill switch" in sw
         and "SW(RX_VK_RT_HOME_MS, tune," in sw, "switches.def's RX_VK_RT_HOME rows (hw: unset is 1 on Windows; 0 the kill switch)")
    ref = (ROOT / "docs/dev/reference/switches.md").read_text(encoding="utf-8")
    need("| `RX_VK_RT_HOME=0/1/strict`" in ref and "`0` is the kill switch" in ref,
         "docs/dev/reference/switches.md has no row of RX_VK_RT_HOME (on by default on Windows, 0 the kill switch)")
    bh_cut = replay[replay.index(BH_START):]
    bh_cut = bh_cut[:bh_cut.index(bh) + len(bh)]
    fix = lambda t: t.replace("_WIN32", "RT_FIXTURE_WIN32").replace("__rdtsc()", "fx_rdtsc()")
    qcut = between(replay, Q_START, Q_END) + "\n" + block(replay, "void enqueue(Job&& j) {") + "\n" + \
        block(replay, "void wait_queue_empty() {") + "\n"
    qcut = qcut.replace("std::chrono::steady_clock", "fx_steady").replace("std::unique_lock<std::mutex>", "std::unique_lock<FakeMutex>")
    return fix(cut), fix(bh_cut), qcut


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    args = parser.parse_args()
    cut, bh, qcut = check_source()
    header = (ROOT / "gpu/vk/rt_pin.h").read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        for kind in ("win", "win-noclock", "other"):
            ok, out = run_fixture(args.cxx, tmp / ("real_" + kind), cut, bh, kind, header=header, qcut=qcut)
            need(ok, "the fixture (%s) fails:\n%s" % (kind, out))
            print(out.strip(), "(%s)" % kind)
        # (what, the header's anchor and its replacement, the cut's, bh_shown's; the queue's after them)
        broken = [
            ("fact 2 left out (11-20's rule)", (ANCHOR_FACT2, "if (false) {"), None, None),
            ("the stay latched after three holds", (ANCHOR_HOME, "if (!wide || now - until < 0 || holds >= 3) return Act::None;"), None, None),
            ("the stay not doubled", (ANCHOR_STAY, "stay = kStayNs;"), None, None),
            ("no 30 s cap", (ANCHOR_STAY, "stay = stay * 2;"), None, None),
            ("no reset after a quiet minute", (ANCHOR_QUIET, ""), None, None),
            ("a window over 250 ms not judged (v3: 300 ms holds missed)",
             (ANCHOR_NEED, "if (gone > kWindowNs) return Act::None;\n        const int64_t at_least = need(gone);"), None, None),
            ("a window over 250 ms judged by RX_VK_RT_HOME_MS alone (its small losses add up)", (ANCHOR_NEED_RULE, "return held_ns;"),
             None, None),
            ("a window over 250 ms needing all of itself", (ANCHOR_NEED_RULE, "return gone > kWindowNs && gone > held_ns ? gone : held_ns;"),
             None, None),
            ("fact 1 without the half-window bar", (ANCHOR_FACT1, "if (lost < held_ns) return Act::None;"), None, None),
            ("fact 2 without the half-window bar", ("if (others < at_least) {", "if (others < held_ns) {"), None, None),
            ("unset made 0 on Windows (the default lost)",
             (ANCHOR_UNSET, "constexpr Mode unset_mode(bool windows) { return (void)windows, Mode::Free; }"), None, None),
            ("unset made 1 elsewhere than on Windows",
             (ANCHOR_UNSET, "constexpr Mode unset_mode(bool windows) { return (void)windows, Mode::Home; }"), None, None),
            ("0 (the kill switch) taken as the default", (ANCHOR_OFF, ANCHOR_OFF.replace("return Mode::Free;", "return unset_mode(windows);")),
             None, None),
            ("a value not understood taken as the default (a mistyped off turns it on)",
             (ANCHOR_UNKNOWN, "if (known) *known = false;\n    return unset_mode(windows);"), None, None),
            ("rt_place reading unset as 0", None, (ANCHOR_PLACE_MODE, "rt_pin::Mode mode = rt_pin::mode(env ? env : \"0\", windows, &known);"),
             None),
            ("the default's lines not naming it", None, (ANCHOR_SAY, 'const char* v = env ? env : "1";'), None),
            ("no rescue (round 4)", None, (ANCHOR_RESCUE, "if (false) {"), None),
            ("a rescue without the cycle count (a running thread widened)", None,
             ("const uint64_t to = (c - r.c0) * 4 < tsc - r.tsc0 ? rt_free_mask() : 0;", "const uint64_t to = rt_free_mask();"), None),
            ("a rescue from the first look (no 250 ms)", None, ("    if (t - r.t0 < rt_pin::Guard::kWindowNs) return;\n", ""), None),
            ("a rescue not counted by the guard", None,
             ("if (const uint64_t n = rt_rescues.load(std::memory_order_acquire); n != h.rescues_seen) {",
              "if (const uint64_t n = 0; n) {"), None),
            ("a rescue the render thread does not make its own (a crossed move home undoes it: round 6)", None,
             ("        if (!SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)rt_free_mask()))\n"
              "            return rt_home_off(\"SetThreadAffinityMask failed after a waiting thread's rescue\");\n", ""), None),
            ("the process's mask of another processor group (round 6)", None, ("ga.Group != rt_home.group", "false"), None),
            ("the rescue armed after the pin (round 6)", None,
             ("        rt_home.rescues_seen = rt_rescues.load(std::memory_order_acquire);   // (a rescue from here on is counted)\n",
              ""), None),
            ("a rescue counted without its stay", ("rescues++;\n        return widen(now, gone, gone, gone);",
             "rescues++, holds++;\n        return wide = true, until = now + kStayNs, Act::Widen;"), None, None),
            ("a rescue only once a wait (a crossed move home left on the core: round 7)", None,
             ("    r.tsc0 = tsc, r.c0 = c, r.t0 = t;\n}", "    r.tsc0 = tsc, r.c0 = c, r.t0 = t + 1000000000000ll;\n}"), None),
            ("a rescue while wide ending each present before its tick (round 7)", None,
             ("if (g.rescued(now, seen) == rt_pin::Guard::Act::Widen) {", "if (g.rescued(now, seen) == rt_pin::Guard::Act::Widen || true) {"),
             None),
            ("a rescue's window across a wide stay (round 8)", None,
             ("    if (!rt_at_home.load(std::memory_order_acquire)) return void(r.primed = false);   // (wide: a block there is not a hold)\n", ""),
             None),
            ("home unsaid before the guard's own widening (round 9)", None,
             ("        if (act == rt_pin::Guard::Act::Home) rt_at_home.store(true, std::memory_order_release);",
              "        rt_at_home.store(act == rt_pin::Guard::Act::Home, std::memory_order_release);"), None),
            ("a rescue's window rounded down (round 8)", None, ("(t - r.t0 + 999999) / 1000000", "(t - r.t0) / 1000000"), None),
            ("a rescue's window not in its count (round 7)", None, ("<< 32) | ms, std::memory_order_release);", "<< 32), std::memory_order_release);"),
             None),
            ("a rescue while disarmed", None,
             ("if (!rt_rescue.load(std::memory_order_acquire) || !rt_rescue_thread)", "if (!rt_rescue_thread)"), None),
            ("rt_home_off leaving the rescue armed", None, ("        rt_rescue_set(0);   // (the waiting threads' plain wait again)\n", ""), None),
            ("a rescue with the mask of the start", None, ("? rt_free_mask() : 0;", "? rt_home.wide : 0;"), None),
            ("no wake at the arming", None, ("            q_space.notify_all(), q_idle.notify_all();", "            (void)0;"), None),
            ("rt_home_off's failure disarming the rescue", None,
             ("        rt_home.freeing = true, rt_home.free_at", "        rt_rescue_set(0), rt_home.freeing = true, rt_home.free_at"), None),
            ("the retry ignoring a rescue", None,
             ("const bool freed = rt_rescues.load(std::memory_order_acquire) != h.rescues_seen;", "const bool freed = false;"), None),
            ("CPU sets over 1024 ids ignored", None, ("        if (n <= ids.size() || n > (1u << 20)) return ~0ull;", "        return ~0ull;"),
             None),
            ("the CPU sets not read", None, ("if (mode != rt_pin::Mode::Free) sets = rt_cpu_sets();", "(void)sets;"), None),
            ("a refused widening not tried again", None,
             ("if (!rt_home_on) return rt_home.freeing ? rt_home_free_again() : void();", "if (!rt_home_on) return;"), None),
            ("RX_VK_RT_HOME_MS's line with the guard off", None,
             ("if (!ms_known && mode == rt_pin::Mode::Home)", "if (!ms_known)"), None),
            ("the placement pinning outside the process's affinity", (ANCHOR_INSIDE, ""), None, None),
            ("an efficiency core kept", (ANCHOR_FASTEST, ""), None, None),
            ("rt_home_frame setting the affinity at every present", None, (ANCHOR_ACT, "{"), None),
            ("others from the time alone (no idle counts)", None, (ANCHOR_OTHERS, "gone;"), None),
            ("fact 2 not taking its waits out", None, (ANCHOR_OTHERS_WAIT, " * h.ns_per_tsc);"), None),
            ("a processor parked when read taken as parked the whole window", None, (ANCHOR_IDLE_PARKED, ";"), None),
            ("rt_home_off widening to the mask refused before", None, (ANCHOR_OFF_TO, "uint64_t to = rt_home.wide;"), None),
            ("rt_home_off keeping the thread home when nothing of the wide mask is left", None, (ANCHOR_OFF_HOME, ""), None),
            ("rt_home_off giving up with the process's affinity unreadable", None, (ANCHOR_OFF_ZERO, ""), None),
            ("no sample at every present after a window that lost the time", None, (ANCHOR_FINE, ") {"), None),
            ("fact 2 as the processors' sum (the recorder's case)", None, (ANCHOR_SUM, ""), None),
            ("parked processors not taken out", None, (ANCHOR_PARKED, ""), None),
            ("the waits not taken out", None, (ANCHOR_LOST, "lost = gone - cpu;"), None),
            ("a failed affinity call ignored", None, (ANCHOR_FAILED, "(void)why;"), None),
            ("bh_shown no longer calling the guard", None, None, (ANCHOR_BH, "}")),
            ("fact 2 by the overlap alone with a wake delay (11-22's step 3 miss)", None,
             ("if (woke >= g.need(gone)) others = std::max(others, (int64_t)((least - dc) * h.ns_per_tsc) - waited);", "(void)least;"), None),
            ("fact 2 by each processor alone in a long window with a short wake (sol's r2-1)", None,
             ("if (woke >= g.need(gone)) others = std::max(", "if (woke >= g.held_ns) others = std::max("), None),
            ("the most-lost window's others below zero in the 600 presents' line (round 3)",
             ("top_others = others > 0 ? others : 0;", "top_others = others;"), None, None),
            ("the long present's others below zero (round 3)", None,
             ("others > 0 ? others / 1e6 : 0.0,", "others / 1e6,"), None),
            ("the long present's others shown as the bound's size (the checker's round 3)", None,
             ("others > 0 ? others / 1e6 : 0.0,", "(others > 0 ? others : -others) / 1e6,"), None),
            ("the half-window bar from 250 ms itself", ("return gone > kWindowNs && gone / 2 > held_ns", "return gone >= kWindowNs && gone / 2 > held_ns"),
             None, None),
            ("fact 2 by each processor alone without a wake delay (the recorder's case would hold)", None,
             ("if (woke >= g.need(gone)) others = std::max(", "if (true) others = std::max("), None),
            ("fact 2 by each processor alone with any wake at all", None,
             ("if (woke >= g.need(gone)) others = std::max(", "if (woke > 0) others = std::max("), None),
            ("fact 2 by each processor alone only with a wake of 2.5 x RX_VK_RT_HOME_MS", None,
             ("if (woke >= g.need(gone)) others = std::max(", "if (woke >= g.need(gone) * 5 / 2) others = std::max("), None),
            ("fact 2 by one processor of the core, not the least busy", None,
             ("least = std::min(least, dt - (double)(idle[i] - h.idle0[i]));", "least = i == 14 ? dt - (double)(idle[i] - h.idle0[i]) : least;"), None),
            ("fact 2 by the processors' sum with a wake delay", None,
             ("(int64_t)((least - dc) * h.ns_per_tsc) - waited);", "(int64_t)((busy - dc) * h.ns_per_tsc) - waited);"), None),
            ("fact 2 by each processor alone, its CPU time left in", None,
             ("(int64_t)((least - dc) * h.ns_per_tsc) - waited);", "(int64_t)((least) * h.ns_per_tsc) - waited);"), None),
            ("fact 2 by each processor alone, its other waits left in", None,
             ("(int64_t)((least - dc) * h.ns_per_tsc) - waited);", "(int64_t)((least - dc) * h.ns_per_tsc));"), None),
            ("the wake delay left in the waits (v2: a hold in the job wait missed)", None, (ANCHOR_WOKE, "waited = fps_rt_waited() - h.w0;"), None),
            ("no fine sampling after going home", None,
             ("if (act == rt_pin::Guard::Act::Home) h.fine_until = now + rt_pin::Guard::kFineNs;", "(void)0;"), None),
            ("the readings at home taken after the affinity call (a hold the move meets missed)", None,
             ("if (act == rt_pin::Guard::Act::Home) rt_home_keep(h, now, c, idle, tsc);",
              "if (act == rt_pin::Guard::Act::Home) rt_home_read(h, c, idle, tsc), rt_home_keep(h, now, c, idle, tsc);"), None),
            ("the readings not taken when it goes home (v2: the first window at home not judged)", None,
             (ANCHOR_HOME_READ, "if (act == rt_pin::Guard::Act::Home) h.primed = false;"), None),
        ]
        qbroken = [
            ("the wake taken from every job's hand-over (ordinary play holds)", [(QA_HANDED, "if (have) {"), (QA_SINCE, "fx_steady::now() - j.queued")]),
            ("no stamp at enqueue", [(QA_ENQUEUE, "    q_cv.notify_one();\n    (void)0;")]),
            ("no stamp at gate_need_value", [(QA_NEED, "            q_cv.notify_all();")]),
            ("no stamp at wait_queue_empty", [(QA_EMPTY, "        q_cv.notify_all();")]),
            ("a stopped queue's floor before it slept (its deadline gone by)",
             [(QA_BLOCKED_FLOOR, "rt_wake_floor = blocked_since + std::chrono::milliseconds(hold_ms());")]),
            ("gate_need_value without q_mu", [("    if (!gate_on()) return;\n    std::lock_guard lk(q_mu);", "    if (!gate_on()) return;")]),
            ("a stamp while the gate is shut", [(QA_OPEN, "if (rt_wake_on && !rt_ready_set) rt_ready_at")]),
            ("the gate's deadline without the wait's floor", [(QA_FLOOR, "rt_ready_at = q_jobs.front().queued + gate_ms(), rt_ready_set = true;")]),
            ("the stamp not cleared when the wait ends", [(QA_CLEAR_IN, "rt_wake_on = guard;"), (QA_CLEAR_OUT, "    }\n    return have;")]),
            ("a timed wait with the guard off (round 4)",
             [("        if (!rt_rescue.load(std::memory_order_acquire))\n            cv.wait(", "        if (false)\n            cv.wait(")]),
            ("a timed wait that keeps timing after the guard gave up (round 5)",
             [("        if (!rt_rescue.load(std::memory_order_acquire))\n            cv.wait(lk",
               "        if (!rt_rescue.load(std::memory_order_acquire) && !r.t0)\n            cv.wait(lk")]),
            ("a wait that returns before it is done (round 6)", [("    while (!done()) {\n        if (!rt_rescue.load(std::memory_order_acquire))\n            cv.wait(",
              "    if (!done()) {\n        if (!rt_rescue.load(std::memory_order_acquire))\n            cv.wait(")]),
            ("a plain wait that the arming does not end (round 6)",
             [("cv.wait(lk, [&] { return done() || rt_rescue.load(std::memory_order_acquire) != 0; });", "cv.wait(lk, done);")]),
            ("the deadline wait in one step while armed (no look for a hold)",
             [("const auto step = std::min(end, fx_steady::now() + std::chrono::milliseconds(100));", "const auto step = end;")]),
            ("the deadline wait out of time without a last wait (sol's review)",
             [("if (waited && fx_steady::now() >= end) return false;", "if (fx_steady::now() >= end) return false;")]),
            ("the deadline wait's last step without its look (sol's second review)",
             [("if (!cv.wait_until(lk, step, done)) rt_rescue_look(r);",
               "if (!cv.wait_until(lk, step, done) && step != end) rt_rescue_look(r);")]),
            ("out of time not seen after a wait: a step woken past its deadline, the arming's wake at it (sol's third and "
             "fourth reviews)",
             [("if (waited && fx_steady::now() >= end) return false;", "if (false) return false;")]),
            ("a step woken past its deadline without its look (sol's fifth review)",
             [("if (!cv.wait_until(lk, step, done)) rt_rescue_look(r);",
               "if (!cv.wait_until(lk, step, done) && !(step < end && fx_steady::now() >= end)) rt_rescue_look(r);")]),
            ("out of time seen only after an armed step (5185ce10a's): the arming's wake at the deadline waits again (sol's "
             "fourth review)",
             [("if (waited && fx_steady::now() >= end) return false;", "if (false) return false;"),
              ("if (!cv.wait_until(lk, step, done)) rt_rescue_look(r);",
               "if (!cv.wait_until(lk, step, done)) { rt_rescue_look(r); if (fx_steady::now() >= end) return false; }")]),
            ("a deadline wait that the arming does not end",
             [("cv.wait_until(lk, end, [&] { return done() || rt_rescue.load(std::memory_order_acquire) != 0; })",
               "cv.wait_until(lk, end, done)")]),
            ("wait_queue_empty's predicate off by one (round 5)", [("[upto] { return q_done >= upto; }", "[upto] { return q_done >= upto + 1; }")]),
        ]
        decl, tls, funcs = wait_parts()
        ok, out = run_wait(args.cxx, tmp / "wait", decl, tls, funcs)
        need(ok, "the wait fixture fails:\n" + out)
        print(out.strip())
        for n, (what, anchor, new) in enumerate([
                ("fps_rt_wait_sum doing nothing", WAIT_SUM, "void fps_rt_wait_sum() {}"),
                ("FpsRtWait not summing", WAIT_ADD, ""),
                ("FpsRtWait of kind -1 timed for the counter's lane (clock reads with the guard off)",
                 "lane(k > fs::kRtWork && k < fs::kRtParts && on_render_thread && fps_breakdown_on())",
                 "lane(on_render_thread && fps_breakdown_on())"),
                ("FpsRtWait not timed with the Breakdown off", WAIT_T0, "if (lane) t0 = fps_clock();"),
                ("the waits by kind not summed", WAIT_KIND, "")]):
            ok, out = run_wait(args.cxx, tmp / ("wait_broken%d" % n), decl, tls, funcs.replace(anchor, new))
            need(not ok, "the broken variant (%s) passes: the check would not see it" % what)
            print("broken variant fails as it must: %s (%s)" % (what, out.strip().splitlines()[0] if out.strip() else "no output"))
        for n, (what, h_edit, c_edit, b_edit) in enumerate(broken):
            h = replaced(header, h_edit[0], h_edit[1], "rt_pin.h") if h_edit else header
            c = replaced(cut, c_edit[0], c_edit[1], "vk_replay.cpp") if c_edit else cut
            b = replaced(bh, b_edit[0], b_edit[1], "vk_replay.cpp bh_shown") if b_edit else bh
            ok, out = run_fixture(args.cxx, tmp / ("broken%d" % n), c, b, "win", header=h, qcut=qcut)
            need(not ok, "the broken variant (%s) passes: the check would not see it" % what)
            fails = [line for line in out.splitlines() if line.startswith("FAIL")]
            print("broken variant fails as it must: %s (%s)" % (what, fails[0] if fails else out.strip() or "no output"))
        for n, (what, edits) in enumerate(qbroken):
            q = qcut
            for anchor, new in edits:
                q = replaced(q, anchor, new, "vk_replay.cpp's queue")
            ok, out = run_fixture(args.cxx, tmp / ("qbroken%d" % n), cut, bh, "win", header=header, qcut=q)
            need(not ok, "the broken variant (%s) passes: the check would not see it" % what)
            fails = [line for line in out.splitlines() if line.startswith("FAIL")]
            print("broken variant fails as it must: %s (%s)" % (what, fails[0] if fails else out.strip() or "no output"))
    print("test_rt_pin: ok")


if __name__ == "__main__":
    main()

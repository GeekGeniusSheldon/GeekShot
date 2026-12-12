// host/nn_os_sync.c's events on competing threads: one wake per signal for an auto-clear event, all for a manual one,
// and a wake-one that the host gives a busy core's worker still reaches the idle core's.
#include "check.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>
#include <cstdint>
#include <climits>
struct Obj {
    uint64_t key{}; int signaled{}, autoclear{}, mwait{}; int64_t sig_ns{};
    std::mutex lk; std::condition_variable_any cv;
};
std::atomic<int> wakes{}, parked{}, passed{};
constexpr unsigned INFINITE = UINT_MAX;
#define HOS_CHAIN(...) ((void)0)
int hos_chain_on = 0;
enum { HOS_CHAIN_WAIT, HOS_CHAIN_WOKE };
void hos_chain_note(int, uint64_t, int) {}
void AcquireSRWLockExclusive(std::mutex* m) { m->lock(); }
void ReleaseSRWLockExclusive(std::mutex* m) { m->unlock(); }
// Model a legal host wake-one choice: core 0's worker wakes first, but cannot
// resume guest execution until its busy core is available. Core 1 is idle.
thread_local int core = -1;
bool model_cores = false, core0_available = false;
unsigned runnable = 0;
void WakeConditionVariable(std::condition_variable_any* cv) {
    ++wakes;
    if (model_cores) { runnable |= 1; cv->notify_all(); }
    else cv->notify_one();
}
void WakeAllConditionVariable(std::condition_variable_any* cv) { ++wakes;
    if (model_cores) runnable |= 3;
    cv->notify_all();
}
void poke_multiwait(Obj*) {}
int wake_lat_on() { return 0; }
void wake_lat_note(int, int64_t) {}
void spin_until_set(Obj*, volatile int*) {}
int64_t hos_now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void hos_cv_sleep(std::condition_variable_any* cv, std::mutex* m, unsigned ms) {
    ++parked;
    if (model_cores) {
        cv->wait(*m, [] { return runnable & (1u << core); });
        runnable &= ~(1u << core);
        if (core == 0) cv->wait(*m, [] { return core0_available; });
    } else if (ms == INFINITE) cv->wait(*m);
    else cv->wait_for(*m,std::chrono::milliseconds(ms));
    --parked;
}
int wait_until(Obj* e,int64_t deadline) {
    auto remaining=deadline-hos_now_ns();
    if (remaining<=0) return 0;
    hos_cv_sleep(&e->cv,&e->lk,(unsigned)((remaining+999999)/1000000));
    return 1;
}
#include "cut/event_handoff.inc"

TEST_CASE("an auto-clear event wakes one waiter a signal, a manual one all; a wake reaches an idle core") {
    Obj e; e.autoclear=1;
    event_signal(&e); event_signal(&e);
    CHECK(event_peek(&e)); CHECK(!event_wait(&e,0,1));
    CHECK(!event_wait(&e,1000000,0));
    CHECK((wakes==0));
    std::vector<std::thread> workers;
    for (int i=0;i<8;++i) workers.emplace_back([&] { if (event_wait(&e,0,0)) ++passed; });
    while (parked!=8) std::this_thread::yield();
    for (int i=1;i<=8;++i) {
        event_signal(&e);
        while (passed<i) std::this_thread::yield();
        CHECK((passed==i));
    }
    for(auto& w:workers) w.join();
    workers.clear(); e.autoclear=0; passed=0;
    for(int i=0;i<8;++i) workers.emplace_back([&] { if (event_wait(&e,0,0)) ++passed; });
    while(parked!=8) std::this_thread::yield();
    event_signal(&e);
    for(auto& w:workers) w.join();
    CHECK((passed==8)); CHECK(event_peek(&e)); CHECK(event_wait(&e,0,1));
    event_clear(&e); CHECK(!event_peek(&e));
    workers.clear(); e.autoclear=1; model_cores=true;
    std::atomic<int> consumer{-1};
    for (int i=0;i<2;++i) workers.emplace_back([&,i] {
        core=i;
        if (event_wait(&e,0,0)) consumer=i;
    });
    while(parked!=2) std::this_thread::yield();
    event_signal(&e);
    {
        std::lock_guard lock(e.lk);
        CHECK(((runnable & 2) || parked < 2)); // core 1 was notified or has resumed
    }
    while(consumer==-1) std::this_thread::yield();
    CHECK((consumer==1 && !event_peek(&e)));
    {
        std::lock_guard lock(e.lk);
        core0_available=true;
        e.cv.notify_all();
    }
    event_signal(&e);
    for(auto& w:workers) w.join();
    CHECK((consumer==0 && !event_peek(&e)));
}

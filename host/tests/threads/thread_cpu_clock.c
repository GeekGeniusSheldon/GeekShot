/* hos_thread.c's thread CPU clock as built for Windows, over a fake PC: a 0.2 ms callback across a 15.6 ms scheduler tick
   reads 0.2 ms (the mods' budgets), with the thread's cycle count or without one; hos_thread_times_of reads the asked
   thread's cycles, not the reader's. argv[1]: no-cycles. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
#ifndef _WIN32
#define _WIN32 1
#endif
typedef int BOOL;
typedef void *HANDLE;
typedef unsigned long DWORD;
#define WINAPI
typedef struct { uint32_t dwLowDateTime, dwHighDateTime; } FILETIME;
#define TICK 15625000LL
static int64_t wall = 5000000000LL, ran, target_ran = 123456789LL;   /* (ns: the clock, the reader's work, the main thread's) */
static int no_cycles;
static void run(int64_t ns) { wall += ns, ran += ns; }
static void preempted(int64_t ns) { wall += ns; }
int64_t hos_now_ns(void) { run(40); return wall; }
static uint64_t fake_tsc(void) { run(10); return (uint64_t)wall * 3; }
#define HOS_RDTSC() fake_tsc()
static HANDLE GetCurrentThread(void) { return 0; }
static BOOL QueryThreadCycleTime(HANDLE h, unsigned long long *cycles) {
    run(30);
    if (no_cycles) return 0;
    *cycles = (unsigned long long)(h == (HANDLE)1 ? target_ran : ran) * 3;
    return 1;
}
static BOOL GetThreadTimes(HANDLE h, FILETIME *c, FILETIME *e, FILETIME *k, FILETIME *u) {
    (void)h;
    const uint64_t t = (uint64_t)(ran / TICK * TICK) / 100;
    memset(c, 0, sizeof *c), memset(e, 0, sizeof *e), memset(k, 0, sizeof *k);
    u->dwLowDateTime = (uint32_t)t, u->dwHighDateTime = (uint32_t)(t >> 32);
    return 1;
}
static void hos_log(const char *fmt, ...) { (void)fmt; }
static HANDLE CreateThread(void *a, size_t s, DWORD (*f)(void *), void *p, DWORD fl, DWORD *id) {   /* (no calibration thread) */
    (void)a, (void)s, (void)f, (void)p, (void)fl, (void)id;
    return 0;
}
static BOOL CloseHandle(HANDLE h) { (void)h; return 1; }
#include "cut/thread_cpu_clock.inc"
typedef struct { int unused; } SRWLOCK;
static void AcquireSRWLockShared(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockShared(SRWLOCK *l) { (void)l; }
typedef struct HosThread { char name[32]; HANDLE handle; int64_t vc_wait_total, blocked_total; } HosThread;
static HosThread main_thread = {"sead::MainThread", (HANDLE)1, 0, 0};
static HosThread *threads[1] = {&main_thread};
static int nthreads = 1;
static SRWLOCK threads_lock;
#include "cut/thread_times_of.inc"

static int64_t over(int64_t ns, int64_t off) {   /* (the clock over ns of work with off ns off the core in the middle) */
    const int64_t u0 = hos_thread_user_ns();
    run(ns / 2), preempted(off), run(ns - ns / 2);
    return hos_thread_user_ns() - u0;
}
static void near_tick(int64_t before) { run((ran / TICK + 2) * TICK - before - ran); }
#define NEAR(v, want, by) ((v) >= (want) - (by) && (v) <= (want) + (by))
int main(int argc, char **argv) {
    (void)argv;
    no_cycles = argc > 1;
    (void)hos_thread_user_ns();
    near_tick(100000);
    CHECK(NEAR(over(200000, 0), 200000, 5000));
    int wrong = 0;
    int64_t sum = 0;
    for (int i = 0; i < 1000; i++) {
        const int64_t d = over(200000, 0);
        wrong += !NEAR(d, 200000, 5000);
        sum += d;
    }
    CHECK(wrong == 0 && NEAR(sum, 200000000, 1000000));
    near_tick(12000000);
    CHECK(NEAR(over(8000000, 0), 8000000, 10000));
    if (!no_cycles) CHECK(NEAR(over(200000, 20000000), 200000, 5000));   /* (preempted 20 ms: not counted) */
    near_tick(100000);
    const int64_t u0 = hos_thread_user_ns(), c0 = hos_thread_cpu_ns();
    run(200000);
    CHECK(NEAR((hos_thread_cpu_ns() - c0) - (hos_thread_user_ns() - u0), 0, 5000));   /* (the kernel's share stays small) */
    if (!no_cycles) {   /* (a 2 ms main-thread frame while the reader ran 7 ms) */
        int64_t a[3], b[3];
        near_tick(1000000);
        CHECK(hos_thread_times_of("sead::MainThread", a));
        target_ran += 2000000;
        run(7000000);
        hos_thread_times_of("sead::MainThread", b);
        CHECK(NEAR(b[2] - a[2], 2000000, 10000));
    }
    return LS_DONE();
}

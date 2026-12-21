/* hos_thread.c's short sleeps over stubs counting yields and timer waits: with few processors the game's sleeps under a
   millisecond wait on the timer, HOS_SHORT_SLEEP_TIMER overrides, and HOS_SHORT_SLEEP_POLLERS caps the game's yielders; a
   yielding sleep spins between its yields (HOS_OS_YIELD=1: yields at every look), and the game's sleep of 0 keeps the
   processor unless HOS_OS_YIELD=1 or the virtual cores are off. */
#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "longshot_env.h"
#ifndef _WIN32
#define _WIN32 1   /* (the choice by processors is the Windows build's) */
#endif
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
typedef void *HANDLE;
typedef unsigned long DWORD;
typedef uintptr_t DWORD_PTR;
typedef long LONG;
typedef int BOOL;
typedef union { int64_t QuadPart; } LARGE_INTEGER;
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
#define INFINITE 0xFFFFFFFFul
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 2
#define TIMER_ALL_ACCESS 0x1F0003
static int64_t now_ns = 1000, timer_due;
static int vcores_on = 1;   /* (HOS_VCORES) */
static int hos_vcores_on(void) { return vcores_on; }
static int yields, timer_waits, sleeps, logged, threads, groups, affinity_calls, core_yields, aways, backs, closed, serial;
static int64_t hos_now_ns(void) { return now_ns; }
#define HOS_CHAIN(kind, key) ((void)(key))
static int switch_fails, spins;   /* (SwitchToThread: nothing else to run) */
static BOOL SwitchToThread(void) { yields++; now_ns += 3000; return !switch_fails; }
static void YieldProcessor(void) { spins++; now_ns += 100; }
static void Sleep(DWORD ms) { sleeps++; now_ns += (int64_t)ms * 1000000; }
static HANDLE GetCurrentProcess(void) { return (HANDLE)1; }
static unsigned short GetActiveProcessorGroupCount(void) { return (unsigned short)groups; }
static BOOL GetProcessAffinityMask(HANDLE p, DWORD_PTR *proc, DWORD_PTR *sys) {
    (void)p;
    affinity_calls++;
    if (threads < 0) return 0;
    *proc = threads >= 64 ? ~(DWORD_PTR)0 : (((DWORD_PTR)1 << threads) - 1);
    *sys = ~(DWORD_PTR)0;
    return 1;
}
static LONG InterlockedExchange(volatile LONG *p, LONG v) { const LONG old = *p; *p = v; return old; }
static LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
static LONG InterlockedDecrement(volatile LONG *p) { return --*p; }
typedef struct HosThread HosThread;
static HosThread *hos_self(void) { return (HosThread *)8; }
static int hos_thread_serial(const HosThread *t) { return t && serial; }
static void AcquireSRWLockExclusive(SRWLOCK *l) { CHECK(!*l); *l = 1; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { CHECK(*l); *l = 0; }
static HANDLE CreateWaitableTimerExW(void *a, void *n, DWORD f, DWORD acc) { (void)a, (void)n, (void)f, (void)acc; return (HANDLE)2; }
static BOOL SetWaitableTimerEx(HANDLE t, const LARGE_INTEGER *due, LONG p, void *f, void *a, void *c, DWORD tol) {
    (void)t, (void)p, (void)f, (void)a, (void)c, (void)tol;
    timer_due = -due->QuadPart * 100;
    return 1;
}
static DWORD WaitForSingleObject(HANDLE h, DWORD ms) { (void)h, (void)ms; timer_waits++; now_ns += timer_due + 500000; return 0; }
static BOOL CloseHandle(HANDLE h) { (void)h; closed++; return 1; }
static void hos_log(const char *fmt, ...) { (void)fmt; logged++; }
static int core_held = 1;   /* (0: the thread escaped its virtual core) */
static int hos_vcore_yield(void) { core_yields++; return vcores_on && core_held; }
static int hos_vcore_away(void) { aways++; return 1; }
static void hos_vcore_back(void) { backs++; }
static int os_yield_on;   /* (HOS_OS_YIELD) */
static int os_yield(void) { return os_yield_on; }

static void sleep_ns(int64_t ns, int guest);
#include "cut/short_sleep.inc"
_Static_assert(SHORT_SLEEP_TIMER_THREADS == 6, "the cases name 6 and 7 processors");

/* one sleep: whether it waited on the timer; never back early, and back at its time when it yields, offering the processor
   at most every 5 us (SwitchToThread: 3 us here) */
static int short_sleep(int guest, int64_t ns) {
    const int64_t t0 = now_ns;
    const int waits = timer_waits, y = yields;
    if (guest) hos_sleep_logged(ns, 0x8009a478); else hos_sleep_ns(ns);
    CHECK(now_ns - t0 >= ns);
    if (timer_waits == waits) {
        CHECK(yields > y && yields - y <= 1 + ns / 5000 && now_ns - t0 < ns + 100000);
        return 0;
    }
    CHECK(timer_waits == waits + 1 && yields == y);
    return 1;
}

static void pollers(int cap) {
    CHECK(short_pollers == 0);
    if (!cap) {
        short_pollers = 1000;
        CHECK(short_sleep(1, 20000) == 0 && short_pollers == 1000);
        short_pollers = 0;
        return;
    }
    short_pollers = cap - 1;   /* (room for one: it yields, uncounted once back) */
    CHECK(short_sleep(1, 20000) == 0 && short_pollers == cap - 1);
    short_pollers = cap;       /* (full: the timer) */
    CHECK(short_sleep(1, 20000) == 1 && short_pollers == cap);
    CHECK(short_sleep(1, 999999) == 1 && short_pollers == cap);
    serial = 1;
    CHECK(short_sleep(1, 20000) == 0 && short_pollers == cap);
    serial = 0;
    CHECK(short_sleep(0, 20000) == 0 && short_pollers == cap);
    short_pollers = 0;
    CHECK(hos_short_sleep_pollers(NULL, 16) == 4 && hos_short_sleep_pollers(NULL, 8) == 2 && hos_short_sleep_pollers(NULL, 7) == 1);
    CHECK(hos_short_sleep_pollers(NULL, 6) == 0 && hos_short_sleep_pollers(NULL, 0) == 0 && hos_short_sleep_pollers(NULL, -1) == 0);
    CHECK(hos_short_sleep_pollers("0", 16) == 0 && hos_short_sleep_pollers("2", 16) == 2 && hos_short_sleep_pollers("3", 4) == 3);
    CHECK(hos_short_sleep_pollers("-1", 16) == 0 && hos_short_sleep_pollers("x", 16) == 4 && hos_short_sleep_pollers("", 16) == 4);
}

/* how: 0 all yield, 1 the game's sleeps on the timer, 2 all on the timer; cap: the game's yielders at once (0 none) */
int short_sleep_case(int procs, int how, int group_count, int cap) {
    threads = procs, groups = group_count;
    CHECK(hos_short_sleep_timer(NULL, 6) == 1 && hos_short_sleep_timer(NULL, 7) == 0);
    CHECK(hos_short_sleep_timer(NULL, 1) == 1 && hos_short_sleep_timer(NULL, 0) == 0 && hos_short_sleep_timer(NULL, -1) == 0);
    CHECK(hos_short_sleep_timer("", 1) == 0 && hos_short_sleep_timer("", 64) == 0);
    CHECK(hos_short_sleep_timer("1", 64) == 2 && hos_short_sleep_timer("1", 1) == 2 && hos_short_sleep_timer("0", 1) == 0);
    CHECK(hos_short_sleep_timer("on", 64) == 2 && hos_short_sleep_timer("yes", 64) == 2 && hos_short_sleep_timer("true", 1) == 2);
    CHECK(hos_short_sleep_timer("off", 1) == 0 && hos_short_sleep_timer("No", 1) == 0 && hos_short_sleep_timer(" false ", 1) == 0);
    for (int i = 0; i < 2; i++) CHECK(short_sleep(0, 20000) == (how == 2));
    for (int i = 0; i < 3; i++) CHECK(short_sleep(1, 20000) == (how >= 1));
    CHECK(short_sleep(0, 999999) == (how == 2));
    CHECK(short_sleep(1, 999999) == (how >= 1));
    int waits = timer_waits, y = yields;   /* (a millisecond or more: the timer, whoever asks) */
    hos_sleep_ns(2000000);
    hos_sleep_logged(1000000, 0x8009a478);
    CHECK(timer_waits == waits + 2 && yields == y && sleeps == 0 && sleep_timer_handle != NULL);
    hos_sleep_thread_cleanup();
    CHECK(closed == 1 && sleep_timer_handle == NULL);
    hos_sleep_thread_cleanup();
    CHECK(closed == 1);
    waits = timer_waits, y = yields;   /* (a sleep of 0: the core to a waiter; the processor to another thread for the host's,
                                          and for the game's with HOS_OS_YIELD=1) */
    const int a = aways;
    hos_sleep_logged(0, 0x8009a478);
    CHECK(core_yields == 1 && yields == y && timer_waits == waits && aways == a);
    hos_sleep_ns(0);
    os_yield_on = 1;
    hos_sleep_logged(0, 0x8009a478);
    os_yield_on = 0;
    vcores_on = 0;   /* (no virtual cores: the game's gives the processor up whatever HOS_OS_YIELD) */
    hos_sleep_logged(0, 0x8009a478);
    vcores_on = 1;
    core_held = 0;   /* (nor a thread that escaped its virtual core: no core to give) */
    hos_sleep_logged(0, 0x8009a478);
    core_held = 1;
    CHECK(core_yields == 5 && yields == y + 4 && timer_waits == waits && aways == a);
    CHECK(aways == 9 && backs == aways);
    CHECK(affinity_calls == (groups == 1));
    CHECK(logged == (how || cap ? 1 : 0));
    if (how < 2) {   /* (HOS_OS_YIELD=1: a yielding sleep offers the processor at every look, as before: 3 us each here) */
        const int64_t t0 = now_ns;
        y = yields, os_yield_on = 1;
        hos_sleep_ns(20000);
        os_yield_on = 0;
        CHECK(yields == y + 7 && timer_waits == waits && now_ns - t0 >= 20000);
        /* (and where the processor is not taken, one spin between its offers, as before, not the 5 us cadence's 16) */
        const int s = spins;
        y = yields, os_yield_on = 1, switch_fails = 1;
        hos_sleep_ns(20000);
        os_yield_on = 0, switch_fails = 0;
        CHECK(spins - s == yields - y && yields > y);
    }
    if (how == 0) pollers(cap);
    return 0;
}

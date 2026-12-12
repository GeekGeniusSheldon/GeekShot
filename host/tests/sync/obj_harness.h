/* What obj_cache.c, obj_table.c and obj_guest_id.c share: the object table, its caches and lookup (host/nn_os_sync.c,
   cut) over a single-threaded harness (locks and clock stubbed, large allocations counted). */
#include "gpu/vk/compat/longshot_env.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <time.h>
typedef struct HosThread HosThread;
#ifdef _WIN32
#include <windows.h>   /* (the real locks, and the thread-exit callbacks: the churn mode's threads are real) */
#else
#include <pthread.h>
typedef int SRWLOCK;
typedef int CONDITION_VARIABLE;
typedef long long LONG64;
#define SRWLOCK_INIT 0
/* (one thread at a time here; the locks held counted, as on Windows below) */
static _Thread_local int locks_held;
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l, locks_held++; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l, locks_held--; }
static void AcquireSRWLockShared(SRWLOCK *l) { (void)l, locks_held++; }
static void ReleaseSRWLockShared(SRWLOCK *l) { (void)l, locks_held--; }
static void InitializeSRWLock(SRWLOCK *l) { *l = 0; }
static void InitializeConditionVariable(CONDITION_VARIABLE *c) { *c = 0; }
static LONG64 InterlockedAdd64(volatile LONG64 *v, LONG64 d) { return *v += d; }
static LONG64 InterlockedIncrement64(volatile LONG64 *v) { return ++*v; }
static LONG64 InterlockedExchange64(volatile LONG64 *v, LONG64 x) { LONG64 o = *v; *v = x; return o; }
static LONG64 InterlockedCompareExchange64(volatile LONG64 *v, LONG64 x, LONG64 c) { LONG64 o = *v; if (o == c) *v = x; return o; }
#endif
#ifdef _WIN32
/* the cut code's SRW locks this thread holds (the reuse mode's reassignments come only outside them: the table's writers
   hold table_lock); the real locks, counted */
static _Thread_local int locks_held;
static void held_acquire_x(SRWLOCK *l) { AcquireSRWLockExclusive(l); locks_held++; }
static void held_release_x(SRWLOCK *l) { locks_held--; ReleaseSRWLockExclusive(l); }
static void held_acquire_s(SRWLOCK *l) { AcquireSRWLockShared(l); locks_held++; }
static void held_release_s(SRWLOCK *l) { locks_held--; ReleaseSRWLockShared(l); }
#define AcquireSRWLockExclusive held_acquire_x
#define ReleaseSRWLockExclusive held_release_x
#define AcquireSRWLockShared held_acquire_s
#define ReleaseSRWLockShared held_release_s
#endif
static void hos_fatal(void *c, const char *fmt, ...) { (void)c; fprintf(stderr, "FATAL: %s\n", fmt); exit(3); }
/* calloc and free counted for the allocations of 64 KB and up (a thread's cache, the objects' chunks, the table): the
   real ones. A freed one is kept, filled with 0xA5 and never given back, so a write through a pointer left to it shows
   (freed_written) */
static struct { void *p; size_t n; int freed; } big[8192];
static long long big_live;
static void *counted_calloc(size_t n, size_t s) {
    void *p = calloc(n, s);
    if (p && n * s >= 65536)
        for (int i = 0; i < 8192; i++)
            if (!big[i].p) { big[i].p = p, big[i].n = n * s, big[i].freed = 0, big_live += (long long)(n * s); break; }
    return p;
}
static void counted_free(void *p) {
    for (int i = 0; p && i < 8192; i++)
        if (big[i].p == p) {
            if (!big[i].freed) big_live -= (long long)big[i].n, big[i].freed = 1, memset(p, 0xA5, big[i].n);
            return;
        }
    free(p);
}
static long long freed_written(void) {   /* (bytes changed in the freed allocations kept) */
    long long w = 0;
    for (int i = 0; i < 8192; i++)
        if (big[i].p && big[i].freed)
            for (size_t j = 0; j < big[i].n; j++) w += ((const unsigned char *)big[i].p)[j] != 0xA5;
    return w;
}
#define calloc(n, s) counted_calloc((n), (s))
#define free(p) counted_free(p)
/* Every atomic load of the cut code passes here once it has read. While watching (the reuse mode), the loads outside the
   locks are counted: right after the watch_at-th, watch_do reassigns an object, and the loads of that object's identity
   (its fields before owner, watch_lo to watch_hi) made after it are counted in watch_after. (--bench builds without it,
   OBJ_BENCH: the loads as the game makes them, no call after each) */
typedef struct Obj Obj;
static int watch_on, watch_at, watch_seen, watch_fired, watch_after;
static const char *watch_lo, *watch_hi;
static void (*watch_do)(void);
static void watch_point(const void *p) {
    if (!watch_on || locks_held) return;
    if (watch_fired) {
        watch_after += (const char *)p >= watch_lo && (const char *)p < watch_hi;
        return;
    }
    if (++watch_seen != watch_at) return;
    watch_fired = 1, watch_on = 0;
    watch_do();
    watch_on = 1;
}
#ifndef OBJ_BENCH
#define __atomic_load_n(p, m) __extension__ ({ __typeof__(*(p)) v_ = __atomic_load_n((p), (m)); watch_point((const void *)(p)); v_; })
#endif
static int64_t clock_ns = 1;
static int64_t hos_now_ns(void) { return clock_ns; }
static int logs;
static long long logged_looks, logged_misses;
static void hos_log(const char *fmt, ...);
enum { K_MUTEX = 1, K_COND, K_EVENT, K_SEMA, K_QUEUE, K_RWLOCK, K_MULTIWAIT, K_HOLDER, K_TIMER };

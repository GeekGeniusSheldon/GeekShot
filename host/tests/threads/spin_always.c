/* nn_os_sync.c's spin_begin reads HOS_SPIN_ALWAYS once, by one thread, even when 8 threads spin for the first time at
   once: getenv here counts the reads and holds each until every racer reached the cold lock or getenv. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <pthread.h>
#include <time.h>
#if defined(__x86_64__)
static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}
static volatile long switch_reads;
static long cold_arrived, rendezvous_failed;
static _Thread_local int cold_seen;
static int threads_n = 1;
static void cold_arrival(void) {
    if (!cold_seen) { cold_seen = 1; __atomic_add_fetch(&cold_arrived, 1, __ATOMIC_RELAXED); }
}
static void fixture_lock(SRWLOCK *lock) { cold_arrival(); AcquireSRWLockExclusive(lock); }
static char *fixture_getenv(const char *name) {
    if (!strcmp(name, "HOS_SPIN_ALWAYS")) {
        cold_arrival();
        __atomic_add_fetch(&switch_reads, 1, __ATOMIC_RELAXED);
        const uint64_t t0 = now_ms();
        while (__atomic_load_n(&cold_arrived, __ATOMIC_RELAXED) < threads_n)
            if (now_ms() - t0 >= 10000) { __atomic_store_n(&rendezvous_failed, 1, __ATOMIC_RELAXED); break; }
    }
    return getenv(name);
}
#define getenv fixture_getenv
#include "longshot_env.h"
typedef struct Obj { int spin_misses, spin_waits; } Obj;
static int64_t hos_spin_ns(void) { return 20000; }
#define AcquireSRWLockExclusive fixture_lock
#include "cut/spin_begin.inc"
#undef AcquireSRWLockExclusive
#undef getenv

static int spins(void) {   /* (64 waits on an object whose spins keep missing: how many spin) */
    Obj o = {4, 0};
    int n = 0, misses;
    for (int i = 0; i < 64; i++) n += spin_begin(&o, &misses);
    return n;
}
static volatile long arrived;
static int results[8];
static void *racer(void *arg) {
    __atomic_fetch_add(&arrived, 1, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&arrived, __ATOMIC_SEQ_CST) < threads_n) {}
    results[(intptr_t)arg] = spins();
    return 0;
}
/* mode: spins, repeat (then the switch set to next), race; want: spins of 64 (2 adaptive, 64 always) */
int spin_always_case(const char *mode, int want, const char *next) {
    int ok = 1;
    if (!strcmp(mode, "race")) {
        threads_n = 8;
        pthread_t t[8];
        for (intptr_t i = 0; i < 8; i++) if (pthread_create(&t[i], NULL, racer, (void *)i)) return 2;
        for (int i = 0; i < 8; i++) pthread_join(t[i], NULL);
        if (rendezvous_failed) { fprintf(stderr, "FAIL: cold-path rendezvous missed\n"); return 2; }
        for (int i = 0; i < 8; i++) ok &= results[i] == want;
    } else {
        ok = spins() == want;
        if (!strcmp(mode, "repeat")) {
            setenv("HOS_SPIN_ALWAYS", next, 1);
            ok &= spins() == want;
        }
    }
    printf("%s: switch read %ld times, spins %s\n", mode, switch_reads, ok ? "as wanted" : "wrong");
    return ok && switch_reads == 1 ? 0 : 1;
}
#else
int spin_always_case(const char *mode, int want, const char *next) { (void)mode, (void)want, (void)next; return 0; }   /* (x86-64 code) */
#endif

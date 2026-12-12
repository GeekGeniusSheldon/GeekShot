/* SignalConditionVariable's no-waiter early return skips only signals made before a waiter started to wait
   (host/nn_os_sync.c): a hook holds the waiter 30 ms after its generation read while a signaller without the guest
   mutex signals; the waiter must wake (Wait, TimedWait). Then 20,000 hand-offs must never stall. */
#define _POSIX_C_SOURCE 200809L
#define _CRT_SECURE_NO_WARNINGS
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "longshot_env.h"   /* (env_on: the switches' one rule) */
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
/* (the Win32 calls the HLE uses, on pthreads) */
typedef pthread_mutex_t SRWLOCK;
typedef pthread_cond_t CONDITION_VARIABLE;
typedef unsigned DWORD;
#define INFINITE 0xFFFFFFFFu
static void AcquireSRWLockExclusive(SRWLOCK *l) { pthread_mutex_lock(l); }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { pthread_mutex_unlock(l); }
static void WakeConditionVariable(CONDITION_VARIABLE *cv) { pthread_cond_signal(cv); }
static void WakeAllConditionVariable(CONDITION_VARIABLE *cv) { pthread_cond_broadcast(cv); }
static int64_t hos_now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}
static int hos_cv_sleep(void *cv, void *lk, unsigned ms) {
    if (ms == INFINITE) return pthread_cond_wait((pthread_cond_t *)cv, (pthread_mutex_t *)lk) == 0;
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += ms / 1000;
    t.tv_nsec += (long)(ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000) t.tv_sec++, t.tv_nsec -= 1000000000;
    return pthread_cond_timedwait((pthread_cond_t *)cv, (pthread_mutex_t *)lk, &t) == 0;
}
typedef struct Obj {
    uint64_t key;
    SRWLOCK lk;
    CONDITION_VARIABLE cv;
    unsigned life;
    uint64_t gen;
    int reserved;
    int cv_waiting, cv_in, cv_owed, cv_mixed;
    struct Obj *cv_mutex, *cv_owed_mutex[8];
    uint64_t cv_owed_gen[8];
    int count;
    pthread_mutex_t guest;   /* (the guest mutex the waits give back and take again) */
} Obj;
static Obj cvo, mo;
enum { K_COND = 2, K_MUTEX = 1 };
static Obj *obj(uint64_t key, int kind) { (void)kind; return key == 0x1000 ? &cvo : &mo; }
static uint64_t watch_cvs[8];
static int watched(uint64_t m) { (void)m; return 0; }
static int watched_cv(uint64_t cv) { (void)cv; return 0; }
static uint64_t watch_mutex(void) { return 0; }
typedef struct { uint64_t x[8]; } Ctx;
static void watch_log(const char *w, uint64_t m, uint64_t cv, Ctx *c, Obj *o) { (void)w, (void)m, (void)cv, (void)c, (void)o; }
enum { HOS_CHAIN_WAIT = 1, HOS_CHAIN_WOKE, HOS_CHAIN_SIGNAL };
#define HOS_CHAIN(kind, key) ((void)(kind), (void)(key))   /* (HOS_CHAIN off: host/hos.h) */
#define ARG(i) (c->x[i])
#define RET(v) (c->x[0] = (uint64_t)(v))
#define HLE(name) static void name(Ctx *c)
static int mutex_release_all(Obj *m) { const int n = m->count; m->count = 0; pthread_mutex_unlock(&m->guest); return n; }
static void mutex_lock_owed(Obj *m, uint64_t guest, int owed) {
    (void)guest;
    pthread_mutex_lock(&m->guest);
    if (owed) __atomic_sub_fetch(&m->reserved, 1, __ATOMIC_SEQ_CST);   /* (as mutex_take_owed does) */
    m->count = 1;
}
/* the window: the waiter holds cv->lk, its generation read done, not yet in cv_enter */
static volatile int hook_on, in_window;
static void sleep_ms(int ms) { struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000}; nanosleep(&t, NULL); }
static void window_hook(void) { if (hook_on) { __atomic_store_n(&in_window, 1, __ATOMIC_SEQ_CST); sleep_ms(30); } }

#include "cut/cvr_funcs.inc"
#include "cut/cvr_signal.inc"
#include "cut/cvr_wait.inc"
#include "cut/cvr_timed.inc"

static volatile int done, timed, signalled_result;
static void *waiter(void *p) {
    (void)p;
    pthread_mutex_lock(&mo.guest);
    mo.count = 1;
    Ctx c = {{0x1000, 0x2000, 5000000000ull}};
    if (timed) {
        _ZN2nn2os26TimedWaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeENS_8TimeSpanE(&c);
        signalled_result = (int)c.x[0];
    } else {
        _ZN2nn2os21WaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeE(&c);
    }
    pthread_mutex_unlock(&mo.guest);
    __atomic_store_n(&done, 1, __ATOMIC_SEQ_CST);
    return NULL;
}
static void *signaller(void *p) {   /* (does not own the guest mutex) */
    (void)p;
    while (!__atomic_load_n(&in_window, __ATOMIC_SEQ_CST)) sleep_ms(0);
    Ctx c = {{0x1000}};
    _ZN2nn2os23SignalConditionVariableEPNS0_21ConditionVariableTypeE(&c);
    return NULL;
}
static int inited;
static void reset(void) {   /* (between rounds both threads are joined: the objects are destroyed before they are made again) */
    if (inited) {
        pthread_mutex_destroy(&cvo.lk), pthread_cond_destroy(&cvo.cv), pthread_mutex_destroy(&mo.guest);
        pthread_mutex_destroy(&mo.lk), pthread_cond_destroy(&mo.cv);
    }
    inited = 1;
    memset(&cvo, 0, sizeof cvo), memset(&mo, 0, sizeof mo);
    cvo.key = 0x1000, mo.key = 0x2000;
    pthread_mutex_init(&cvo.lk, NULL), pthread_cond_init(&cvo.cv, NULL), pthread_mutex_init(&mo.guest, NULL);
    pthread_mutex_init(&mo.lk, NULL), pthread_cond_init(&mo.cv, NULL);
    __atomic_store_n(&done, 0, __ATOMIC_SEQ_CST), __atomic_store_n(&in_window, 0, __ATOMIC_SEQ_CST);
    signalled_result = -1;
}
/* one round of the window: 1 if the waiter woke by the signal within 2 s (timed: reported a signal, not its timeout) */
static int window_round(int t) {
    reset();
    timed = t, hook_on = 1;
    pthread_t a, b;
    pthread_create(&a, NULL, waiter, NULL), pthread_create(&b, NULL, signaller, NULL);
    pthread_join(b, NULL);
    const int64_t until = hos_now_ns() + 2000000000ll;
    while (!__atomic_load_n(&done, __ATOMIC_SEQ_CST) && hos_now_ns() < until) sleep_ms(1);
    if (!__atomic_load_n(&done, __ATOMIC_SEQ_CST)) return 0;   /* (lost: the waiter sleeps on; the process exits with it) */
    pthread_join(a, NULL);
    return !t || signalled_result == 1;
}
/* the usual case: the signal made under the guest mutex, 20,000 hand-offs */
static volatile int flag, rounds_done;
static void *owned_waiter(void *p) {
    (void)p;
    for (int i = 0; i < 20000; i++) {
        pthread_mutex_lock(&mo.guest);
        mo.count = 1;
        while (!flag) {
            Ctx c = {{0x1000, 0x2000}};
            _ZN2nn2os21WaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeE(&c);
        }
        flag = 0;
        pthread_mutex_unlock(&mo.guest);
        __atomic_store_n(&rounds_done, i + 1, __ATOMIC_SEQ_CST);
    }
    return NULL;
}
static int owned_rounds(void) {
    reset();
    hook_on = 0, flag = 0;
    __atomic_store_n(&rounds_done, 0, __ATOMIC_SEQ_CST);
    pthread_t a;
    pthread_create(&a, NULL, owned_waiter, NULL);
    for (int i = 0; i < 20000; i++) {
        const int64_t until = hos_now_ns() + 5000000000ll;
        for (;;) {
            pthread_mutex_lock(&mo.guest);
            const int free_slot = !flag && __atomic_load_n(&rounds_done, __ATOMIC_SEQ_CST) == i;
            if (free_slot) {
                flag = 1;
                Ctx c = {{0x1000}};
                _ZN2nn2os23SignalConditionVariableEPNS0_21ConditionVariableTypeE(&c);
            }
            pthread_mutex_unlock(&mo.guest);
            if (free_slot) break;
            if (hos_now_ns() > until) return i;   /* (stalled) */
        }
    }
    const int64_t until = hos_now_ns() + 5000000000ll;
    while (__atomic_load_n(&rounds_done, __ATOMIC_SEQ_CST) < 20000 && hos_now_ns() < until) sleep_ms(1);
    const int n = __atomic_load_n(&rounds_done, __ATOMIC_SEQ_CST);
    if (n < 20000) return n;
    pthread_join(a, NULL);
    return 20000;
}

int fixture_main(int argc, char **argv) {
    (void)argc, (void)argv;
    for (int i = 0; i < 8; i++) CHECK(window_round(0));   /* (WaitConditionVariable) */
    for (int i = 0; i < 8; i++) CHECK(window_round(1));   /* (TimedWaitConditionVariable) */
    CHECK(owned_rounds() == 20000);
    return 0;
}

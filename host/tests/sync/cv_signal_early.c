/* SignalConditionVariable (host/nn_os_sync.c) with no waiter returns at once, with one it signals as before: the real
   helpers over stubs that count lock pairs and wakes, through a wait's steps. fixture_main(always): the expected
   HOS_CV_SIGNAL_ALWAYS. */
#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "longshot_env.h"   /* (env_on: the switches' one rule) */
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
typedef struct { int held; } SRWLOCK;
typedef struct { int x; } CONDITION_VARIABLE;
static int locks, wakes;
static void AcquireSRWLockExclusive(SRWLOCK *l) { CHECK(!l->held); l->held = 1; locks++; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { CHECK(l->held); l->held = 0; }
static void WakeConditionVariable(CONDITION_VARIABLE *cv) { (void)cv; wakes++; }
static void WakeAllConditionVariable(CONDITION_VARIABLE *cv) { (void)cv; }   /* (cv_leave's, for an earlier life's waiter) */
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
} Obj;
static Obj cvo, mo, mo2;
enum { K_COND = 2 };
static Obj *obj(uint64_t key, int kind) { (void)kind; cvo.key = key; return &cvo; }
static int watched_cv(uint64_t cv) { (void)cv; return 0; }
static uint64_t watch_mutex(void) { return 0; }
typedef struct { uint64_t x[8]; } Ctx;
static void watch_log(const char *w, uint64_t m, uint64_t cv, Ctx *c, Obj *o) { (void)w, (void)m, (void)cv, (void)c, (void)o; }
enum { HOS_CHAIN_WAIT = 1, HOS_CHAIN_WOKE, HOS_CHAIN_SIGNAL };
#define HOS_CHAIN(kind, key) ((void)(kind), (void)(key))   /* (HOS_CHAIN off: host/hos.h) */
#define ARG(i) (c->x[i])
#define HLE(name) static void name(Ctx *c)

#include "cut/cve_funcs.inc"
#include "cut/cve_signal.inc"

/* one signal: whether it took the lock and made a wake call (both or neither) */
static int signal_once(void) {
    const int l = locks, w = wakes;
    const uint64_t g = cvo.gen;
    Ctx c = {{0x1000}};
    _ZN2nn2os23SignalConditionVariableEPNS0_21ConditionVariableTypeE(&c);
    const int took = locks != l;
    CHECK(took == (wakes != w) && took == (cvo.gen != g));
    return took;
}

int fixture_main(int argc, char **argv) {
    CHECK(argc == 2);
    const int always = atoi(argv[1]);   /* (HOS_CV_SIGNAL_ALWAYS set by the caller) */
    /* nobody waits: a signal returns at once */
    CHECK(signal_once() == always);
    /* a waiter in (as WaitConditionVariable does under cv->lk, before it gives the mutex back): the signal is made, and
       reserves the mutex for it */
    uint64_t g = cvo.gen, g2;
    cv_count_in(&cvo), cv_enter(&cvo, &mo);
    CHECK(signal_once() == 1 && mo.reserved == 1);
    /* woken and not yet out: still counted, so another signal is made (and reserves nothing more: one waiter) */
    CHECK(signal_once() == 1 && mo.reserved == 1);
    CHECK(cv_leave(&cvo, &mo, g, cvo.life) == 1);   /* (out, owed the mutex) */
    mo.reserved--;   /* (as mutex_take_owed does once it has the mutex) */
    /* the last one out: back to returning at once */
    CHECK(signal_once() == always);
    /* two waiters with different mutexes, one leaves: the other is still signalled */
    g = cvo.gen, cv_count_in(&cvo), cv_enter(&cvo, &mo);
    g2 = cvo.gen, cv_count_in(&cvo), cv_enter(&cvo, &mo2);
    CHECK(cvo.cv_mixed);
    CHECK(cv_leave(&cvo, &mo, g, cvo.life) == 0);
    CHECK(signal_once() == 1);
    CHECK(cv_leave(&cvo, &mo2, g2, cvo.life) == 0);
    CHECK(signal_once() == always);
    CHECK(cvo.cv_waiting == 0 && cvo.cv_in == 0 && cvo.cv_owed == 0 && !cvo.lk.held);
    return 0;
}

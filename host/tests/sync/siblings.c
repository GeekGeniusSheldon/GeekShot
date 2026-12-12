/* Broadcast and the timed/try semaphore acquires on the HLE's objects (host/nn_os_sync.c), not the guest SDK's words:
   a broadcast owes every waiter in its mutex (at most 8), only to waiters in when it was made, the oldest first; an
   earlier life's waiter takes none and passes its wake on; a timed acquire takes a release inside its timeout.
   argv[1]: what handoff_on gives under the run's HOS_NO_HANDOFF; the scenarios run with the hand-off on and off. */
#define _CRT_SECURE_NO_WARNINGS
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "longshot_env.h"   /* (env_on: the switches' one rule) */
#include "c_check.h"
static int ls_handoff_force = -1;
typedef struct { int held; } SRWLOCK;
typedef struct { int x; } CONDITION_VARIABLE;
static int wakes, wakealls;
static void AcquireSRWLockExclusive(SRWLOCK *l) { CHECK(!l->held); l->held = 1; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { CHECK(l->held); l->held = 0; }
static void WakeConditionVariable(CONDITION_VARIABLE *cv) { (void)cv; wakes++; }
static void WakeAllConditionVariable(CONDITION_VARIABLE *cv) { (void)cv; wakealls++; }
typedef struct Obj {
    uint64_t key;
    SRWLOCK lk;
    CONDITION_VARIABLE cv;
    unsigned life;
    uint64_t gen;   /* (from here on: what obj_lookup clears, remake) */
    int cv_waiting, cv_in, cv_owed, cv_mixed;
    struct Obj *cv_mutex, *cv_owed_mutex[8];
    uint64_t cv_owed_gen[8];
    int sem;
    int reserved;
} Obj;
static Obj cvo, so, mo, mo2;
enum { K_COND = 2, K_SEMA = 4 };
static Obj *obj(uint64_t key, int kind) { Obj *o = kind == K_COND ? &cvo : &so; o->key = key; return o; }
static int watched_cv(uint64_t cv) { (void)cv; return 0; }
static uint64_t watch_mutex(void) { return 0; }
typedef struct { uint64_t x[8]; } Ctx;
static void watch_log(const char *w, uint64_t m, uint64_t cv, Ctx *c, Obj *o) { (void)w, (void)m, (void)cv, (void)c, (void)o; }
enum { HOS_CHAIN_WAIT = 1, HOS_CHAIN_WOKE, HOS_CHAIN_SIGNAL };
#define HOS_CHAIN(kind, key) ((void)(kind), (void)(key))   /* (HOS_CHAIN off: host/hos.h) */
static int hos_chain_on, chain_notes;
static void hos_chain_note(int kind, uint64_t key, uint64_t lr) { (void)kind, (void)key, (void)lr; chain_notes++; }
#define ARG(i) (c->x[i])
#define HLE(name) static void name(Ctx *c)
/* a fake clock: each wait sleeps 1 ms (or less, to its deadline); a release can be due at a time */
static int64_t now_ns = 1000000000, release_at;
static int waits;
static int64_t hos_now_ns(void) { return now_ns; }
static int wait_until(Obj *o, int64_t deadline) {   /* (host/nn_os_sync.c's: 0 on timeout) */
    CHECK(o->lk.held && deadline);
    if (++waits >= 100000) { fprintf(stderr, "FAIL: a wait without end\n"); exit(1); }
    const int64_t left = deadline - now_ns;
    if (left <= 0) return 0;
    now_ns += left < 1000000 ? left : 1000000;
    if (release_at && now_ns >= release_at) { o->sem++; release_at = 0; }
    return 1;
}

#include "cut/siblings_funcs.inc"

static void broadcast(void) {
    const int a = wakealls, w = wakes;
    const uint64_t g = cvo.gen;
    Ctx c = {{0x1000}};
    _ZN2nn2os26BroadcastConditionVariableEPNS0_21ConditionVariableTypeE(&c);
    CHECK(cvo.gen == g + 1 && wakealls == a + 1 && wakes == w && !cvo.lk.held);
}
/* a waiter in, as WaitConditionVariable does: counted in before cv->lk, then in under it; its ticket is the generation
   it read there (what it hands cv_leave) */
static uint64_t enter(Obj *m) {
    cv_count_in(&cvo);
    const uint64_t g = cvo.gen;
    cv_enter(&cvo, m);
    return g;
}
/* one waiter out: whether it was owed its mutex (an owed one takes it, as mutex_take_owed does) */
static int leave(Obj *m, uint64_t g) {
    const int owed = cv_leave(&cvo, m, g, cvo.life);
    if (owed) m->reserved--;
    return owed;
}
/* n waiters in on m, their tickets in g */
static void enter_n(Obj *m, uint64_t *g, int n) { for (int i = 0; i < n; i++) g[i] = enter(m); }
/* all out, in order: how many were owed their mutex; nothing is left owed */
static int leave_all(Obj *m, const uint64_t *g, int n) {
    int owed = 0;
    for (int i = 0; i < n; i++) owed += leave(m, g[i]);
    CHECK(cvo.cv_waiting == 0 && cvo.cv_in == 0);
    CHECK(cvo.cv_owed == 0 && m->reserved == 0);
    return owed;
}
/* made again in place, as obj_lookup does: the condition variable's fields cleared, its life counted */
static void remake(void) { memset(&cvo.gen, 0, sizeof cvo - offsetof(Obj, gen)); cvo.life++; }
/* the thread that holds the mutex waits with a zero timeout after its signal: in, and at once out (TimedWait's timeout) */
static int late_timeout(Obj *m) { return leave(m, enter(m)); }
static int acquire(int sem, int64_t ns, int64_t release_after) {
    so.sem = sem;
    waits = 0;
    release_at = release_after ? now_ns + release_after : 0;
    const int ok = sema_acquire_for(&so, ns);
    CHECK(!so.lk.held);
    return ok;
}

static void scenario(const int handoff) {
    uint64_t g[10];
    /* Broadcast with nobody waiting: the generation moves, nothing is owed */
    broadcast();
    CHECK(mo.reserved == 0);
    /* whose hand-off (review 1752): A waits; B, holding the mutex, broadcasts, then waits with a zero timeout. B times
       out and leaves first, before A runs: B is owed nothing (it relocks behind A), A keeps its hand-off */
    g[0] = enter(&mo);
    broadcast();
    CHECK(late_timeout(&mo) == 0);
    CHECK(mo.reserved == (handoff ? 1 : 0) && cvo.cv_owed == (handoff ? 1 : 0));
    CHECK(leave(&mo, g[0]) == handoff);
    CHECK(cvo.cv_owed == 0 && mo.reserved == 0 && cvo.cv_in == 0 && cvo.cv_waiting == 0);
    /* twice (sol, round 3): C and D wait; B broadcasts and times out twice: neither is B's, C and D each keep one */
    enter_n(&mo, g, 2);
    broadcast();
    CHECK(late_timeout(&mo) == 0 && late_timeout(&mo) == 0);
    CHECK(mo.reserved == (handoff ? 2 : 0));
    CHECK(leave_all(&mo, g, 2) == (handoff ? 2 : 0));
    /* a Signal's the same (#156: one waiter; the signaller's own zero-timeout wait does not take it) */
    g[0] = enter(&mo);
    cv_reserve(&cvo);
    cvo.gen++;   /* (Signal: reserve, then move the generation, under cv->lk) */
    CHECK(late_timeout(&mo) == 0);
    CHECK(leave_all(&mo, g, 1) == (handoff ? 1 : 0));
    /* three waiters on one mutex: all wake and all are owed it */
    enter_n(&mo, g, 3);
    broadcast();
    CHECK(mo.reserved == (handoff ? 3 : 0));
    CHECK(leave_all(&mo, g, 3) == (handoff ? 3 : 0));
    /* one owed by an earlier signal, two more in: the broadcast owes only the two */
    g[0] = enter(&mo);
    if (handoff) cv_reserve(&cvo);
    enter_n(&mo, g + 1, 2);
    broadcast();
    CHECK(mo.reserved == (handoff ? 3 : 0));
    CHECK(leave_all(&mo, g, 3) == (handoff ? 3 : 0));
    /* ten waiters: at most 8 owed (cv_reserve's limit), the others lock as anyone does */
    enter_n(&mo, g, 10);
    broadcast();
    CHECK(mo.reserved == (handoff ? 8 : 0));
    CHECK(leave_all(&mo, g, 10) == (handoff ? 8 : 0));
    /* waiters with different mutexes: no hand-off */
    g[0] = enter(&mo);
    g[1] = enter(&mo2);
    broadcast();
    CHECK(mo.reserved == 0 && mo2.reserved == 0);
    CHECK(leave(&mo, g[0]) == 0 && leave(&mo2, g[1]) == 0);
    CHECK(cvo.cv_waiting == 0 && cvo.cv_owed == 0);
    /* a waiter that came in between two broadcasts: A in, a broadcast (A's), E in, a broadcast (one more: E's). The late
       zero-timeout waiter takes neither; A leaves and takes the older, E still finds the newer */
    g[0] = enter(&mo);
    broadcast();
    g[1] = enter(&mo);
    broadcast();
    CHECK(mo.reserved == (handoff ? 2 : 0));
    CHECK(late_timeout(&mo) == 0);
    CHECK(leave(&mo, g[0]) == handoff);
    CHECK(leave(&mo, g[1]) == handoff);
    CHECK(cvo.cv_owed == 0 && mo.reserved == 0 && cvo.cv_in == 0);
    /* the other order: E leaves first and takes the newer (the older is not its), then A the older */
    g[0] = enter(&mo);
    broadcast();
    g[1] = enter(&mo);
    broadcast();
    CHECK(leave(&mo, g[1]) == handoff && leave(&mo, g[0]) == handoff);
    CHECK(cvo.cv_owed == 0 && mo.reserved == 0);
    /* one waiter in and one only counted in (between cv_count_in and cv_enter, #156): only the one in is owed, and the
       other, in after the broadcast, does not take it even when it leaves first */
    g[0] = enter(&mo);
    cv_count_in(&cvo);
    broadcast();
    CHECK(mo.reserved == (handoff ? 1 : 0) && cvo.cv_owed == (handoff ? 1 : 0));
    g[1] = cvo.gen;
    cv_enter(&cvo, &mo);
    CHECK(leave(&mo, g[1]) == 0);
    CHECK(leave_all(&mo, g, 1) == (handoff ? 1 : 0));

    /* made again with nothing in: a new waiter and a new broadcast hand off as before, and a zero-timeout waiter after
       it takes nothing */
    g[0] = enter(&mo);
    broadcast();
    CHECK(leave_all(&mo, g, 1) == (handoff ? 1 : 0));
    CHECK(cvo.gen > 0);
    remake();
    g[0] = enter(&mo);
    CHECK(g[0] == 0);
    broadcast();
    CHECK(late_timeout(&mo) == 0);
    CHECK(leave_all(&mo, g, 1) == (handoff ? 1 : 0));
    /* made again with a waiter still in (a misuse): the one from before (its life an earlier one) takes no hand-off
       made for the waiter that came after, wakes all (the wake it came out at may have been that waiter's), and is not
       counted out of the new counts */
    g[0] = enter(&mo);
    CHECK(g[0] > 0);   /* (held to it, it could take no reservation of the new life: gen starts at 0 again) */
    const unsigned old_life = cvo.life;
    remake();
    g[1] = enter(&mo);
    broadcast();
    CHECK(mo.reserved == (handoff ? 1 : 0));
    const int a0 = wakealls;
    const int stale_owed = cv_leave(&cvo, &mo, g[0], old_life);
    CHECK(stale_owed == 0 && cvo.cv_in == 1 && cvo.cv_waiting == 1 && cvo.cv_owed == handoff);
    CHECK(wakealls == a0 + handoff);
    CHECK(leave_all(&mo, g + 1, 1) == handoff);
    /* two reservations on its mutex: the old-life waiter takes neither; the waiter that came in between the two
       broadcasts takes the newer (the only one it may), the other the older */
    g[0] = enter(&mo);
    const unsigned older_life = cvo.life;
    remake();
    g[1] = enter(&mo);
    broadcast();
    g[2] = enter(&mo);
    broadcast();
    CHECK(mo.reserved == (handoff ? 2 : 0));
    const int a1 = wakealls;
    CHECK(cv_leave(&cvo, &mo, g[0], older_life) == 0 && wakealls == a1 + handoff);
    CHECK(leave(&mo, g[2]) == handoff);
    CHECK(leave(&mo, g[1]) == handoff && mo.reserved == 0 && cvo.cv_owed == 0 && cvo.cv_in == 0);

    /* semaphore: a count there is taken at once */
    CHECK(acquire(2, 0, 0) == 1 && so.sem == 1 && waits == 0);
    CHECK(acquire(1, 5000000, 0) == 1 && so.sem == 0 && waits == 0);
    /* none there, zero or negative timeout: fails without waiting */
    CHECK(acquire(0, 0, 0) == 0 && so.sem == 0 && waits <= 1);
    CHECK(acquire(0, -5, 0) == 0 && so.sem == 0 && waits <= 1);
    /* a release 3 ms into a 10 ms wait: taken, before the deadline */
    int64_t t0 = now_ns;
    CHECK(acquire(0, 10000000, 3000000) == 1 && so.sem == 0 && now_ns - t0 < 10000000);
    /* no release: the deadline ends it */
    t0 = now_ns;
    CHECK(acquire(0, 10000000, 0) == 0 && so.sem == 0 && now_ns - t0 >= 10000000);
    /* a release after the deadline is not taken */
    CHECK(acquire(0, 2000000, 5000000) == 0 && so.sem == 0);
    /* a huge timeout (the deadline must not wrap): a release 3 ms in is taken */
    CHECK(acquire(0, INT64_MAX, 3000000) == 1 && so.sem == 0);
    /* HOS_CHAIN on: a wait is noted (in and out), an acquire that does not wait is not */
    hos_chain_on = 1;
    CHECK(acquire(1, 5000000, 0) == 1 && chain_notes == 0);
    CHECK(acquire(0, 5000000, 1000000) == 1 && chain_notes == 2);
    hos_chain_on = 0;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    CHECK(handoff_on() == atoi(argv[1]));   /* (HOS_NO_HANDOFF as the run sets it) */
    for (ls_handoff_force = 1; ls_handoff_force >= 0; ls_handoff_force--) {
        memset(&cvo, 0, sizeof cvo), memset(&so, 0, sizeof so), memset(&mo, 0, sizeof mo), memset(&mo2, 0, sizeof mo2);
        wakes = wakealls = chain_notes = 0;
        scenario(ls_handoff_force);
    }
    return LS_DONE();
}

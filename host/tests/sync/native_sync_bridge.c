/* native_sync_bridge.cpp's fixture: host/nn_os_sync.c itself, whole (the cut nsb_sync, or nsb_sync_none for a build
   with no native objects in it), with the host around it stood in for here, linked with game/crates/hos-sync's library.
   Every step goes through the entry points the game and the host call (imp_<nn::os function>, hos_event_signal); the
   fixture reads nn_os_sync.c's own state (mw_waiting, its table) only to know when a thread is asleep and which side has
   an object. Windows only: the file is compiled against Win32's own locks and threads.

   fixture_main switch             two events initialized, then "native <0|1>" (which way HOS_NATIVE_SYNC_FAST went for
                                   this environment), and ends
   fixture_main startup_reuse <0|1> a fresh process's queue, multi-wait and event reuse at one address
   fixture_main run <0|1>          the scenarios; the argument is the way the run must have gone */
#include "gpu/vk/compat/longshot_env.h"   /* (env_on, the switches' rule: ahead of everything, as -include had it) */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* (every wake of WaitAny's condition variable is counted: poke_multiwait's is the only one;
   SRWLOCK ops are wrapped so contention and interleaving tests run deterministically without sleeps) */
static void test_wake_all(CONDITION_VARIABLE *cv);
static void test_acquire_srw(SRWLOCK *lk);
static void test_acquire_srw_shared(SRWLOCK *lk);
static BOOLEAN test_try_acquire_srw(SRWLOCK *lk);
#define WakeAllConditionVariable(cv) test_wake_all(cv)
#define AcquireSRWLockExclusive(lk) test_acquire_srw(lk)
#define AcquireSRWLockShared(lk) test_acquire_srw_shared(lk)
#define TryAcquireSRWLockExclusive(lk) test_try_acquire_srw(lk)
#ifdef NSB_NOT_BUILT
#include "cut/nsb_sync_none.inc"
#else
#include "cut/nsb_sync.inc"
#endif
#undef TryAcquireSRWLockExclusive
#undef AcquireSRWLockShared
#undef AcquireSRWLockExclusive
#undef WakeAllConditionVariable

#define FAIL(...) do { fprintf(stderr, "FAIL: " __VA_ARGS__); fputc('\n', stderr); exit(1); } while (0)
#define CHECK(cond, ...) do { if (!(cond)) FAIL(__VA_ARGS__); } while (0)

/* ---- the host, stood in for ------------------------------------------------------------------------------------ */
static volatile int pokes;        /* wakes of mw_cv */
static volatile int mw_sleeps;    /* WaitAny's sleeps */
static volatile int mw_no_poll;   /* 1: a WaitAny's sleep ends only when it is woken, never at its 5 ms look */
static struct { SRWLOCK *volatile watch; volatile int held, release, trylock_fails; } lk_contend;
static _Thread_local uint64_t on_mw_lock_finalize_key;
static void test_wake_all(CONDITION_VARIABLE *cv) {
    if (cv == &mw_cv) __atomic_add_fetch(&pokes, 1, __ATOMIC_SEQ_CST);
    WakeAllConditionVariable(cv);
}
static void test_acquire_srw(SRWLOCK *lk) {
    if (lk == &mw_lock && on_mw_lock_finalize_key) {
        const uint64_t key = on_mw_lock_finalize_key;
        on_mw_lock_finalize_key = 0;
        drop(key);
    }
    AcquireSRWLockExclusive(lk);
}
static struct { Obj *q; volatile int waiting, done, res; } tbl_probe;
static void test_acquire_srw_shared(SRWLOCK *lk) {
    if (lk == &table_lock && __atomic_load_n(&tbl_probe.q, __ATOMIC_SEQ_CST))
        __atomic_store_n(&tbl_probe.waiting, 1, __ATOMIC_SEQ_CST);
    AcquireSRWLockShared(lk);
}
static BOOLEAN test_try_acquire_srw(SRWLOCK *lk) {
    const BOOLEAN ok = TryAcquireSRWLockExclusive(lk);
    if (!ok && lk == __atomic_load_n(&lk_contend.watch, __ATOMIC_SEQ_CST)) {
        __atomic_add_fetch(&lk_contend.trylock_fails, 1, __ATOMIC_SEQ_CST);
        __atomic_store_n(&lk_contend.release, 1, __ATOMIC_SEQ_CST);
    }
    return ok;
}
/* (WaitAny looks at its holders again every 5 ms whether it was woken or not. With mw_no_poll its sleep has no end
   of its own, so a WaitAny that returns was notified, and the count of wakes is exact: no look of its own finds the
   object changed just before the signal reads whether a WaitAny waits) */
int hos_cv_sleep(void *cv, void *lk, unsigned ms) {
    if (cv == (void *)&mw_cv) {
        __atomic_add_fetch(&mw_sleeps, 1, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&mw_no_poll, __ATOMIC_SEQ_CST)) ms = INFINITE;
    }
    return SleepConditionVariableSRW((CONDITION_VARIABLE *)cv, (SRWLOCK *)lk, ms, 0);
}
volatile int hos_chain_on;
void hos_chain_note(int kind, uint64_t key, uint64_t lr) { (void)kind, (void)key, (void)lr; }
int hos_hle_stats;
void hos_hle_counted(HleCount *h, void (*fn)(Ctx *c), Ctx *c) { (void)h; fn(c); }
void hos_fatal(Ctx *c, const char *fmt, ...) { (void)c; FAIL("hos_fatal: %s", fmt); }
static char last_log[256];   /* (the last line logged) */
void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
    printf("log: %s\n", last_log);
}
int64_t hos_now_ns(void) {
    LARGE_INTEGER ticks, rate;
    QueryPerformanceCounter(&ticks), QueryPerformanceFrequency(&rate);
    return (int64_t)(ticks.QuadPart / rate.QuadPart * 1000000000ll + ticks.QuadPart % rate.QuadPart * 1000000000ll / rate.QuadPart);
}
void hos_sleep_ns(int64_t ns) { Sleep((DWORD)(ns / 1000000)); }
int64_t hos_spin_ns(void) { return 0; }
static _Thread_local char self_byte;
HosThread *hos_self(void) { return (HosThread *)&self_byte; }
const char *hos_thread_name(HosThread *t) { (void)t; return "fixture"; }
void hos_thread_name_copy(HosThread *t, char *out, size_t cap) { (void)t; snprintf(out, cap, "fixture"); }
/* (the live threads are the ones that call: any other number is no thread's) */
int hos_thread_name_live(const HosThread *t, char *out, size_t cap) {
    if (t != hos_self()) return 0;
    snprintf(out, cap, "fixture");
    return 1;
}
void hos_vcore_checkpoint(void) {}
int hos_vcore_away(void) { return 0; }
void hos_vcore_back(void) {}
int hos_vcore_has_waiter(void) { return 0; }
int nvn_detached_take_present_wait(void) { return 0; }
void nvn_detached_present_wait(const int *length, SRWLOCK *queue_lock, const unsigned *life) { (void)length, (void)queue_lock, (void)life; }
void nvn_detached_present_received(SRWLOCK *queue_lock, unsigned instance) { (void)queue_lock, (void)instance; }
/* (HOS_WRITTEN: the page marks. The last word marked and how many marks) */
static const void *volatile marked_at;
static volatile int marks;
void hos_mark_written(const void *p, size_t n) {
    (void)n;
    __atomic_store_n(&marked_at, p, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&marks, 1, __ATOMIC_SEQ_CST);
}

/* ---- guest memory: 64 KiB at the heap's first address, where the objects of the scenarios are ------------------- */
#define GUEST HOS_HEAP_BASE
static void guest_map(void) {
    void *at = GP(GUEST);
    CHECK(VirtualAlloc(at, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == at,
          "the guest window's address %p is not free in this process", at);
}

/* ---- the calls, as the game makes them ------------------------------------------------------------------------- */
#define OS(sym) imp__ZN2nn2os##sym
static uint64_t call(void (*f)(Ctx *), uint64_t a, uint64_t b, uint64_t d) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = a, c.x[1] = b, c.x[2] = d, c.x[30] = 0x7100001234;
    f(&c);
    return c.x[0];
}
#define InitializeEvent OS(15InitializeEventEPNS0_9EventTypeEbNS0_14EventClearModeE)
#define FinalizeEvent OS(13FinalizeEventEPNS0_9EventTypeE)
#define SignalEvent OS(11SignalEventEPNS0_9EventTypeE)
#define ClearEvent OS(10ClearEventEPNS0_9EventTypeE)
#define TryWaitEvent OS(12TryWaitEventEPNS0_9EventTypeE)
#define InitializeSemaphore OS(19InitializeSemaphoreEPNS0_13SemaphoreTypeEii)
#define ReleaseSemaphore OS(16ReleaseSemaphoreEPNS0_13SemaphoreTypeEi)
#define TryAcquireSemaphore OS(19TryAcquireSemaphoreEPNS0_13SemaphoreTypeE)
#define InitializeMultiWait OS(19InitializeMultiWaitEPNS0_13MultiWaitTypeE)
#define FinalizeMultiWait OS(17FinalizeMultiWaitEPNS0_13MultiWaitTypeE)
#define HolderOfEvent OS(25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_9EventTypeE)
#define HolderOfSemaphore OS(25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_13SemaphoreTypeE)
#define HolderOfQueue OS(25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_16MessageQueueTypeENS0_20MessageQueueWaitTypeE)
#define LinkHolder OS(19LinkMultiWaitHolderEPNS0_13MultiWaitTypeEPNS0_19MultiWaitHolderTypeE)
#define UnlinkHolder OS(21UnlinkMultiWaitHolderEPNS0_19MultiWaitHolderTypeE)
#define UnlinkAllHolder OS(24UnlinkAllMultiWaitHolderEPNS0_13MultiWaitTypeE)
#define MoveAllHolder OS(22MoveAllMultiWaitHolderEPNS0_13MultiWaitTypeES2_)
#define WaitAny OS(7WaitAnyEPNS0_13MultiWaitTypeE)
#define TimedWaitAny OS(12TimedWaitAnyEPNS0_13MultiWaitTypeENS_8TimeSpanE)
#define TryWaitAny OS(10TryWaitAnyEPNS0_13MultiWaitTypeE)
#define InitializeMessageQueue OS(22InitializeMessageQueueEPNS0_16MessageQueueTypeEPmm)
#define FinalizeMessageQueue OS(20FinalizeMessageQueueEPNS0_16MessageQueueTypeE)
#define SendMessageQueue OS(16SendMessageQueueEPNS0_16MessageQueueTypeEm)
#define TryReceiveMessageQueue OS(22TryReceiveMessageQueueEPmPNS0_16MessageQueueTypeE)
#define InitializeMutex OS(15InitializeMutexEPNS0_9MutexTypeEbi)
#define LockMutex OS(9LockMutexEPNS0_9MutexTypeE)
#define UnlockMutex OS(11UnlockMutexEPNS0_9MutexTypeE)

static void until(volatile int *flag, int at_least, const char *what) {
    const int64_t end = hos_now_ns() + 5000000000ll;
    while (__atomic_load_n(flag, __ATOMIC_SEQ_CST) < at_least) {
        CHECK(hos_now_ns() < end, "still waiting after 5 s: %s", what);
        Sleep(1);
    }
}
/* (nn_os_sync.c's own table's live object at key, or NULL: with the native objects on, it has none of the five kinds.
   An object's memory stays for the run: one that was live is read after it died) */
static Obj *c_side_obj(uint64_t key) {
    AcquireSRWLockExclusive(&table_lock);
    Obj *const o = find_locked(key);
    ReleaseSRWLockExclusive(&table_lock);
    return o;
}
static int c_side_has(uint64_t key) { return c_side_obj(key) != NULL; }

/* ---- WaitAny over an event holder and a semaphore holder -------------------------------------------------------- */
#define MW (GUEST + 0x100)
#define H_AUTO (GUEST + 0x200)
#define H_SEM (GUEST + 0x300)
#define H_MANUAL (GUEST + 0x400)
#define E_AUTO (GUEST + 0x1000)
#define E_MANUAL (GUEST + 0x1100)
#define E_UNWATCHED (GUEST + 0x1200)
#define SEM (GUEST + 0x1300)
static HANDLE thread(LPTHREAD_START_ROUTINE f) {
    HANDLE t = CreateThread(NULL, 0, f, NULL, 0, NULL);
    CHECK(t != NULL, "no thread");
    return t;
}
static void joined(HANDLE t) {
    CHECK(WaitForSingleObject(t, 5000) == WAIT_OBJECT_0, "a thread did not end");
    CloseHandle(t);
}
static struct { uint64_t timeout; volatile int done; uint64_t found; } waiter;
static DWORD WINAPI wait_any_thread(void *arg) {
    (void)arg;
    waiter.found = waiter.timeout ? call(TimedWaitAny, MW, waiter.timeout, 0) : call(WaitAny, MW, 0, 0);
    __atomic_store_n(&waiter.done, 1, __ATOMIC_SEQ_CST);
    return 0;
}
/* A thread in WaitAny (timeout 0: untimed) with nothing ready, asleep with no end of its own (mw_no_poll): it holds
   WaitAny's lock from its look to its sleep, and a signal's notification takes that lock, so one made from here on
   finds it asleep */
static HANDLE wait_any_asleep(uint64_t timeout) {
    memset(&waiter, 0, sizeof waiter);
    waiter.timeout = timeout;
    __atomic_store_n(&mw_no_poll, 1, __ATOMIC_SEQ_CST);
    const int slept = __atomic_load_n(&mw_sleeps, __ATOMIC_SEQ_CST);
    HANDLE t = thread(wait_any_thread);
    until(&mw_sleeps, slept + 1, "WaitAny asleep (one that returned at once, with nothing ready, never sleeps)");
    CHECK(!__atomic_load_n(&waiter.done, __ATOMIC_SEQ_CST) && __atomic_load_n(&mw_waiting, __ATOMIC_SEQ_CST) == 1,
          "WaitAny returned with nothing ready (timeout %#llx)", (unsigned long long)timeout);
    return t;
}
static uint64_t wait_any_ended(HANDLE t) {
    until(&waiter.done, 1, "WaitAny to return after its holder's object changed: it was not notified, or its look found nothing");
    joined(t);
    __atomic_store_n(&mw_no_poll, 0, __ATOMIC_SEQ_CST);
    return waiter.found;
}
static void multiwait(int native) {
    call(InitializeEvent, E_AUTO, 0, 1);       /* (EventClearMode_AutoClear) */
    call(InitializeEvent, E_MANUAL, 0, 0);
    call(InitializeEvent, E_UNWATCHED, 0, 0);
    call(InitializeSemaphore, SEM, 0, 4);
    call(InitializeMultiWait, MW, 0, 0);
    call(HolderOfEvent, H_AUTO, E_AUTO, 0), call(HolderOfSemaphore, H_SEM, SEM, 0), call(HolderOfEvent, H_MANUAL, E_MANUAL, 0);
    call(LinkHolder, MW, H_AUTO, 0), call(LinkHolder, MW, H_SEM, 0), call(LinkHolder, MW, H_MANUAL, 0);
    /* (each kind's objects on one side: the events and the semaphore the Rust's when the switch is on, the multi-wait
       and its holders nn_os_sync.c's either way) */
    CHECK(c_side_has(E_AUTO) == !native && c_side_has(SEM) == !native, "an event or a semaphore on the wrong side");
    CHECK(c_side_has(MW) && c_side_has(H_AUTO), "the multi-wait and its holders are nn_os_sync.c's");
    CHECK(call(TryWaitAny, MW, 0, 0) == 0, "TryWaitAny found a holder ready when none was");
    const int64_t t0 = hos_now_ns();
    CHECK(call(TimedWaitAny, MW, 20000000, 0) == 0, "a timed WaitAny found a holder ready when none was");
    CHECK(hos_now_ns() - t0 >= 15000000, "a 20 ms WaitAny came back after %lld ns", (long long)(hos_now_ns() - t0));

    /* the event: a timed WaitAny with the longest time there is does not end at once (the time added to the clock
       wrapped to the past), sleeps, and the signal through the HLE notifies it and is consumed by it */
    HANDLE t = wait_any_asleep((uint64_t)INT64_MAX);
    int before = __atomic_load_n(&pokes, __ATOMIC_SEQ_CST);
    call(SignalEvent, E_UNWATCHED, 0, 0);
    CHECK(__atomic_load_n(&pokes, __ATOMIC_SEQ_CST) == before, "an event no holder watches woke WaitAny");
    call(SignalEvent, E_AUTO, 0, 0);
    CHECK(__atomic_load_n(&pokes, __ATOMIC_SEQ_CST) == before + 1, "SignalEvent on a watched event did not notify WaitAny (%d wakes)",
          __atomic_load_n(&pokes, __ATOMIC_SEQ_CST) - before);
    CHECK(wait_any_ended(t) == H_AUTO, "WaitAny returned %#llx, not the signaled event's holder", (unsigned long long)waiter.found);
    CHECK(call(TryWaitEvent, E_AUTO, 0, 0) == 0, "the auto-clear event's signal was not consumed by the WaitAny it ended");
    CHECK(call(TryWaitAny, MW, 0, 0) == 0, "the auto-clear event still ends a WaitAny after one consumed it");
    /* (the host's own signal, hos.h: the same notification) */
    t = wait_any_asleep(0);
    before = __atomic_load_n(&pokes, __ATOMIC_SEQ_CST);
    hos_event_signal(E_AUTO);
    CHECK(__atomic_load_n(&pokes, __ATOMIC_SEQ_CST) == before + 1, "hos_event_signal did not notify WaitAny");
    CHECK(wait_any_ended(t) == H_AUTO, "WaitAny returned %#llx after hos_event_signal", (unsigned long long)waiter.found);
    /* (a signal of an event that is signaled already changes nothing and wakes nobody; one consumed by a wait of
       its own is gone for WaitAny) */
    call(SignalEvent, E_AUTO, 0, 0);
    CHECK(call(TryWaitEvent, E_AUTO, 0, 0) == 1 && call(TryWaitAny, MW, 0, 0) == 0, "TryWaitEvent did not take the signal");

    /* the semaphore: a release notifies, and WaitAny's probe takes nothing from the count */
    t = wait_any_asleep(0);
    before = __atomic_load_n(&pokes, __ATOMIC_SEQ_CST);
    call(ReleaseSemaphore, SEM, 1, 0);
    CHECK(__atomic_load_n(&pokes, __ATOMIC_SEQ_CST) == before + 1, "ReleaseSemaphore did not notify WaitAny");
    CHECK(wait_any_ended(t) == H_SEM, "WaitAny returned %#llx, not the released semaphore's holder", (unsigned long long)waiter.found);
    CHECK(call(TryWaitAny, MW, 0, 0) == H_SEM, "WaitAny's probe took the semaphore's count");
    CHECK(call(TryAcquireSemaphore, SEM, 0, 0) == 1, "the count WaitAny saw was not there to acquire");
    CHECK(call(TryWaitAny, MW, 0, 0) == 0 && call(TryAcquireSemaphore, SEM, 0, 0) == 0, "the semaphore ready with a count of 0");

    /* a manual event stays ready until it is cleared; the first ready holder in link order wins */
    call(SignalEvent, E_MANUAL, 0, 0);
    CHECK(call(TryWaitAny, MW, 0, 0) == H_MANUAL && call(TryWaitAny, MW, 0, 0) == H_MANUAL, "a manual event consumed by WaitAny");
    call(ReleaseSemaphore, SEM, 2, 0);
    CHECK(call(TryWaitAny, MW, 0, 0) == H_SEM, "not the first ready holder in link order");
    call(ClearEvent, E_MANUAL, 0, 0);
    CHECK(call(TryAcquireSemaphore, SEM, 0, 0) == 1 && call(TryAcquireSemaphore, SEM, 0, 0) == 1, "two released, two acquired");
    CHECK(call(TryWaitAny, MW, 0, 0) == 0, "a cleared event or an empty semaphore ends a WaitAny");
    CHECK(__atomic_load_n(&mw_waiting, __ATOMIC_SEQ_CST) == 0, "a WaitAny still counted as waiting");
    puts("ok: WaitAny over an event holder and a semaphore holder: notified by SignalEvent, hos_event_signal and "
         "ReleaseSemaphore, an auto-clear signal consumed once, a semaphore's count left");
}

/* ---- a mutex's guest word: written and its page marked before the lock can sleep --------------------------------- */
#define MUTEX (GUEST + 0x2000)
static struct { volatile int holds, let_go, locked; } mx;
static DWORD WINAPI holder_thread(void *arg) {
    (void)arg;
    call(LockMutex, MUTEX, 0, 0);
    __atomic_store_n(&mx.holds, 1, __ATOMIC_SEQ_CST);
    until(&mx.let_go, 1, "the holder told to unlock");
    call(UnlockMutex, MUTEX, 0, 0);
    return 0;
}
static DWORD WINAPI locker_thread(void *arg) {
    (void)arg;
    call(LockMutex, MUTEX, 0, 0);
    __atomic_store_n(&mx.locked, 1, __ATOMIC_SEQ_CST);
    call(UnlockMutex, MUTEX, 0, 0);
    return 0;
}
static void mutex_word(void) {
    const int mode = mutex_guest_id();
    uint32_t *word = (uint32_t *)GP(MUTEX + MUTEX_GUEST_WORD);
    call(InitializeMutex, MUTEX, 0, 0);
    call(LockMutex, MUTEX, 0, 0);
    call(UnlockMutex, MUTEX, 0, 0);
    if (!mode) {
        CHECK(*word == 0 && marks == 0, "HOS_MUTEX_GUEST_ID=0: the guest MutexType was touched");
        puts("ok: HOS_MUTEX_GUEST_ID=0: the guest MutexType is left alone");
        return;
    }
    const uint32_t id = *word;
    CHECK(id != 0 && marks == 1 && marked_at == (void *)word, "the mutex's number not in its guest word, or its page not marked once (%d)", marks);
    call(LockMutex, MUTEX, 0, 0);
    call(UnlockMutex, MUTEX, 0, 0);
    CHECK(marks == 1 && *word == id, "a word that names its mutex was written again");
    /* a thread holds the mutex; the word is overwritten (the game's bytes); a second thread's lock finds it, writes the
       number back and then waits for the holder: the page must be marked while it waits, not when it has the mutex */
    HANDLE holder = thread(holder_thread);
    until(&mx.holds, 1, "the holder to lock");
    __atomic_store_n(word, 0xdeadbeef, __ATOMIC_SEQ_CST);
    HANDLE locker = thread(locker_thread);
    const int64_t end = hos_now_ns() + 5000000000ll;
    while (__atomic_load_n(&marks, __ATOMIC_SEQ_CST) < 2) {
        CHECK(hos_now_ns() < end, "the guest word's page is not marked while the lock waits for the mutex's owner (word %#x): "
                                  "a capture taken during the wait misses the store", __atomic_load_n(word, __ATOMIC_SEQ_CST));
        Sleep(1);
    }
    CHECK(!__atomic_load_n(&mx.locked, __ATOMIC_SEQ_CST), "the second lock got the mutex beside its holder");
    CHECK(__atomic_load_n(word, __ATOMIC_SEQ_CST) == id && marked_at == (void *)word, "the mark came before the store");
    __atomic_store_n(&mx.let_go, 1, __ATOMIC_SEQ_CST);
    joined(holder), joined(locker);
    CHECK(mx.locked && marks == 2, "the waiter did not get the mutex, or the word was marked again (%d)", marks);
    printf("ok: HOS_MUTEX_GUEST_ID=%d: the mutex's number in its guest word, its page marked at the store, before the lock waits\n", mode);
}

/* ---- an address is one object's, whichever side has its kind ----------------------------------------------------- */
#define REUSED (GUEST + 0x3000)
#define REUSED_LIVE (GUEST + 0x3200)
#define REUSED_SEM (GUEST + 0x3400)
#define TAKEN (GUEST + 0x3600)
#define TAKEN_USED (GUEST + 0x3800)
#define LATE (GUEST + 0x3a00)
#define FINALIZED (GUEST + 0x3c00)
static void address_reuse(void) {
    /* A manual event is left signaled and never finalized (its memory given back as it was). The address is made a
       message queue, which is finalized; then it is used as an event with no Initialize (a static one). On one table
       the queue replaced the event, and the event's first use makes a new one, not signaled. With the native objects
       on, the queue is nn_os_sync.c's and the event the Rust's: the queue made there must end the event here */
    call(InitializeEvent, REUSED, 0, 0);
    call(SignalEvent, REUSED, 0, 0);
    CHECK(call(TryWaitEvent, REUSED, 0, 0) == 1, "a signaled manual event is not ready");
    call(InitializeMessageQueue, REUSED, GUEST + 0x3100, 4);
    call(FinalizeMessageQueue, REUSED, 0, 0);
    CHECK(call(TryWaitEvent, REUSED, 0, 0) == 0,
          "an event left signaled is still signaled after its address was a message queue, made and finalized");
    /* (the queue made is enough, with no Finalize of its own: the event's next use is of a new one) */
    call(InitializeEvent, REUSED_LIVE, 0, 0);
    call(SignalEvent, REUSED_LIVE, 0, 0);
    call(InitializeMessageQueue, REUSED_LIVE, GUEST + 0x3100, 4);
    CHECK(call(TryWaitEvent, REUSED_LIVE, 0, 0) == 0,
          "an event left signaled is still signaled after its address was made a message queue: the queue made at the "
          "address did not end the event there");
    /* (the same with a semaphore's count under a multi-wait: every kind of nn_os_sync.c's own ends what was there) */
    call(InitializeSemaphore, REUSED_SEM, 3, 0);
    call(InitializeMultiWait, REUSED_SEM, 0, 0);
    CHECK(call(TryAcquireSemaphore, REUSED_SEM, 0, 0) == 0,
          "a semaphore's count is still there after its address was a multi-wait");
    /* (a Finalize ends whatever its address has: an event used, with no Initialize, at a live queue's address goes
       with the queue) */
    call(InitializeMessageQueue, REUSED, GUEST + 0x3100, 4);
    call(SignalEvent, REUSED, 0, 0);
    call(FinalizeMessageQueue, REUSED, 0, 0);
    CHECK(call(TryWaitEvent, REUSED, 0, 0) == 0, "an event signaled at a queue's address outlived the queue's Finalize");
    /* The other way: a queue the game leaves alive (no Finalize), its address then an event's. On one table the event
       replaced the queue. With the native objects on the event is the Rust's, and its Finalize ends the event alone: the
       event made there must end the queue in nn_os_sync.c's table, which would keep it alive, with its buffer, for the
       run. By its Initialize, and on first use with none. The buffer goes when the event is made, as on one table,
       where the event is made in the queue's own object: the queue's tombstone, which this table may never make
       again, would keep it */
    call(InitializeMessageQueue, TAKEN, GUEST + 0x3100, 4);
    call(InitializeMessageQueue, TAKEN_USED, GUEST + 0x3100, 4);
    Obj *const taken = c_side_obj(TAKEN), *const taken_used = c_side_obj(TAKEN_USED);
    CHECK(taken && taken_used && taken->q && taken_used->q, "a message queue is nn_os_sync.c's, with its buffer");
    call(InitializeEvent, TAKEN, 0, 0);
    CHECK(!taken->q && !taken->qcap, "a message queue left alive at an address an event was then initialized at still has "
                                     "its buffer (%d entries)", taken->qcap);
    call(FinalizeEvent, TAKEN, 0, 0);
    CHECK(!c_side_has(TAKEN), "a message queue left alive at an address an event was then initialized at is still alive "
                              "in nn_os_sync.c's table after the event's Finalize");
    call(SignalEvent, TAKEN_USED, 0, 0);
    CHECK(!taken_used->q && !taken_used->qcap, "a message queue left alive at an address then used as an event, with no "
                                               "Initialize, still has its buffer (%d entries)", taken_used->qcap);
    call(FinalizeEvent, TAKEN_USED, 0, 0);
    CHECK(!c_side_has(TAKEN_USED), "a message queue left alive at an address then used as an event, with no Initialize, is "
                                   "still alive in nn_os_sync.c's table after the event's Finalize");
    /* And a queue the game did finalize, its address then an event's: InitializeMessageQueue, FinalizeMessageQueue,
       InitializeEvent. On one table the event is made in the queue's tombstone, which frees the buffer. With the native
       objects on the event is the Rust's, and nothing looks for a tombstone in nn_os_sync.c's table (it has no live
       object at the address, and maybe none at all: no lock taken): the queue's Finalize gives the buffer back, or the
       tombstone keeps it for the run */
    call(InitializeMessageQueue, FINALIZED, GUEST + 0x3100, 4);
    Obj *const finalized = c_side_obj(FINALIZED);
    CHECK(finalized && finalized->q, "a message queue is nn_os_sync.c's, with its buffer");
    call(FinalizeMessageQueue, FINALIZED, 0, 0);
    call(InitializeEvent, FINALIZED, 0, 0);
    CHECK(!finalized->q && !finalized->qcap, "a message queue finalized at an address an event was then initialized at "
                                             "still has its buffer (%d entries)", finalized->qcap);
    call(FinalizeEvent, FINALIZED, 0, 0);
    /* A Finalize that comes late: an event initialized, its memory made a message queue with no Finalize of the event,
       a message sent, and only then the event's Finalize. On one table that Finalize ends what the address has, the
       queue, and the message is gone. With the native objects on the event ended when the queue was made, and its
       Finalize, the Rust's, must end the queue in nn_os_sync.c's table all the same */
    call(InitializeEvent, LATE, 0, 0);
    call(InitializeMessageQueue, LATE, GUEST + 0x3100, 4);
    call(SendMessageQueue, LATE, 0x5eed, 0);
    CHECK(c_side_has(LATE) && c_side_obj(LATE)->qlen == 1, "a message sent is not in its queue");
    call(FinalizeEvent, LATE, 0, 0);
    CHECK(call(TryReceiveMessageQueue, GUEST + 0x3180, LATE, 0) == 0,
          "a message is still received from a queue after the Finalize of the event its address was first: the event's "
          "Finalize did not end the queue made there since");
    puts("ok: an address made a message queue or a multi-wait ends the event or the semaphore it was, an event made "
         "at a message queue's address ends the queue and frees its buffer, a finalized queue's buffer is freed by "
         "the time an event is made at its address, and an event's Finalize ends a queue made at its address since");
}

/* ---- the 10 s line of a native mutex: its owner is a number, named only when it is a live thread's ---------------- */
static void stuck_owner(void) {
#if NATIVE_SYNC_BUILT   /* (a build with no native objects has no such line to check) */
    hos_sync_native_stuck(MUTEX, nat_self(), 1);
    CHECK(strstr(last_log, "held by fixture (1 waiting)"), "a live owner is not named: %s", last_log);
    /* (a thread that ended with the mutex still its own and was freed, or any number: looked up, never read through) */
    hos_sync_native_stuck(MUTEX, 0xdead0000, 1);
    CHECK(strstr(last_log, "held by a thread that has ended (0xdead0000)"),
          "an owner that is no live thread was read as one: %s", last_log);
    hos_sync_native_stuck(MUTEX, 0, 2);
    CHECK(strstr(last_log, "held by nobody (2 waiting)"), "no owner: %s", last_log);
    puts("ok: a mutex's 10 s line names its owner only when it is a live thread");
#endif
}

static DWORD WINAPI hold_watched_lock_until_released(void *arg) {
    SRWLOCK *const lk = (SRWLOCK *)arg;
    AcquireSRWLockExclusive(lk);
    __atomic_store_n(&lk_contend.held, 1, __ATOMIC_SEQ_CST);
    until(&lk_contend.release, 1, "finalizer to observe contended lock (or test to release)");
    ReleaseSRWLockExclusive(lk);
    return 0;
}
static HANDLE thread_arg(LPTHREAD_START_ROUTINE f, void *arg) {
    HANDLE t = CreateThread(NULL, 0, f, arg, 0, NULL);
    CHECK(t != NULL, "no thread");
    return t;
}

static DWORD WINAPI finalize_queue_thread(void *arg) {
    const uint64_t key = *(const uint64_t *)arg;
    call(FinalizeMessageQueue, key, 0, 0);
    return 0;
}
static DWORD WINAPI probe_queue_under_table_writer(void *arg) {
    Obj *const q = (Obj *)arg;
    tbl_probe.res = queue_ready_obj(q, 0);
    __atomic_store_n(&tbl_probe.done, 1, __ATOMIC_SEQ_CST);
    return 0;
}

int fixture_main(int argc, char **argv);
int fixture_main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc == 2 && !strcmp(argv[1], "switch")) {
        /* (a run's first Initialize: a build with no native objects in it says which side it is on there. And a
           second: the line is said once a run, not once an Initialize) */
        call(InitializeEvent, GUEST + 0x100, 0, 0);
        call(InitializeEvent, GUEST + 0x200, 0, 0);
        printf("native %d\n", native_sync());
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "startup_reuse")) {
        /* Fresh process before native_sync() has ever been called: InitializeMessageQueue -> FinalizeMessageQueue ->
           InitializeEvent must still resolve the mode and release o->q on both switch settings, and empty multi-wait
           o->links must be released on both finalized and live native reuse without freeing links still in use. */
        guest_map();
        const uint64_t SQ = GUEST + 0x4000, SMW1 = GUEST + 0x4200, SMW2 = GUEST + 0x4400, SMW3 = GUEST + 0x4600;
        const uint64_t SH1 = GUEST + 0x4800, SH2 = GUEST + 0x4900, SH3 = GUEST + 0x4a00, SEV = GUEST + 0x4b00;
        call(InitializeMessageQueue, SQ, GUEST + 0x4100, 4);
        Obj *const sq = c_side_obj(SQ);
        CHECK(sq && sq->q, "startup queue is nn_os_sync.c's, with its buffer");
        call(FinalizeMessageQueue, SQ, 0, 0);
        call(InitializeEvent, SQ, 0, 0);
        CHECK(!sq->q && !sq->qcap, "startup queue finalized before any native call still has its buffer (%d entries)", sq->qcap);
        call(FinalizeEvent, SQ, 0, 0);

        /* Finalized empty multi-wait -> native event reuse */
        call(InitializeMultiWait, SMW1, 0, 0);
        call(HolderOfEvent, SH1, SEV, 0);
        call(LinkHolder, SMW1, SH1, 0);
        Obj *const mw1 = c_side_obj(SMW1);
        CHECK(mw1 && mw1->links && mw1->nlinks == 1, "multi-wait did not allocate links");
        call(UnlinkHolder, SH1, 0, 0);
        CHECK(mw1->links && mw1->nlinks == 0, "unlinked multi-wait lost links before finalize");
        call(FinalizeMultiWait, SMW1, 0, 0);
        call(InitializeEvent, SMW1, 0, 0);
        CHECK(!mw1->links && !mw1->caplinks, "finalized empty multi-wait still has links (%d cap) after event init", mw1->caplinks);
        call(FinalizeEvent, SMW1, 0, 0);

        /* Live empty multi-wait -> native event reuse without FinalizeMultiWait */
        call(InitializeMultiWait, SMW2, 0, 0);
        call(HolderOfEvent, SH2, SEV, 0);
        call(LinkHolder, SMW2, SH2, 0);
        Obj *const mw2 = c_side_obj(SMW2);
        CHECK(mw2 && mw2->links && mw2->nlinks == 1, "live multi-wait did not allocate links");
        call(UnlinkHolder, SH2, 0, 0);
        call(InitializeEvent, SMW2, 0, 0);
        CHECK(!mw2->links && !mw2->caplinks, "live empty multi-wait still has links (%d cap) after event init", mw2->caplinks);
        call(FinalizeEvent, SMW2, 0, 0);

        /* Multi-wait with a holder still linked must NOT have its links freed on Finalize; once the last holder is
           unlinked, its links MUST be reclaimed before/by native event reuse on both switch settings */
        call(InitializeMultiWait, SMW3, 0, 0);
        call(HolderOfEvent, SH3, SEV, 0);
        call(LinkHolder, SMW3, SH3, 0);
        Obj *const mw3 = c_side_obj(SMW3);
        CHECK(mw3 && mw3->links && mw3->nlinks == 1, "in-use multi-wait did not allocate links");
        call(FinalizeMultiWait, SMW3, 0, 0);
        CHECK(mw3->links && mw3->nlinks == 1, "finalizing a multi-wait freed links while nlinks == %d", mw3->nlinks);
        call(UnlinkHolder, SH3, 0, 0);
        call(InitializeEvent, SMW3, 0, 0);
        CHECK(!mw3->links && !mw3->caplinks, "finalized multi-wait still has links (%d cap) after last unlink + event init", mw3->caplinks);
        call(FinalizeEvent, SMW3, 0, 0);

        /* Finalizing an unrelated kind (K_QUEUE) while mw_lock is held must NEVER touch mw_lock or block */
        const uint64_t SQ2 = GUEST + 0x4e00;
        call(InitializeMessageQueue, SQ2, GUEST + 0x4f00, 4);
        Obj *const sq2 = c_side_obj(SQ2);
        CHECK(sq2 && sq2->q, "second queue did not allocate buffer");
        __atomic_store_n(&lk_contend.watch, &mw_lock, __ATOMIC_SEQ_CST);
        __atomic_store_n(&lk_contend.held, 0, __ATOMIC_SEQ_CST);
        __atomic_store_n(&lk_contend.release, 0, __ATOMIC_SEQ_CST);
        __atomic_store_n(&lk_contend.trylock_fails, 0, __ATOMIC_SEQ_CST);
        HANDLE q_contender = thread_arg(hold_watched_lock_until_released, &mw_lock);
        until(&lk_contend.held, 1, "contender to hold mw_lock for queue finalize");
        call(FinalizeMessageQueue, SQ2, 0, 0);
        CHECK(__atomic_load_n(&lk_contend.trylock_fails, __ATOMIC_SEQ_CST) == 0,
              "FinalizeMessageQueue touched mw_lock (%d failed try-locks)", __atomic_load_n(&lk_contend.trylock_fails, __ATOMIC_SEQ_CST));
        __atomic_store_n(&lk_contend.release, 1, __ATOMIC_SEQ_CST);
        joined(q_contender);

        /* Finalizing a queue while its own o->lk is held: helper releases sq3->lk only after TryAcquire fails,
           guaranteeing deferred queue cleanup runs and frees sq3->q before/by native event reuse */
        const uint64_t SQ3 = GUEST + 0x5000;
        call(InitializeMessageQueue, SQ3, GUEST + 0x5100, 4);
        Obj *const sq3 = c_side_obj(SQ3);
        CHECK(sq3 && sq3->q, "contended queue did not allocate buffer");
        __atomic_store_n(&lk_contend.watch, &sq3->lk, __ATOMIC_SEQ_CST);
        __atomic_store_n(&lk_contend.held, 0, __ATOMIC_SEQ_CST);
        __atomic_store_n(&lk_contend.release, 0, __ATOMIC_SEQ_CST);
        __atomic_store_n(&lk_contend.trylock_fails, 0, __ATOMIC_SEQ_CST);
        HANDLE qlk_contender = thread_arg(hold_watched_lock_until_released, &sq3->lk);
        until(&lk_contend.held, 1, "contender to hold sq3->lk");
        call(FinalizeMessageQueue, SQ3, 0, 0);
        __atomic_store_n(&lk_contend.release, 1, __ATOMIC_SEQ_CST);
        joined(qlk_contender);
        const int native = native_sync();
        if (native) CHECK(__atomic_load_n(&lk_contend.trylock_fails, __ATOMIC_SEQ_CST) >= 1,
                          "contended FinalizeMessageQueue never observed failed TryAcquire on sq3->lk");
        call(InitializeEvent, SQ3, 0, 0);
        CHECK(!sq3->q && !sq3->qcap, "contended queue still has buffer (%d entries) after deferred retry", sq3->qcap);
        call(FinalizeEvent, SQ3, 0, 0);

        /* Finalized empty multi-wait while an unrelated thread holds mw_lock: helper holds mw_lock until
           test_try_acquire_srw observes the failed try-lock, guaranteeing the deferred retry path runs */
        const uint64_t SMW4 = GUEST + 0x4c00, SH4 = GUEST + 0x4d00;
        call(InitializeMultiWait, SMW4, 0, 0);
        call(HolderOfEvent, SH4, SEV, 0);
        call(LinkHolder, SMW4, SH4, 0);
        Obj *const mw4 = c_side_obj(SMW4);
        CHECK(mw4 && mw4->links && mw4->nlinks == 1, "contended multi-wait did not allocate links");
        call(UnlinkHolder, SH4, 0, 0);
        __atomic_store_n(&lk_contend.watch, &mw_lock, __ATOMIC_SEQ_CST);
        __atomic_store_n(&lk_contend.held, 0, __ATOMIC_SEQ_CST);
        __atomic_store_n(&lk_contend.release, 0, __ATOMIC_SEQ_CST);
        __atomic_store_n(&lk_contend.trylock_fails, 0, __ATOMIC_SEQ_CST);
        HANDLE contender = thread_arg(hold_watched_lock_until_released, &mw_lock);
        until(&lk_contend.held, 1, "contender to hold mw_lock");
        call(FinalizeMultiWait, SMW4, 0, 0);
        __atomic_store_n(&lk_contend.release, 1, __ATOMIC_SEQ_CST);
        joined(contender);
        if (native) CHECK(__atomic_load_n(&lk_contend.trylock_fails, __ATOMIC_SEQ_CST) >= 1,
                          "contended FinalizeMultiWait never observed failed TryAcquire on mw_lock");
        call(InitializeEvent, SMW4, 0, 0);
        CHECK(!mw4->links && !mw4->caplinks, "contended empty multi-wait still has links (%d cap) after deferred retry", mw4->caplinks);
        call(FinalizeEvent, SMW4, 0, 0);

        /* F13: UnlinkAllMultiWaitHolder and MoveAllMultiWaitHolder racing with FinalizeMultiWait before mw_lock */
        const uint64_t SMW5 = GUEST + 0x5200, SH5 = GUEST + 0x5300;
        call(InitializeMultiWait, SMW5, 0, 0);
        call(HolderOfEvent, SH5, SEV, 0);
        call(LinkHolder, SMW5, SH5, 0);
        Obj *const mw5 = c_side_obj(SMW5);
        CHECK(mw5 && mw5->links && mw5->nlinks == 1, "UnlinkAll multi-wait did not allocate links");
        on_mw_lock_finalize_key = SMW5;
        call(UnlinkAllHolder, SMW5, 0, 0);
        call(InitializeEvent, SMW5, 0, 0);
        CHECK(!mw5->links && !mw5->caplinks, "finalized multi-wait still has links (%d cap) after UnlinkAll + event init", mw5->caplinks);
        call(FinalizeEvent, SMW5, 0, 0);

        const uint64_t SMW6 = GUEST + 0x5400, SMW6_DST = GUEST + 0x5500, SH6 = GUEST + 0x5600;
        call(InitializeMultiWait, SMW6, 0, 0);
        call(InitializeMultiWait, SMW6_DST, 0, 0);
        call(HolderOfEvent, SH6, SEV, 0);
        call(LinkHolder, SMW6, SH6, 0);
        Obj *const mw6 = c_side_obj(SMW6);
        CHECK(mw6 && mw6->links && mw6->nlinks == 1, "MoveAll source multi-wait did not allocate links");
        on_mw_lock_finalize_key = SMW6;
        call(MoveAllHolder, SMW6_DST, SMW6, 0);
        call(InitializeEvent, SMW6, 0, 0);
        CHECK(!mw6->links && !mw6->caplinks, "finalized source multi-wait still has links (%d cap) after MoveAll + event init", mw6->caplinks);
        call(FinalizeEvent, SMW6, 0, 0);
        call(UnlinkAllHolder, SMW6_DST, 0, 0);
        call(FinalizeMultiWait, SMW6_DST, 0, 0);

        /* F12: WaitAny resolves a live queue Obj right before FinalizeMessageQueue tears it down.
           Hold sq_r->lk while another thread runs FinalizeMessageQueue (so kind == 0 while qcap == 4 && qlen == 1,
           before deferred teardown clears them), then also check after teardown finishes: neither H_QUEUE_NOT_EMPTY
           (0) nor H_QUEUE_NOT_FULL (1) may report the torn-down queue ready. */
        uint64_t sq_r_key = GUEST + 0x5800;
        call(InitializeMessageQueue, sq_r_key, GUEST + 0x5980, 4);
        call(SendMessageQueue, sq_r_key, 0x1234, 0);   /* len = 1, cap = 4: both not-empty and not-full while live */
        Obj *const sq_r = c_side_obj(sq_r_key);
        CHECK(sq_r && queue_ready_obj(sq_r, 0) == 1 && queue_ready_obj(sq_r, 1) == 1,
              "live queue (len=1, cap=4) not reported ready for both WaitTypes");
        /* Hold sq_r->lk so FinalizeMessageQueue tombstones kind=0 while qcap/qlen are still non-zero */
        __atomic_store_n(&lk_contend.watch, NULL, __ATOMIC_SEQ_CST);
        AcquireSRWLockExclusive(&sq_r->lk);
        HANDLE ft = thread_arg(finalize_queue_thread, &sq_r_key);
        const int64_t wait_end = hos_now_ns() + 5000000000ll;
        while (__atomic_load_n(&sq_r->kind, __ATOMIC_ACQUIRE) != 0) {
            CHECK(hos_now_ns() < wait_end, "FinalizeMessageQueue did not tombstone sq_r->kind");
            Sleep(1);
        }
        CHECK(queue_ready_obj(sq_r, 0) == 0, "tombstoned queue reported NOT_EMPTY ready while qlen=1, qcap=4");
        CHECK(queue_ready_obj(sq_r, 1) == 0, "tombstoned queue reported NOT_FULL ready while qlen=1, qcap=4");
        ReleaseSRWLockExclusive(&sq_r->lk);
        joined(ft);
        CHECK(queue_ready_obj(sq_r, 0) == 0 && queue_ready_obj(sq_r, 1) == 0,
              "finalized queue reported ready after teardown completed");

        /* F12 writer-exclusion check: while table_lock is held exclusively across a queue tombstone,
           queue_ready_obj must wait for the writer and observe the post-release state (0), never pre-release (1). */
        const uint64_t sq_w_key = GUEST + 0x5a00;
        call(InitializeMessageQueue, sq_w_key, GUEST + 0x5b00, 4);
        call(SendMessageQueue, sq_w_key, 0x5678, 0);
        Obj *const sq_w = c_side_obj(sq_w_key);
        CHECK(sq_w && queue_ready_obj(sq_w, 0) == 1, "writer-exclusion queue not initially ready");
        __atomic_store_n(&tbl_probe.waiting, 0, __ATOMIC_SEQ_CST);
        __atomic_store_n(&tbl_probe.done, 0, __ATOMIC_SEQ_CST);
        tbl_probe.res = -1;
        __atomic_store_n(&tbl_probe.q, sq_w, __ATOMIC_SEQ_CST);
        AcquireSRWLockExclusive(&table_lock);
        HANDLE pt = thread_arg(probe_queue_under_table_writer, sq_w);
        const int64_t p_end = hos_now_ns() + 5000000000ll;
        while (!__atomic_load_n(&tbl_probe.waiting, __ATOMIC_SEQ_CST) && !__atomic_load_n(&tbl_probe.done, __ATOMIC_SEQ_CST)) {
            CHECK(hos_now_ns() < p_end, "probe thread did not reach queue_ready_obj");
            Sleep(1);
        }
        CHECK(!__atomic_load_n(&tbl_probe.done, __ATOMIC_SEQ_CST),
              "queue_ready_obj completed while table_lock writer was still active (res=%d)", tbl_probe.res);
        obj_kind_set(sq_w, 0);
        ReleaseSRWLockExclusive(&table_lock);
        joined(pt);
        __atomic_store_n(&tbl_probe.q, NULL, __ATOMIC_SEQ_CST);
        CHECK(tbl_probe.res == 0, "queue_ready_obj observed pre-release live state (%d) instead of tombstone", tbl_probe.res);

        CHECK(native == atoi(argv[2]), "startup_reuse: HOS_NATIVE_SYNC_FAST went %d, not %s", native, argv[2]);
        printf("PASS: startup_reuse (%s)\n", native ? "native" : "c");
        return 0;
    }
    CHECK(argc == 3 && !strcmp(argv[1], "run"), "usage: fixture switch | fixture startup_reuse <0|1> | fixture run <0|1>");
    const int native = native_sync();
    CHECK(native == atoi(argv[2]), "HOS_NATIVE_SYNC_FAST went %d for this run, not %s", native, argv[2]);
    guest_map();
    multiwait(native);
    mutex_word();
    address_reuse();
    stuck_owner();
    printf("PASS: %s\n", native ? "the native objects" : "nn_os_sync.c's own objects");
    return 0;
}

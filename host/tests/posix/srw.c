/* The Linux SRW lock, one futex word (host/posix/windows.h): exclusive takes exclude each other and every reader; readers
   share it; a writer is not starved by readers that keep it held between them, and a reader that comes while a writer
   waits gets in after it; the try forms; and
   SleepConditionVariableSRW over it, shared and exclusive, loses no wake (a lost one hangs: the check's timeout). */
#include <windows.h>
#include <limits.h>
#include <unistd.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#include "c_check.h"
static __thread DWORD last_error;
static long futex(volatile uint32_t *addr, int op, uint32_t value, const struct timespec *ts) {
    return syscall(SYS_futex, addr, op, value, ts, NULL, 0);
}
#include "cut/posix_srw.inc"

enum { THREADS = 8, ROUNDS = 50000 };
static SRWLOCK lock = SRWLOCK_INIT;
/* (shared by the threads, each access atomic and relaxed: a lock that fails to exclude gives a wrong answer here, not
   undefined behaviour. a == b, written only under the exclusive lock) */
static unsigned a, b, readers_in;
static int stop, readers_overlapped, torn;
#define LOAD(x) __atomic_load_n(&(x), __ATOMIC_RELAXED)
#define STORE(x, v) __atomic_store_n(&(x), v, __ATOMIC_RELAXED)
static void *writer(void *unused) {
    (void)unused;
    for (int i = 0; i < ROUNDS; i++) {
        AcquireSRWLockExclusive(&lock);
        if (LOAD(readers_in)) STORE(torn, 1);
        STORE(a, LOAD(a) + 1);   /* (a load and a store: two writers in at once lose a count) */
        /* (now and then, the lock held: a reader that got in would see a != b. Every round, the writers' 200,000 yields
           each gave the CPU away with the lock held, and on a loaded runner the check ran past its 60 s timeout) */
        if (!(i & 63)) sched_yield();
        STORE(b, LOAD(b) + 1);
        ReleaseSRWLockExclusive(&lock);
    }
    return NULL;
}
static void *reader(void *unused) {
    (void)unused;
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {
#if LS_MUTANT != 1   /* (the mutant: a reader the lock does not hold off, which must see a write half done) */
        AcquireSRWLockShared(&lock);
#endif
        if (__atomic_add_fetch(&readers_in, 1, __ATOMIC_RELAXED) > 1) STORE(readers_overlapped, 1);
        if (LOAD(a) != LOAD(b)) STORE(torn, 1);
        __atomic_sub_fetch(&readers_in, 1, __ATOMIC_RELAXED);
#if LS_MUTANT != 1
        ReleaseSRWLockShared(&lock);
#endif
    }
    return NULL;
}
/* (readers holding it in turn, always one in: the writer still gets it) */
static void *overlapping_reader(void *unused) {
    (void)unused;
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {
        AcquireSRWLockShared(&lock);
        for (volatile int i = 0; i < 2000; i++) {
        }
        ReleaseSRWLockShared(&lock);
    }
    return NULL;
}

/* (the order each got the lock in, 1 first: arg 0 the writer, 1 the reader) */
static unsigned admitted_order, admitted_at[2];
static void *admitted(void *arg) {
    const int shared = (int)(uintptr_t)arg;
    if (shared) AcquireSRWLockShared(&lock); else AcquireSRWLockExclusive(&lock);
    __atomic_store_n(&admitted_at[shared], __atomic_add_fetch(&admitted_order, 1, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    if (shared) ReleaseSRWLockShared(&lock); else ReleaseSRWLockExclusive(&lock);
    return NULL;
}

/* (four threads in a ring, each waiting for its turn with no timeout, half of them shared: a lost wake hangs the ring) */
static CONDITION_VARIABLE cv = CONDITION_VARIABLE_INIT;
static unsigned turn;
enum { RING = 4, TURNS = 20000 };
static void *ring(void *arg) {
    const unsigned me = (unsigned)(uintptr_t)arg;
    const int shared = me & 1;
    for (int i = 0; i < TURNS; i++) {
        if (shared) AcquireSRWLockShared(&lock); else AcquireSRWLockExclusive(&lock);
        while (__atomic_load_n(&turn, __ATOMIC_RELAXED) % RING != me)
            SleepConditionVariableSRW(&cv, &lock, INFINITE, shared ? CONDITION_VARIABLE_LOCKMODE_SHARED : 0);
        __atomic_add_fetch(&turn, 1, __ATOMIC_RELAXED);
        if (i & 1) WakeAllConditionVariable(&cv);
        if (shared) ReleaseSRWLockShared(&lock); else ReleaseSRWLockExclusive(&lock);
        if (!(i & 1)) WakeAllConditionVariable(&cv);   /* (a wake after the release, too) */
    }
    return NULL;
}

int main(void) {
    CHECK(sizeof(SRWLOCK) == 4);
    /* (the try forms, one thread) */
    CHECK(TryAcquireSRWLockExclusive(&lock));
    CHECK(!TryAcquireSRWLockExclusive(&lock) && !TryAcquireSRWLockShared(&lock));
    ReleaseSRWLockExclusive(&lock);
    CHECK(TryAcquireSRWLockShared(&lock) && TryAcquireSRWLockShared(&lock));
    CHECK(!TryAcquireSRWLockExclusive(&lock));
    ReleaseSRWLockShared(&lock), ReleaseSRWLockShared(&lock);
    CHECK(lock.state == 0);
    /* (writers and readers at once) */
    pthread_t w[THREADS / 2], r[THREADS / 2];
    for (int i = 0; i < THREADS / 2; i++) CHECK(!pthread_create(&r[i], NULL, reader, NULL));
    for (int i = 0; i < THREADS / 2; i++) CHECK(!pthread_create(&w[i], NULL, writer, NULL));
    for (int i = 0; i < THREADS / 2; i++) CHECK(!pthread_join(w[i], NULL));
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < THREADS / 2; i++) CHECK(!pthread_join(r[i], NULL));
    CHECK(!LOAD(torn));
    CHECK(LOAD(a) == (unsigned)ROUNDS * (THREADS / 2) && LOAD(a) == LOAD(b));
    CHECK(LOAD(readers_overlapped));
    CHECK(lock.state == 0);
    /* (no writer starved: a thousand takes while four readers keep it held between them) */
    __atomic_store_n(&stop, 0, __ATOMIC_RELEASE);
    for (int i = 0; i < 4; i++) CHECK(!pthread_create(&r[i], NULL, overlapping_reader, NULL));
    for (int i = 0; i < 1000; i++) {
        AcquireSRWLockExclusive(&lock);
        ReleaseSRWLockExclusive(&lock);
    }
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 4; i++) CHECK(!pthread_join(r[i], NULL));
    CHECK(lock.state == 0);
    /* (a reader that comes while a writer waits on a shared hold waits behind it: the writer in first) */
    AcquireSRWLockShared(&lock);
    pthread_t late_writer, late_reader;
    CHECK(!pthread_create(&late_writer, NULL, admitted, (void *)0));
    while (!(__atomic_load_n(&lock.state, __ATOMIC_RELAXED) & HOS_SRW_WW)) sched_yield();   /* (the writer asleep) */
    CHECK(!TryAcquireSRWLockShared(&lock));   /* (deterministic: a new reader is refused while a writer waits) */
    CHECK(!pthread_create(&late_reader, NULL, admitted, (void *)1));
    usleep(20000);
    CHECK(!__atomic_load_n(&admitted_at[1], __ATOMIC_RELAXED));   /* (the reader not let past the waiting writer) */
    ReleaseSRWLockShared(&lock);
    CHECK(!pthread_join(late_writer, NULL) && !pthread_join(late_reader, NULL));
    CHECK(admitted_at[0] == 1 && admitted_at[1] == 2);
    CHECK(lock.state == 0);
    /* (condition variables over it) */
    pthread_t ring_threads[RING];
    for (uintptr_t i = 0; i < RING; i++) CHECK(!pthread_create(&ring_threads[i], NULL, ring, (void *)i));
    for (int i = 0; i < RING; i++) CHECK(!pthread_join(ring_threads[i], NULL));
    CHECK(turn == (unsigned)RING * TURNS);
    CHECK(lock.state == 0);
    /* (a timed wait gives the lock back held) */
    AcquireSRWLockExclusive(&lock);
    CHECK(!SleepConditionVariableSRW(&cv, &lock, 1, 0) && last_error == ERROR_TIMEOUT);
    CHECK(!TryAcquireSRWLockShared(&lock));
    ReleaseSRWLockExclusive(&lock);
    CHECK(lock.state == 0);
    return LS_DONE();
}

/* The Linux futexes under the Win32 condition variables (SRW and critical sections) and the guest atomics: no kernel wake
   with nobody asleep, one per wake that has sleepers, timeouts, and the atomics' compare and wake count. */
#include <windows.h>
#include <limits.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#include "c_check.h"
static __thread DWORD last_error;
static unsigned wakes;
static uint32_t wake_limit;
static long futex(volatile uint32_t *addr, int op, uint32_t value, const struct timespec *ts) {
    if (op == FUTEX_WAKE_PRIVATE) {
        __atomic_store_n(&wake_limit, value, __ATOMIC_RELAXED);
        __atomic_add_fetch(&wakes, 1, __ATOMIC_RELAXED);
    }
    return syscall(SYS_futex, addr, op, value, ts, NULL, 0);
}
#include "cut/posix_cv_wake.inc"
static CONDITION_VARIABLE cv = CONDITION_VARIABLE_INIT;
static SRWLOCK lock = SRWLOCK_INIT;
static unsigned waiting;
static int ready;
static void *worker(void *unused) {
    (void)unused;
    AcquireSRWLockShared(&lock);
    __atomic_add_fetch(&waiting, 1, __ATOMIC_RELEASE);
    while (!ready) CHECK(SleepConditionVariableSRW(&cv, &lock, 2500, CONDITION_VARIABLE_LOCKMODE_SHARED));
    ReleaseSRWLockShared(&lock);
    return NULL;
}
int main(void) {
    CRITICAL_SECTION cs;
    InitializeCriticalSection(&cs);
    for (int i = 0; i < 32; i++) WakeConditionVariable(&cv), WakeAllConditionVariable(&cv);
    CHECK(wakes == 0);   /* (idle wakes stay out of the kernel) */
    EnterCriticalSection(&cs);
    CHECK((!SleepConditionVariableCS(&cv, &cs, 1) && last_error == ERROR_TIMEOUT));
    LeaveCriticalSection(&cs);
    WakeConditionVariable(&cv);
    CHECK(wakes == 0);
    for (unsigned n = 1; n <= 8; n += 7) {   /* (one sleeper woken by Wake, eight by WakeAll: one kernel wake each) */
        pthread_t threads[8];
        waiting = 0, ready = 0;
        for (unsigned i = 0; i < n; i++) CHECK(!pthread_create(&threads[i], NULL, worker, NULL));
        while (__atomic_load_n(&waiting, __ATOMIC_ACQUIRE) != n) sched_yield();
        AcquireSRWLockExclusive(&lock);
        ready = 1;
        if (n == 1) WakeConditionVariable(&cv); else WakeAllConditionVariable(&cv);
        ReleaseSRWLockExclusive(&lock);
        for (unsigned i = 0; i < n; i++) CHECK(!pthread_join(threads[i], NULL));
        const unsigned before = wakes;
        WakeAllConditionVariable(&cv);
        CHECK(wakes == before);
    }
    CHECK(wakes == 2);
    uint32_t word = 7;
    CHECK(hos_posix_wait_atomic32(&word, 8, 0));    /* a different value: EAGAIN */
    CHECK(!hos_posix_wait_atomic32(&word, 7, 0));   /* unchanged: ETIMEDOUT */
    hos_posix_wake_atomic32(&word, 0);
    CHECK(__atomic_load_n(&wake_limit, __ATOMIC_RELAXED) == 1);
    hos_posix_wake_atomic32(&word, 1);
    CHECK(__atomic_load_n(&wake_limit, __ATOMIC_RELAXED) == INT_MAX);
    return LS_DONE();
}

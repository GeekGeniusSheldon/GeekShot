/* host/nn_os_sync.c wait_until: 0 forever, a deadline past no sleep, a finite wait in whole ms rounded up, in steps below
   INFINITE (0xFFFFFFFF ms is INFINITE on Windows), for 2^32 ms and a saturated deadline too. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "c_check.h"
typedef uint32_t DWORD;
#define INFINITE 0xFFFFFFFFu
typedef struct { int held; } SRWLOCK;
typedef struct { int x; } CONDITION_VARIABLE;
typedef struct Obj { SRWLOCK lk; CONDITION_VARIABLE cv; } Obj;
static int64_t now_ns = 1000000000;
static int64_t hos_now_ns(void) { return now_ns; }
static int sleeps;
static unsigned slept_ms;
static int hos_cv_sleep(void *cv, void *lk, unsigned ms) { (void)cv, (void)lk; sleeps++; slept_ms = ms; return 1; }

#include "cut/siblings_wait.inc"

/* a finite wait of left ns: one sleep, of whole ms rounded up, never INFINITE */
static unsigned finite(int64_t deadline) {
    sleeps = 0;
    CHECK(wait_until(&(Obj){{0}, {0}}, deadline) == 1 && sleeps == 1);
    CHECK(slept_ms != INFINITE);
    return slept_ms;
}
/* the longest step: below INFINITE (0x7FFFFFFF or INFINITE - 1 ms), not a wrapped or truncated count */
static int longest(unsigned ms) { return ms == 0x7FFFFFFF || ms == INFINITE - 1; }
int main(void) {
    Obj o = {{0}, {0}};
    /* 0: forever */
    CHECK(wait_until(&o, 0) == 1 && sleeps == 1 && slept_ms == INFINITE);
    /* a deadline now or past: a timeout, no sleep */
    sleeps = 0;
    CHECK(wait_until(&o, now_ns) == 0 && wait_until(&o, now_ns - 5) == 0 && sleeps == 0);
    /* short waits round up to whole ms (never 0: a 0 ms sleep would spin) */
    CHECK(finite(now_ns + 1) == 1 && finite(now_ns + 1000000) == 1 && finite(now_ns + 1000001) == 2);
    CHECK(finite(now_ns + (int64_t)0x7FFFFFFE * 1000000) == 0x7FFFFFFE);
    /* 0xFFFFFFFE ms, 0xFFFFFFFF ms (INFINITE as a DWORD), 2^32 ms (0 as a DWORD), 2^32 + 5 ms, a saturated deadline
       (INT64_MAX, as sema_acquire_for and event_wait make for a huge TimeSpan): one long step (~24 days or more), and the
       caller waits again */
    CHECK(finite(now_ns + (int64_t)0xFFFFFFFEu * 1000000) >= 0x7FFFFFFF);
    CHECK(longest(finite(now_ns + (int64_t)0xFFFFFFFFu * 1000000)));
    CHECK(longest(finite(now_ns + ((int64_t)1 << 32) * 1000000)));
    CHECK(longest(finite(now_ns + (((int64_t)1 << 32) + 5) * 1000000)));
    CHECK(longest(finite(INT64_MAX)));
    /* a clock near 0 with a saturated deadline: left + 999999 ns does not fit an int64_t (rounding must not wrap) */
    now_ns = 1;
    CHECK(longest(finite(INT64_MAX)));
    return LS_DONE();
}

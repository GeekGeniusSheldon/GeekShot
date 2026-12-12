// The replay phases' clock (vk_internal.h, cut): ticks to nanoseconds stay exact past 2^53, and prof_now reads the
// timestamp counter, not QueryPerformanceCounter, after its one calibration (ten counter reads a draw were 4% of the thread).
#include "check.h"
struct LARGE_INTEGER { long long QuadPart; };
static int qpc_reads = 0;
static unsigned long long tsc = 0;
static inline void QueryPerformanceCounter(LARGE_INTEGER* t) { t->QuadPart = 1000 * ++qpc_reads; }
static inline void QueryPerformanceFrequency(LARGE_INTEGER* t) { t->QuadPart = 1000000000LL; }
#define LONGSHOT_RDTSC() (tsc += 10)
#define LONGSHOT_PAUSE() ((void)0)
#include "cut/prof_clock.inc"

TEST_CASE("the phase clock") {
    const int64_t big = (1LL << 53) + 3;
    CHECK(perf_ticks_to_ns(big, 1000000000LL) == big);
    CHECK(perf_ticks_to_ns(12345, 10000000LL) == 1234500);
    CHECK(perf_ticks_to_ns(6, 3) == 2000000000LL);
    CHECK(perf_ticks_to_ns(50, 0) == 0);
    const int64_t a = prof_now();
    const int reads = qpc_reads;
    CHECK(reads == 2);   // (the calibration)
    for (int i = 0; i < 10; i++) CHECK(prof_now() > a);
    CHECK(qpc_reads == reads);
}

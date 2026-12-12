// The FrameLog capture's samples (vk_replay.cpp) are taken on the host's clock, not the profiler's (another epoch and
// rate), keeping their sequence and present kind.
#include "check.h"
#include "std_all.h"
static int64_t host_ns;
static uint64_t profiler_ns;
static unsigned host_reads, profiler_reads;
int64_t now_ns() { ++host_reads; return host_ns; }
uint64_t prof_now() { ++profiler_reads; return profiler_ns; }
struct Host { int64_t (*now_ns)(); } host_object{now_ns};
Host* host = &host_object;
struct LogSlot { bool used = false; uint64_t at = 0; uint32_t seq = 0, kind = 0; };
TEST_CASE("three capture samples use the host clock; their sequence and kind kept") {
    LogSlot l;
    uint32_t seq = 0;
    std::atomic<uint32_t> present_kind{0};
    for (unsigned i = 0; i < 3; ++i) {
        host_ns = 1000000000000LL + i * 16666667LL;
        profiler_ns = 9000000000000000ULL + i * 16660000ULL; // Deliberately different epoch and rate.
        present_kind.store(i & 1);
        l.used = false;
#include "cut/framelog_sample.inc"
        ;
        CHECK((l.used && l.at == (uint64_t)host_ns));
        CHECK((l.seq == i && l.kind == (i & 1)));
    }
    CHECK((seq == 3 && host_reads == 3 && profiler_reads == 0));
}

// The performance summary's program_failed (perf_report.cpp perf_report_init and summarize, cut): the movie upscaler's
// networks the renderer leaves out on purpose (device_policy.h networks_left_out, vk_shader.cpp network_left_out: about
// ten at every start on every card but NVIDIA's RTX and AMD's RDNA 3 and 4) are no failure, so the summary leaves them out;
// a program that does not translate is still counted, once.
#include "check.h"
#include "gpu/vk/perf_report.h"
#include "std_all.h"

namespace pr = mkwvk::perf_report;

/* stand-ins for what the renderer gives perf_report.cpp: its translation counts (vk_shader.cpp shader_stats: the failed,
   and of them the programs that did not translate, the networks left out being the rest), the swapchain's generation and
   the events counted as they happen */
static int64_t st_failed, st_not_translated;
static void shader_stats(int64_t* translated, int64_t* failed, int64_t* not_translated = nullptr) {
    *translated = 0, *failed = st_failed;
    if (not_translated) *not_translated = st_not_translated;
}
static struct { uint64_t swapchain_generation = 0; } dev;
static std::atomic<int64_t> events[pr::kEvents];
static int64_t fps_clock() { return 0; }

/* perf_report.cpp's state between summaries */
static pr::MapTotals map;
static pr::MapTotals* current = &map;
static int64_t started_ns, l_failed;
static uint64_t l_swap;

static void start() {
#include "cut/perf_failed_start.inc"
    l_swap = dev.swapchain_generation;
    (void)started_ns;
}
static int64_t summary() {
    const int64_t before = current->event[pr::kProgramFailed];
#include "cut/perf_failed_summary.inc"
    return current->event[pr::kProgramFailed] - before;
}

TEST_CASE("networks left out on purpose are no failed programs") {
    map = {}, st_failed = st_not_translated = 0;
    start();
    /* the title screen's movie: its ten networks left out on an AMD card */
    st_failed = 10;
    CHECK_MESSAGE(summary() == 0, "ten networks left out counted as failed programs");
    /* a program that does not translate is still a failure, counted once */
    st_failed = 13, st_not_translated = 3;
    CHECK_MESSAGE(summary() == 3, "three programs that did not translate");
    CHECK_MESSAGE(summary() == 0, "a failure counted again");
}

TEST_CASE("networks left out after a start that had left some out already are no failed programs either") {
    map = {}, st_failed = 4, st_not_translated = 0;
    start();
    st_failed = 12, st_not_translated = 2;   // (six more left out, two programs did not translate)
    CHECK_MESSAGE(summary() == 2, "the six networks left out after the start counted as failures, or the start's count taken in the networks");
}

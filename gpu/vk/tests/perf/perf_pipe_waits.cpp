// fps_presented hands the renderer's cumulative draw-wait count to perf_frame (vk_fps.cpp, cut): dropped on the way, the v2
// summaries' causes.pipe_waits always read zero.
#include "check.h"
#include "gpu/vk/perf_report.h"
namespace fs = mkwvk::fps_stats;
static int64_t given = -1;
void perf_frame(const fs::Frame&, double, int64_t pipe_waits) { given = pipe_waits; }
struct Host { void (*slept_ns)(int64_t*); };
static void no_sleep(int64_t* s) { s[0] = s[1] = 0; }
static Host host_stub{no_sleep};
static Host* host = &host_stub;
static int64_t fps_clock() { return 1; }
static int64_t gpu_time_ns() { return 0; }
static int64_t slot_wait_ns() { return 0; }
static void draw_stats(int64_t* d, int64_t* sk, int64_t* di, int64_t* pipes) { *d = *sk = *di = 0, *pipes = 0; }
static void draw_stats3(int64_t* left, int64_t* waits, double* wait_ms) { *left = 0, *waits = 7, *wait_ms = 2.5; }

static void presented(bool breakdown, bool perf) {
#include "cut/perf_fps_declarations.inc"
    fs::Frame f;
    f.ms = 16.7f;
#include "cut/perf_fps_frame.inc"
}

TEST_CASE("the draw waits reach the summary") {
    presented(true, true);
    CHECK(given == 7);
    presented(false, true);
    CHECK(given == 0);   // (the breakdown off)
}

// perf_frame (perf_report.cpp, cut) adds nothing of its first frame to the summary's map: the counters it reads hold the whole
// start-up then. `primed` was set before the block that adds the phases and per-cause detail tested it, so only the waits were
// left out. The first frame's own timing still counts; from the second, one frame's intervals.
#include "check.h"
#include "gpu/vk/perf_report.h"
#include "std_all.h"
namespace mkwvk {
namespace pr = perf_report;
namespace fs = fps_stats;
enum ProfPhase { PROF_UPLOAD = 1, PROF_PIPE, PROF_PROGRAM, PROF_MEMSYNC };
constexpr int PROF_COUNT = pr::kPhases;
int64_t prof_ns[PROF_COUNT];
/* (the counters, cumulative: the start-up's total at the first frame, then a frame's worth more each frame) */
static int64_t start = 0;
double shader_translate_wait_ms() { return (double)start / 1e6; }
int64_t texture_readback_wait_ns() { return start; }
int64_t memory_late_wait_ns() { return start; }
int64_t texture_frame_ns() { return start; }
uint64_t texture_destroy_generation() { return (uint64_t)start; }
void texture_stats(int64_t* uploads, int64_t* astc, int64_t* bytes) { *uploads = start, *astc = 0, *bytes = start; }
struct Host { int (*main_thread_times)(int64_t out[4]); };
static int times(int64_t out[4]) { for (int i = 0; i < 4; i++) out[i] = start; return 1; }
static const Host host_ = {times};
static const Host* host = &host_;
std::mutex mu;
static pr::MapTotals totals;
static pr::MapTotals* current = nullptr;
constexpr double kMapEvery = 1;
double since_map = 0, since_summary = 0, avg_ms = 0, last_ms = 0, period = 1e9;
pr::PositionSample collecting;
bool collecting_pose_valid = false;
void finish_sample() {}
bool where_now() { return false; }
void summarize(bool) {}
void begin_sample() { current = &totals; }
double target_frame_ms() { return 0; }
#include "cut/perf_first_frame.inc"
}

TEST_CASE("the summary's first frame adds nothing; the second adds one frame's intervals") {
    using namespace mkwvk;
    fs::Frame f;
    f.ms = 16;
    const int64_t startup = 60000000000ll, frame = 1000000;   /* (a minute of start-up; a millisecond a frame) */
    start = startup;
    for (int p = 0; p < PROF_COUNT; p++) prof_ns[p] = startup;
    perf_frame(f, 0, 0);
    double phases = 0, waits = 0;
    for (int p = 0; p < pr::kPhases; p++) phases += totals.phase[p];
    for (int k = 0; k < pr::kWaits; k++) waits += totals.wait[k];
    CHECK(waits == 0);
    CHECK(phases == 0);
    CHECK(totals.main_cpu_ms == 0);
    CHECK(totals.upload_mb == 0);
    CHECK(totals.uploads == 0);
    CHECK(totals.textures_gone == 0);
    CHECK(totals.late_wait_ms == 0);
    CHECK(totals.tex_frame_ms == 0);
    CHECK(totals.frame_sum == 16);   // (its own timing counts)
    start += frame;
    for (int p = 0; p < PROF_COUNT; p++) prof_ns[p] += frame;
    perf_frame(f, 0, 0);
    CHECK(totals.phase[0] == 1.0);
    CHECK(totals.main_cpu_ms == 1.0);
    CHECK(totals.uploads == frame);
    CHECK(totals.wait[pr::kWaitTranslate] == 1.0);
    CHECK(totals.late_wait_ms == 1.0);
    CHECK(totals.tex_frame_ms == 1.0);
}

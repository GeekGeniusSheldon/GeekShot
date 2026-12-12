// The frame trace (RX_VK_FRAME_TRACE, longshot_frames.csv) names the waits it could not show: its header is the old
// columns (scripts read them, in order) then the Breakdown's parts, the main thread's time, shown_ms and at_ns; a line has
// a value a column; and the counters are fed where the time is spent.
#include "check.h"
#include "source_text.h"
#include <algorithm>
#include <regex>
namespace {
// The string literals of a C++ text, joined, their "\n"s left out
std::string joined_literals(const std::string& text) {
    static const std::regex lit(R"re("((?:[^"\\]|\\.)*)")re");
    std::string out;
    for (std::sregex_iterator m(text.begin(), text.end(), lit), end; m != end; ++m) out += (*m)[1];
    for (size_t at; (at = out.find("\\n")) != std::string::npos;) out.erase(at, 2);
    return out;
}
size_t columns(const std::string& csv) { return (size_t)std::count(csv.begin(), csv.end(), ',') + 1; }
}  // namespace

TEST_CASE("the frame trace's header and lines") {
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp");
    const std::string before =
        "frame,ms,pipe_waits,pipe_wait_ms,left_out,translate_ms,uploads,upload_mb,textures,memsync_ms,pipelines_ms,"
        "uploads_ms,programs_ms,slot_wait_ms,gpu_behind_ms,draw_ms,desc_ms,cmds_ms,tex_lookup_ms,textures_gone";
    const std::string added =
        "late_wait_ms,readback_wait_ms,tex_frame_ms,"
        // (the Breakdown's parts, and the game's main thread: on the CPU, blocked, waiting for a virtual core)
        "game_ms,render_ms,gpu_wait_ms,pace_ms,wait_render_ms,wait_gpu_ms,wait_main_ms,main_cpu_ms,main_blocked_ms,main_vcore_ms,"
        // (the present on the host's clock: HOS_PROFILE=1's samples, presents.csv and events.txt share it)
        "shown_ms,shown_at_ns,at_ns,"
        // (longshot: the frame's side in an A/B within the run, HOS_AB, host/hos_ab.c; scripts/perf.py ab)
        "ab_side,create_ms,reuse_ms,astc_stage_ms,astc_record_ms,astc_view_ms,astc_flush_ms,astc_flushes,create_n,pool_reused,"
        "pool_new,pool_put,pool_idle,pool_destroyed,pool_holds,dead_waiting,compact_pass,pool_resized,"
        // (the main thread's CPU time in the acquire phase: the game side's frame of the mods, host/nn_vi.c)
        "acquire_cpu_ms";
    const size_t at = src_at(replay, "\"frame,ms,pipe_waits");
    REQUIRE(at != std::string::npos);
    const std::string header = joined_literals(replay.substr(at, replay.find(");", at) - at));
    CHECK(header == before + "," + added);
    // (a line: one conversion a column; its format's string pieces joined, as it may run over several lines)
    const size_t line_at = src_at(replay, "fprintf(trace, \"%llu,");
    REQUIRE(line_at != std::string::npos);
    std::string rest = replay.substr(line_at + std::string("fprintf(trace, ").size(), 4000);
    std::smatch m;
    REQUIRE(std::regex_search(rest, m, std::regex(R"re(^(\s*"(?:[^"\\]|\\.)*")+)re")));
    CHECK(columns(joined_literals(m.str(0))) == columns(header));
    for (const char* n : {"memory_late_wait_ns()", "texture_readback_wait_ns()", "texture_frame_ns()", "(late - l_late) / 1e6",
                          "(rb - l_rb) / 1e6", "(tf - l_tf) / 1e6", "l_gone = gone, l_late = late, l_rb = rb, l_tf = tf;",
                          "shown_wait_us.store(", "shown_wait_us.exchange(-1)", "shown_at_ns.store(", "shown_at_ns.exchange(0)",
                          "perf_measure.load(std::memory_order_relaxed) || frame_trace_on"}) {
        CAPTURE(n);
        CHECK(src_has(replay, n));
    }
}

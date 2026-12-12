// RX_VK_FRAME_LOG (vk_replay.cpp frame_log_present, the windowed and headless presents' writer): a CSV header, frames
// numbered from 0, the time since the first and between calls; no file at all while the switch is unset. One process a
// run (the switch is read once); the calls 20 ms apart.
#include "self_run.h"
#include "std_all.h"
#include "cut/framelog_present.inc"
static int run_case(const char*) {
    for (int i = 0; i < 3; i++) {
        if (i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        frame_log_present();
    }
    return 0;
}

TEST_CASE("frame log CSV: header, sequence, elapsed and interval times; nothing while disabled") {
    TempDir dir;
    const std::string csv = dir / "frames.csv";
    {
        ScopedEnv off("RX_VK_FRAME_LOG", nullptr);
        CHECK(run_self("run").status == 0);
        CHECK_MESSAGE(!std::filesystem::exists(csv), "a file without RX_VK_FRAME_LOG");
    }
    ScopedEnv on("RX_VK_FRAME_LOG", csv.c_str());
    CHECK(run_self("run").status == 0);
    REQUIRE_MESSAGE(std::filesystem::exists(csv), "RX_VK_FRAME_LOG set, no file");
    std::vector<std::string> lines;
    std::istringstream in(read_file(csv));
    for (std::string l; std::getline(in, l);) lines.push_back(no_cr(l));
    CAPTURE(read_file(csv));
    REQUIRE(lines.size() == 4);
    CHECK(lines[0] == "frame,time_s,frametime_ms");
    double t[3], ft[3];
    for (int i = 0; i < 3; i++) {
        int frame = -1;
        REQUIRE(std::sscanf(lines[i + 1].c_str(), "%d,%lf,%lf", &frame, &t[i], &ft[i]) == 3);
        CHECK(frame == i);
    }
    CHECK(t[0] == 0);
    CHECK(ft[0] == 0);
    CHECK_MESSAGE((ft[1] >= 19 && ft[2] >= 19), "the frame times are the time between the calls (20 ms)");
    CHECK(t[1] < t[2]);
}
LS_SELF_MAIN(run_case)

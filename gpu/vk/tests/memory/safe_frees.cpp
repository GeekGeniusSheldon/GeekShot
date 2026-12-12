// Frees counted in frames wait on the GPU's progress too: what the reactive mask, the temporal upscalers (DLSS, FSR 4
// through temporal_later) and the FSR 3 inputs let go (later, free_dead, cut) waits for the timeline value that followed
// it as well as its 4 frames, and never for a value of 0. With no window 4 frames are fewer than the 48 recordings the
// GPU may be behind: a hazard on every GPU when it runs late.
#include "check.h"

#include "std_all.h"

// ---- the replay's frame count and timeline, as a test sets them ----
static uint64_t frame_no = 0, retirement = 0, done = 0;
static uint64_t texture_frame_no() { return frame_no; }
static uint64_t vk_retirement_value() { return retirement; }
static uint64_t vk_timeline_completed() { return done; }

namespace reactive {
struct State {
#include "cut/frees_reactive_dead.inc"
    std::vector<Dead> dead;
};
State& st() { static State s; return s; }
#include "cut/frees_reactive.inc"
}  // namespace reactive
namespace temporal {
struct State {
#include "cut/frees_temporal_dead.inc"
    std::vector<Dead> dead;
};
State& st() { static State s; return s; }
#include "cut/frees_temporal.inc"
}  // namespace temporal
namespace fsr3_inputs {
struct State {
#include "cut/frees_fsr3_dead.inc"
    std::vector<Dead> dead;
};
State& st() { static State s; return s; }
#include "cut/frees_fsr3.inc"
}  // namespace fsr3_inputs

template <class Later, class Free> static void run(const char* name, Later later, Free free_dead) {
    CAPTURE(name);
    int freed = 0;
    frame_no = 10, retirement = 20, done = 0;
    later([&] { freed++; });
    frame_no = 15, done = 19;
    free_dead();
    CHECK_MESSAGE(freed == 0, "not freed before the timeline value that followed it, 5 frames on");
    done = 20;
    free_dead();
    CHECK_MESSAGE(freed == 1, "freed once the timeline is past it and its frames are");
    frame_no = 30, retirement = 40, done = 1000;
    later([&] { freed++; });
    frame_no = 34;
    free_dead();
    CHECK_MESSAGE(freed == 1, "still not before its frames, the timeline past it");
    frame_no = 35;
    free_dead();
    CHECK_MESSAGE(freed == 2, "freed at its frames, the timeline past it, as before");
    frame_no = 50, retirement = 0;
    later([&] { freed++; });
    frame_no = 5000, done = 5000;
    free_dead();
    CHECK_MESSAGE(freed == 2, "never freed on a value of 0 (no safe value)");
}

TEST_CASE("the later lists free on the GPU's progress") {
    run("reactive mask", [](std::function<void()> f) { reactive::later(std::move(f)); }, [] { reactive::free_dead(); });
    run("temporal upscalers", [](std::function<void()> f) { temporal::later(std::move(f)); }, [] { temporal::free_dead(false); });
    run("FSR 3 inputs", [](std::function<void()> f) { fsr3_inputs::later(std::move(f)); }, [] { fsr3_inputs::free_dead(); });
}

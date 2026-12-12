// DLSS 5's fallback and Off policy (vk_dlss.cpp neural_render's start, cut) on a fake clock: a missing DLL or a failure
// lets the model go once and leaves the upscaler's history alone; Off lets it go after two seconds, a new On resets that.
#include "check.h"
#include "std_all.h"
#include "fake_clock.h"
#include "gpu/vk/dlss_nr_support.h"
using namespace mkwvk;
using Clock = std::chrono::steady_clock;
Clock::time_point now{std::chrono::seconds(100)};
Clock::time_point fake_now() { return now; }
using VkCommandBuffer = int;
enum { NR_WAITING, NR_ACTIVE };
int g_nr_status = NR_ACTIVE;
struct State {
    struct { bool requested = true; } nr_controls;
    bool nr_requested = true, nr_running = true, nr_failed = false, nr_rejected = false;
    int nr_feature = 1, nr_inputs = 0, nr_comp = 0;
    unsigned long long nr_frames = 60;
    Clock::time_point nr_off_since{}, nr_last_check{};
} state;
State& st() { return state; }
void logf(const char*, ...) {}
int drops = 0, checks = 0;
dlss_nr::Issue issue = dlss_nr::Issue::none, supported = dlss_nr::Issue::none;
auto dlss_nr_issue() { return issue; }
void nr_issue_set(dlss_nr::Issue value) { issue = value; }
bool nr_preflight() {
    if (state.nr_failed) return false;
    if (now-state.nr_last_check >= std::chrono::seconds(1)) { state.nr_last_check=now; ++checks; issue=supported; }
    return !dlss_nr::blocking(issue);
}
void drop_nr() { ++drops; state.nr_feature = state.nr_inputs = state.nr_comp = 0; state.nr_running = false; }
namespace fake {
#include "cut/nr_policy.inc"
    (void)now; return true;
}
}  // namespace fake
fake::std::chrono::steady_clock::time_point fake::std::chrono::steady_clock::now() { return fake_now(); }
using fake::neural_render;
bool step(int millis = 17) {
    now += std::chrono::milliseconds(millis);
    bool reset = false;
    neural_render(0, 1280, 720, reset);
    return reset;
}
void fresh() {
    state = {}; drops = checks = 0;
    supported = issue = dlss_nr::Issue::none;
}
TEST_CASE("DLSS 5's fallback and Off: let go once, the history left alone, Off after two seconds") {
    fresh();
    CHECK((!step()));
    for (int frame = 0; frame < 600; ++frame) CHECK((!step()));
    CHECK((!drops && state.nr_running));
    fresh(); supported = dlss_nr::Issue::missing_runtime;
    CHECK((step())); CHECK((drops == 1));
    for (int frame = 0; frame < 600; ++frame) CHECK((!step()));
    CHECK((checks > 5 && drops == 1)); // Rechecking availability never restarts the model's history again.
    fresh(); state.nr_running = false; state.nr_feature = 0;
    supported = dlss_nr::Issue::missing_runtime;
    for (int frame = 0; frame < 600; ++frame) CHECK((!step()));
    CHECK((drops <= 1));
    fresh(); issue = dlss_nr::Issue::missing_runtime; state.nr_last_check = now;
    CHECK((step())); CHECK((drops == 1)); // UI notices a missing DLL between renderer probes.
    fresh(); state.nr_controls.requested = false;
    CHECK((step())); CHECK((drops == 0));
    CHECK((!step(1900) && drops == 0));
    CHECK((!step(101) && drops == 1));
    fresh(); state.nr_feature = 0; state.nr_inputs = 1; state.nr_controls.requested = false;
    step(); step(2100); CHECK((drops == 1 && !state.nr_inputs)); // Debug-only adapter resources also expire.
    fresh(); state.nr_controls.requested = false; step(); step(1900);
    state.nr_controls.requested = true; step(); // A new On resets the ordinary-Off grace timer.
    state.nr_controls.requested = false; step();
    CHECK((!step(1900) && drops == 0));
    CHECK((!step(101) && drops == 1));
}

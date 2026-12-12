// DLSS 5's (NR) checks and Retry (vk_dlss.cpp dlss_nr_check, nr_preflight, dlss_nr_pending, dlss_nr_idle; the start of
// vk_temporal.cpp temporal_idle; cut): a UI read or Retry never waits on the renderer's mutex, no probe a frame, a
// failure or a rejection cleared by Retry, and the recording thread's idle hook services Retry with NR off.
#include "check.h"
#include "std_all.h"
#include "gpu/vk/dlss_nr_support.h"
using namespace mkwvk;
struct State {
    std::mutex mu;
    bool nr_failed=false,nr_rejected=false;
    uint64_t nr_last_eval=0;
    std::chrono::steady_clock::time_point nr_last_check{};
} state;
State& st() { return state; }
std::atomic<bool> nr_refresh{false};
std::atomic<bool> nr_resources{false};
std::atomic<bool> nr_closing{false};   // (dlss_nr_close's: never set here, no exit)
std::atomic<uint64_t> nr_close_presents{0};
std::atomic<dlss_nr::Issue> issue{dlss_nr::Issue::missing_runtime};
auto dlss_nr_issue() { return issue.load(); }
void nr_issue_set(dlss_nr::Issue v) { issue=v; }
int probes=0;
bool refreshed=false;
dlss_nr::Issue available=dlss_nr::Issue::none;
auto nr_check_locked(bool refresh) { ++probes; refreshed=refresh; return available; }
bool temporal_wanted() { return false; }
uint64_t texture_frame_no() { return 0; }
void drop_nr() { CHECK((false)); }
#include "cut/nr_actions.inc"
namespace chain {
struct State { std::mutex mu; std::atomic<bool> holding{false}; } state;
State& st() { return state; }
bool dlss_nr_pending() { return ::dlss_nr_pending(); }
void dlss_nr_idle() { ::dlss_nr_idle(); }
bool dlss_nr_closing() { return ::nr_closing.load(); }   // (no exit here: the closing branch is gpu/vk/tests/dlss/nr_exit.cpp's)
void free_dead(bool) { CHECK((false)); }
void dlss_fg_let_go() { CHECK((false)); }
#include "cut/temporal_idle_start.inc"
}
}

TEST_CASE("DLSS 5's checks never wait on the renderer's lock; Retry serviced by the idle hook") {
    // Neither a periodic UI read nor Retry waits on the renderer's non-recursive mutex.
    state.mu.lock();
    std::thread ui([] {
        CHECK((dlss_nr_check(false)==dlss_nr::Issue::missing_runtime));
        CHECK((dlss_nr_check(true)==dlss_nr::Issue::missing_runtime));
    });
    ui.join(); state.mu.unlock();
    CHECK((probes==0 && nr_refresh));
    CHECK((nr_preflight() && probes==1 && refreshed));
    CHECK((nr_preflight() && probes==1)); // no capability or filesystem query per frame
    state.nr_failed=true; issue=dlss_nr::Issue::render_failed;
    CHECK((!nr_preflight() && probes==1));
    dlss_nr_check(true);
    CHECK((nr_preflight() && probes==2 && !state.nr_failed));
    state.nr_rejected=true;
    state.nr_last_check={};
    CHECK((nr_preflight() && issue==dlss_nr::Issue::configuration_rejected));
    available=dlss_nr::Issue::unsupported_gpu; dlss_nr_check(true);
    CHECK((!nr_preflight() && issue==available));
    // The recording-thread idle hook services Retry even without NR resources or an active upscaler.
    const int before=probes;
    available=dlss_nr::Issue::none;
    dlss_nr_check(true); CHECK((dlss_nr_pending()));
    chain::temporal_idle(); CHECK((!dlss_nr_pending() && probes==before+1 && issue==available));
    chain::temporal_idle(); CHECK((probes==before+1)); // Off fast path does no repeated probing.
}

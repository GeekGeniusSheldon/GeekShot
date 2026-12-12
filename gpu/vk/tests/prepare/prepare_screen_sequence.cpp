// The two ways a start prepares the shaders (vk_main.cpp, cut: the preparing screen's worker and the console start) run the same
// steps: an update makes the shipped state list's pipelines before precompile_run, then the rest in the background.
#include "check.h"
#include "std_all.h"
#include <cstddef>
static std::string calls;
static bool is_update, stopped;
typedef void (*Progress)(size_t, size_t);
static bool prepare_is_update() { return is_update; }
static void prepare_guess(size_t* g) { g[0] = g[1] = g[2] = 0; }
static bool prepare_run(Progress, bool) { calls += "prepare "; return true; }
static bool predict_pending() { return false; }
static bool compile_all() { return true; }   // (Compile shaders on All: the prediction is not left out)
static bool prepare_stopped() { return stopped; }
static void predict_run(Progress) { calls += "predict "; }
static void state_list_run() { calls += "state_list "; }
static void precompile_run(Progress) { calls += "precompile "; }
static void pipeline_cache_save(bool) { calls += "save "; }
static void prepare_background() { calls += "background "; }
static void SetEvent(void*) {}
static void* prep_ended;
static std::atomic<size_t> prep_guess[3], prep_done, prep_total;
static std::atomic<bool> prep_skip[2], prep_finished;
static std::atomic<int> prep_stage;
static void prep_progress(size_t, size_t) {}
static void progress(size_t, size_t) {}

static void screen() {
#include "cut/prepare_screen_steps.inc"
}
static void console() {
#include "cut/prepare_console_steps.inc"
}

static std::string run(void (*f)(), bool update, bool stop) {
    calls.clear(), is_update = update, stopped = stop;
    f();
    return calls;
}

TEST_CASE("the screen's worker and the console start run the same steps") {
    for (auto f : {screen, console}) {
        CAPTURE(f == screen ? "screen" : "console");
        const std::string u = run(f, true, false);   // (an update: the state list before the precompile, then the background)
        CHECK(u.find("state_list precompile ") != std::string::npos);
        CHECK(u.find("background") != std::string::npos);
        CHECK((u.find("prepare ") == std::string::npos && u.find("predict ") == std::string::npos));
        const std::string n = run(f, false, false);
        CHECK((n.find("state_list") == std::string::npos && n.find("background") == std::string::npos && n.find("precompile ") != std::string::npos));
    }
    const std::string s = run(screen, true, true);   // (the window closed: no state list, no precompile)
    CHECK((s.find("state_list") == std::string::npos && s.find("precompile") == std::string::npos));
}

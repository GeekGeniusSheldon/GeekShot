// The headset's start and close (vk_headset.cpp, with its own lock, flag and thread): closed while the session is made,
// before the start, after it, or twice at once; once close is asked no thread starts. A process each.
#include "gpu/vk/thread_stack.h"   // (the cut starts its threads on it)
#include "std_all.h"
#include <future>
#include "self_run.h"
#define NEED(x) do { if (!(x)) { std::printf("FAIL %s, line %d: %s\n", scenario, __LINE__, #x); return 1; } } while (0)
const char* scenario = "";
struct State {
    std::thread thread;
    std::promise<void> ended;
    std::atomic<bool> closing{false};
};
State* now;
State& st() { return *now; }
std::atomic<bool> on_flag{false}, wanted{false};
inline bool on() { return on_flag.load(std::memory_order_relaxed); }
#include "cut/headset_life.inc"
constexpr auto kCloseWait = std::chrono::seconds(2);
enum { log_warn = 1 };
void logf_at(int, const char*) {}

// (the stand-in thread: runs until the close asks it to end, 1 s at most, as the headset's)
std::atomic<int> runs{0}, ends{0}, let_gos{0}, sessions{0};
bool close_in_start = false;
void run() {
    ++runs;
    State& s = st();
    for (int i = 0; i < 200 && !s.closing.load(std::memory_order_acquire); i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    on_flag.store(false, std::memory_order_relaxed);
    ++ends;
    s.ended.set_value();
}
void let_go() { ++let_gos; wanted = false; }
void close();
bool make_session() { ++sessions; if (close_in_start) close(); return true; }   // (the window closed while the session was made)
#include "cut/headset_start_close.inc"
void fresh(const char* name, bool in_start) {
    scenario = name;
    now = new State;
    on_flag = false, wanted = true, close_asked = false, close_in_start = in_start;
    runs = ends = let_gos = sessions = 0;
}
void settled() { std::this_thread::sleep_for(std::chrono::milliseconds(50)); }
static int run_case(const char* c) {
    if (!std::strcmp(c, "exit")) {   // (an exit that skips the close, the thread running: the process must end with its code)
        fresh("an exit that skips the close", false);
        start();
        NEED(runs.load() <= 1);
        std::exit(7);
    }
    fresh("closed while the session is made", true);
    start();
    settled();
    NEED(runs == 0);   // (no thread started after the close)
    NEED(let_gos == 1 && !on());
    fresh("closed before the start", false);
    close();
    start();
    settled();
    NEED(runs == 0 && sessions == 0);   // (no session made for a game already closing)
    fresh("started, then closed", false);
    start();
    close();
    NEED(runs == 1 && ends == 1 && !on());   // (ended before close returned: joined)
    fresh("two closes at once", false);
    start();
    std::thread a([] { close(); }), b([] { close(); });
    a.join(), b.join();
    NEED(runs == 1 && ends == 1 && !on());
    return 0;
}

TEST_CASE("no thread after a close, one joined at it; an exit that skips the close ends with its code") {
    const SelfRun r = run_self("cases");
    CHECK_MESSAGE(r.status == 0, r.out);
    CHECK(run_self("exit").status == 7);
}
LS_SELF_MAIN(run_case)

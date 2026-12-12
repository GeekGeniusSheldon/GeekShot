// DLSS Frame Generation (NGX) at the exit (vk_dlss.cpp dlss_fg_close, called by vk_main.cpp mkwvk_close_asked): the
// feature let go before the process exits, once the GPU is done with every frame that used it (recorded, not yet
// submitted, too: the device was lost as the player quit); not made again; bounded waits (0.5 s, 2 s); a stalled lock never
// waited for. The real code (cut) against a fake renderer whose GPU finishes two submissions later.
#include "check.h"
#include "std_all.h"
struct NVSDK_NGX_Handle { bool released = false; };
struct NVSDK_NGX_Parameter { int x = 0; };
struct Recording { std::vector<NVSDK_NGX_Handle*> uses; uint64_t signal = 0; };
using VkCommandBuffer = Recording*;
std::deque<Recording> sent;         // (submitted, not done yet)
Recording cur;                      // (frame generation's own recording, not submitted yet)
bool cur_open = false, gpu_stuck = false;
uint64_t frame_no = 0, signaled = 0, completed = 0;
int ran_on_released = 0;
void gpu_run(size_t behind) {
    while (!gpu_stuck && sent.size() > behind) {
        for (NVSDK_NGX_Handle* f : sent.front().uses) ran_on_released += f->released;
        if (sent.front().signal) completed = sent.front().signal;
        sent.pop_front();
    }
}
void submit(Recording r) { sent.push_back(std::move(r)); gpu_run(2); }
uint64_t texture_frame_no() { return frame_no; }
uint64_t vk_retirement_value() { return signaled + 1; }   // (as vk_replay.cpp: a signal after every recording so far)
uint64_t vk_timeline_completed() { return completed; }
bool nr_closing = false;
std::atomic<uint64_t> nr_close_presents{0};
bool dlss_nr_pending() { return false; }
bool dlss_nr_closing() { return nr_closing; }
void dlss_nr_idle() { if (nr_closing) ++nr_close_presents; }   // (DLSS 5's own is gpu/vk/tests/dlss/nr_exit.cpp's)
void dlss_fg_let_go();
namespace tp {   // (vk_temporal.cpp's chain state: its lock, its frees in waiting)
struct Dead { uint64_t frame, value; std::function<void()> fn; void free() { fn(); } };
struct State { std::mutex mu; std::atomic<bool> holding{false}; std::vector<Dead> dead; };
State& st() { static State s; return s; }
#include "cut/fg_exit_temporal.inc"
#include "cut/temporal_idle_start.inc"
}
}  // namespace tp
void temporal_later(std::function<void()> f) { tp::later(std::move(f)); }
void temporal_later_unheld(std::function<void()> f) {   // (dlss_fg_idle's: the chain's lock taken there, as vk_temporal.cpp's)
    std::lock_guard lk(tp::st().mu);
    tp::later(std::move(f));
    tp::st().holding = true;
}
using VkImage = int;
using VkImageView = int;
using VkBuffer = int;
using VmaAllocation = int*;
enum VkFormat { VK_FORMAT_UNDEFINED };
constexpr int VK_NULL_HANDLE = 0;
struct DlssFgHud;
enum { FG_SKIP_OFF };
int skip(int) { return 0; }
bool possible = true, asked = true, closing_started = false;
bool fg_possible() { return possible; }
bool fg_asked() { return asked; }
struct { std::mutex present_mu, present_queue_mu, presenter_queue_mu; } dev;
using QueueMutex = std::mutex;
namespace mkwvk { namespace rec { enum { B_QUEUE_LOCK }; bool settle_parts(int, uint64_t) { return true; } } }
void device_wait_idle_locked() { gpu_run(0); }   // (what was submitted, done: not what is recorded alone)
int made = 0, released = 0, params_freed = 0, evaluated_after_close = 0, sleeps = 0, freed_in_use = 0;
std::string last_log;
void logf(const char* fmt, ...) { char b[512]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a); last_log = b; }
void NVSDK_NGX_VULKAN_ReleaseFeature(NVSDK_NGX_Handle* f) {
    ++released;
    f->released = true;
    const auto in_use = [f](const Recording& r) { for (auto* u : r.uses) if (u == f) return true; return false; };
    bool used = cur_open && in_use(cur);
    for (const Recording& r : sent) used |= in_use(r);
    freed_in_use += used;
}
void NVSDK_NGX_VULKAN_DestroyParameters(NVSDK_NGX_Parameter* p) { ++params_freed; delete p; }
#include "cut/fg_image.inc"
;
#include "cut/fg_hint.inc"
;
[[maybe_unused]] constexpr int kFgUirChangesOff = 6;
#include "cut/fg_struct.inc"
;
#include "cut/fg_fgs.inc"
void fg_make(Fg& g) {
    g.feature = new NVSDK_NGX_Handle;   // (kept to the end of the test, so a late use is seen, not a crash)
    g.held = true;
    if (!g.params) g.params = new NVSDK_NGX_Parameter;
}
#include "cut/fg_release.inc"
#include "cut/fg_frames.inc"
    if (!g.feature) { fg_make(g); ++made; }
    cmd->uses.push_back(g.feature);
    if (closing_started) ++evaluated_after_close;
    return 1;
}
#include "cut/fg_idle.inc"
#include "cut/fg_let_go.inc"
// (time for the close's wait: each sleep, the renderer submits what it recorded and draws a frame, when it is drawing)
std::chrono::steady_clock::time_point clock_now{std::chrono::seconds(100)};
std::chrono::steady_clock::time_point fake_now() { return clock_now; }
bool rendering = true, fixed = true;
std::function<void()> on_recorded, on_sleep;
void submit_cur() {
    if (!cur_open) return;
    cur_open = false;
    submit(std::move(cur));   // (vk_replay.cpp do_present: submit_recording(g, false), no signal of its own)
    cur = {};
}
void frame() {   // (vk_replay.cpp do_present)
    if (!rendering) return;
    submit_cur();
    ++frame_no;
    tp::temporal_idle();
    Recording game;
    game.signal = ++signaled;
    submit(std::move(game));
    if (fixed) {
        cur_open = true;
        dlss_fg_frames(&cur, 0, 0, VK_FORMAT_UNDEFINED, 3440, 1440, 1, nullptr, nullptr, true, frame_no, nullptr);
        if (on_recorded) { auto f = std::move(on_recorded); on_recorded = nullptr; f(); }   // (the lock let go, not submitted yet)
        submit_cur();
    } else {
        dlss_fg_idle();
    }
}
void fake_sleep(int ms) {
    if (on_sleep) { auto f = std::move(on_sleep); on_sleep = nullptr; f(); }
    ++sleeps; clock_now += std::chrono::milliseconds(ms);
    if (rendering) submit_cur();
    frame();
    if (sleeps > 5000) { std::printf("FAIL: the close still waits after 10 s (no stop)\n"); std::exit(1); }   // (not a hang)
}
// (the close's clock and sleeps are the test's: std:: inside namespace fake is a std whose steady_clock and sleep_for are)
#include "fake_clock.h"
namespace fake {
#include "cut/fg_close.inc"
}  // namespace fake
fake::std::chrono::steady_clock::time_point fake::std::chrono::steady_clock::now() { return fake_now(); }
void fake::std::this_thread::sleep_for(::std::chrono::milliseconds d) { fake_sleep(int(d.count())); }
void close_asked() { closing_started = true; nr_closing = true; fake::dlss_fg_close(); }   // (mkwvk_close_asked: dlss_nr_close first)
void fresh(int frames_first) {
    sent.clear(); cur = {}; cur_open = false; gpu_stuck = false;
    frame_no = signaled = completed = 0;
    ran_on_released = freed_in_use = 0;
    nr_closing = false; nr_close_presents = 0;
    tp::st().dead.clear(); tp::st().holding = false;
    Fg& g = fgs();
    g.~Fg();
    new (&g) Fg;
    possible = asked = rendering = fixed = true; closing_started = false;
    made = released = params_freed = evaluated_after_close = sleeps = 0;
    on_recorded = on_sleep = nullptr;
    last_log.clear();
    for (int i = 0; i < frames_first; ++i) frame();
}
void gone(const char* what) {   // (let go, safely)
    for (int i = 0; i < 30; ++i) frame();
    gpu_run(0);
    CHECK_MESSAGE((ran_on_released == 0), what);
    CHECK_MESSAGE((freed_in_use == 0), "freed only once the GPU is done with every frame that used it");
    CHECK_MESSAGE((released == 1 && params_freed == 1 && !fgs().feature && !fgs().params), "its feature and parameters let go, once");
    CHECK_MESSAGE((made == 1 && evaluated_after_close == 0), "not made or run again after the close");
    CHECK_MESSAGE((last_log.find("let go for the exit") != std::string::npos), "the exit's release said in the log");
}
TEST_CASE("DLSS FG let go at the exit once its frames are done on the GPU, and not made again") {
    // The bug: the close comes with a frame recorded (DLSS FG's lock let go) and not submitted yet
    fresh(60);
    CHECK_MESSAGE((made == 1), "DLSS FG's feature made in play");
    on_recorded = close_asked;
    frame();
    gone("a frame recorded before the close ran on a feature already freed");
    // The close between two frames
    fresh(60);
    close_asked();
    CHECK_MESSAGE((released == 1), "let go before the close returns");
    gone("a frame ran on a feature already freed");
    // Frame generation set to Off or Auto in the moment of the close (dlss_fg_idle): the parameters go with the presents
    fresh(60);
    on_sleep = [] { fixed = false; };
    close_asked();
    gone("let go at the exit with frame generation turned off then");
    // Off before the exit: its feature went then; only its parameters are left, freed with no wait
    fresh(60);
    fixed = false;
    for (int i = 0; i < 10; ++i) frame();
    CHECK_MESSAGE((released == 1), "Off lets the feature go in play, as before");
    close_asked();
    CHECK_MESSAGE((sleeps == 0 && params_freed == 1 && released == 1), "its parameters alone freed, with no wait");
    // Quit immediately after Off, with the GPU still using the retired feature.
    fresh(60);
    fixed = false;
    frame();
    CHECK_MESSAGE((released == 0), "Off deferred the release while the GPU is behind");
    close_asked();
    CHECK_MESSAGE((sleeps > 0 && released == 1 && params_freed == 1), "close waited for the Off retirement");
    gone("the Off retirement was released while its frames were in flight");
    // More than one Off retirement can be pending when the exit is asked for.
    fresh(60);
    gpu_stuck = true;
    fixed = false; frame();
    fixed = true; frame();
    fixed = false; frame();
    CHECK_MESSAGE((made == 2 && released == 0), "two features retired with the GPU behind");
    on_sleep = [] { gpu_stuck = false; };
    close_asked();
    CHECK_MESSAGE((sleeps > 0 && released == 2 && params_freed == 1 && freed_in_use == 0 && ran_on_released == 0), "close waited for both Off retirements and released them safely");
    // DLSS FG not chosen (the Frame generation by row) with its feature still there: let go by the frames
    fresh(60);
    asked = false;
    close_asked();
    gone("let go at the exit with DLSS FG not chosen");
    // Never made this run, and turned off for it: no wait, no line
    for (const bool may : {true, false}) {
        fresh(0);
        fixed = false, possible = may;
        for (int i = 0; i < 60; ++i) frame();
        close_asked();
        CHECK_MESSAGE((sleeps == 0 && released == 0 && params_freed == 0 && last_log.empty()), "never made: no wait and no line");
    }
    // Asked to close twice (Quit, then the window's close): once is enough
    fresh(60);
    close_asked();
    const int once = sleeps;
    close_asked();
    CHECK_MESSAGE((sleeps == once && released == 1), "a second close waits for nothing");
    // A renderer that stopped presenting (hung, or Windows ending the session): left 0.5 s after its last frame
    fresh(60);
    rendering = false;
    auto started = clock_now;
    close_asked();
    CHECK_MESSAGE((clock_now - started >= std::chrono::milliseconds(500) && clock_now - started < std::chrono::milliseconds(520)), "the wait ends 0.5 s after the last frame presented");
    CHECK_MESSAGE((released == 0 && last_log.find("no frame presented for 0.5 s") != std::string::npos), "left to the process's end, and said so");
    const int stalled = sleeps;
    close_asked();
    CHECK_MESSAGE((sleeps == stalled), "a second close after one that gave up waits for nothing");
    // Frames still presented, the GPU never done with them: left after 2 s at most, nothing freed under it
    fresh(60);
    gpu_stuck = true;
    started = clock_now;
    close_asked();
    CHECK_MESSAGE((clock_now - started >= std::chrono::seconds(2) && clock_now - started < std::chrono::milliseconds(2020)), "the wait ends after 2 s when the GPU is not done");
    CHECK_MESSAGE((released == 0 && last_log.find("not done on the GPU within 2 s") != std::string::npos), "left to the process's end, and said so");
    // The recording thread stalled inside NVIDIA's code with DLSS FG's lock held: the close still ends, and never waits for it
    fresh(60);
    rendering = false;
    std::atomic<bool> held{false}, let_lock_go{false}, close_returned{false};
    std::thread recorder([&] {
        std::lock_guard lk(fgs().mu);
        held = true;
        while (!let_lock_go) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    while (!held) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::thread([&] {   // (a close that waits for the lock never returns: fail rather than hang)
        for (int i = 0; i < 5000 && !close_returned; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!close_returned) { std::printf("FAIL: the close waits for DLSS FG's lock, held by a stalled recording thread\n"); std::fflush(stdout); std::_Exit(1); }
    }).detach();
    started = clock_now;
    close_asked();
    close_returned = true;
    CHECK_MESSAGE((clock_now - started >= std::chrono::milliseconds(500) && clock_now - started < std::chrono::milliseconds(520)), "with the lock held, the wait still ends 0.5 s after the last frame presented");
    let_lock_go = true;
    recorder.join();
    rendering = true;
    for (int i = 0; i < 30; ++i) frame();
    CHECK_MESSAGE((made == 1 && evaluated_after_close == 0 && freed_in_use == 0), "not run again after a close that found the lock held");
    // Never made, the lock only busy at the close's first look (the menu asking NGX): no line
    fresh(0);
    fixed = false;
    for (int i = 0; i < 60; ++i) frame();
    held = false; let_lock_go = false;
    std::thread probe([&] {
        std::lock_guard lk(fgs().mu);
        held = true;
        while (!let_lock_go) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    while (!held) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    on_sleep = [&] { let_lock_go = true; probe.join(); };
    close_asked();
    CHECK_MESSAGE((released == 0 && last_log.empty()), "nothing said when DLSS FG was never made and its lock was only busy");
}

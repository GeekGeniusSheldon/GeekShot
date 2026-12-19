// DLSS Frame Generation through Streamline, the exit and giving up (vk_dlssg.cpp's own State, runs, token, set_dlssg,
// dlssg_marker, dlssg_sleep, dlssg_shutdown and dlssg_before_present, over a stand-in Streamline whose Reflex sleep blocks
// until let go; each case a process of its own, the exit happening once):
//   order:           a sleep under way when the window closes: the exit waits for it with the present lock free, lets
//                    nothing in, then the recorder's parts, idle, DLSS-G off, slShutdown, in that order; the locks stay
//                    held; a second close does nothing
//   stuck_present:   a present that does not end: the exit gives up after its wait, Streamline left as it is, nothing held
//   stuck_sleep:     a sleep that does not end: likewise, and the present lock never taken
//   gave_up:         Streamline loaded and given up on this GPU: no call to its features; the exit still shuts it down
//   not_loaded:      without Streamline's loader the exit does nothing, takes no lock and leaves the close to vk_main.cpp
//   no_engine:       the Upscaler's engine not running: Streamline gives up on a game frame, not under the menu
//   upscaler_change: under Streamline an Upscaler other than DLSS or DLAA waits for the restart (the temporal chain's and
//                    FSR 3.1's choice cut from vk_temporal.cpp and vk_fsr3.cpp)
#include "std_all.h"
#include <condition_variable>
#include "dlssg_rules.h"
#include "upscaler_rows.h"
#include "xess_rules.h"
#include "self_run.h"
// (a case runs in a child of its own, the exit happening once: a failure ends it with 1)
#define FX_CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using HMODULE = void*;
namespace fx {
void note(const std::string& e);
}
namespace mkwvk::rec {   // (vk_recorder.h's: the parts handed to the recorder, submitted before the queue's lock is tried)
enum Bound { B_QUEUE_LOCK };
inline bool settle_parts(Bound, uint64_t) {
    fx::note("settle");
    return true;
}
}  // namespace mkwvk::rec
namespace sl {
enum class Result { eOk, eErrorNotInitialized };
struct FrameToken { uint32_t index = 0; operator uint32_t() const { return index; } };
enum class PCLMarker { eSimulationStart, eSimulationEnd, eRenderSubmitStart, eRenderSubmitEnd, ePresentStart, ePresentEnd };
enum class DLSSGMode { eOff, eOn };
enum class DLSSGFlags : uint32_t { eRetainResourcesWhenOff = 1 };
struct DLSSGOptions { DLSSGMode mode = DLSSGMode::eOff; uint32_t numFramesToGenerate = 1; DLSSGFlags flags{}; };
struct ViewportHandle { ViewportHandle(int) {} };
struct DLSSGState { uint64_t numFramesActuallyPresented = 0; uint32_t status = 0; };
}  // namespace sl
#define SL_FAILED(r, f) sl::Result r = f; r != sl::Result::eOk
#define SL_SUCCEEDED(r, f) sl::Result r = f; r == sl::Result::eOk
using PFun_slInit = sl::Result();
using PFun_slIsFeatureSupported = sl::Result();
using PFun_slSetTagForFrame = sl::Result();
using PFun_slSetConstants = sl::Result();
using PFun_slGetFeatureFunction = sl::Result();
using PFun_slGetNewFrameToken = sl::Result(sl::FrameToken*& token, const uint32_t* frameIndex);
using PFun_slDLSSGSetOptions = sl::Result(const sl::ViewportHandle& viewport, const sl::DLSSGOptions& options);
using PFun_slDLSSGGetState = sl::Result(const sl::ViewportHandle& viewport, sl::DLSSGState& state, const void* options);
using PFun_slReflexSetOptions = sl::Result();
using PFun_slReflexSleep = sl::Result(const sl::FrameToken& frame);
using PFun_slPCLSetMarker = sl::Result(sl::PCLMarker marker, const sl::FrameToken& frame);
using PFun_slShutdown = sl::Result();
namespace fx {
namespace dlssg_rules = ::mkwvk::dlssg_rules;
namespace upscaler_spec = ::mkwvk::upscaler_spec;
struct ActiveUpscaler {
    upscaler_spec::Upscaler engine = upscaler_spec::Upscaler::Game;
    bool force_native_aa = false;
    bool operator==(const ActiveUpscaler&) const = default;
};
#include "cut/dlssg_marker_enum.inc"
;
std::chrono::milliseconds kExitWait{5000};
// (what happened, in order: Streamline's calls, the device's idle, a present that does not end)
std::mutex ev_mu;
std::condition_variable ev_cv;
std::vector<std::string> events, logs;
bool sleep_go = false, let_go = false;
void note(const std::string& e) {
    {
        std::lock_guard l(ev_mu);
        events.push_back(e);
    }
    ev_cv.notify_all();
}
int at(const std::string& e) {   // (its first place, -1 when it did not happen)
    std::lock_guard l(ev_mu);
    for (size_t i = 0; i < events.size(); i++)
        if (events[i] == e) return (int)i;
    return -1;
}
int count(const std::string& e) {
    std::lock_guard l(ev_mu);
    int n = 0;
    for (const auto& x : events) n += x == e;
    return n;
}
size_t size() {
    std::lock_guard l(ev_mu);
    return events.size();
}
std::string event(size_t i) {
    std::lock_guard l(ev_mu);
    return events.at(i);
}
bool seen(const std::string& e) {   // (waited for, 5 s at most)
    std::unique_lock l(ev_mu);
    return ev_cv.wait_for(l, std::chrono::seconds(5), [&] {
        for (const auto& x : events)
            if (x == e) return true;
        return false;
    });
}
void release(bool& flag) {
    {
        std::lock_guard l(ev_mu);
        flag = true;
    }
    ev_cv.notify_all();
}
void logf(const char* f, ...) {
    char b[512];
    va_list a;
    va_start(a, f);
    std::vsnprintf(b, sizeof b, f, a);
    va_end(a);
    std::lock_guard l(ev_mu);
    logs.push_back(b);
}
bool logged(const char* part) {
    std::lock_guard l(ev_mu);
    for (const auto& x : logs)
        if (x.find(part) != std::string::npos) return true;
    return false;
}
std::mutex present_image_mu;
struct {
    void* device = &present_image_mu;
    std::mutex present_mu;
    std::atomic<bool> closing{false};   // (vk_internal.h: the window is closing, no swapchain is made again)
    struct { bool game_row_fsr3 = false; } policy;   // (device_policy.h: the row as saved)
} dev;
bool device_idle_for_probe_locked() { note("idle"); return true; }
void present_probe_retire() {}
// (the rows, the Insert menu (vk_ui.h's ui_modal, #3208), the FPS counter and the temporal chain's engine: vk_temporal.h)
struct { int framegen = 0, framegen_by = 0, dlss = 0, resolution = 0, reflex = 0; } opts;
// (the game's settings snapshot, settings_apply.h: the DLSS FG through setting as rows_now reads it)
struct { int dlss_fg_through = 0; } settings_snapshot;
const auto& settings_now() { return settings_snapshot; }
bool menu_open = false, engine_runs = true;
bool ui_modal() { return menu_open; }
void note_shown_frame(bool, int) {}
// (the temporal chain's engines on an NVIDIA RTX GPU: DLSS and DLAA while engine_runs, AMD FSR 3.1 and Intel XeSS, not FSR 4.
// vk_temporal.cpp's temporal_mode and vk_fsr3.cpp's choice of FSR 3.1 are their own, cut below)
namespace upscaler_rows = ::mkwvk::upscaler_rows;
namespace scale_twelfth = ::mkwvk::scale_twelfth;
namespace ur = upscaler_rows;
namespace xess_rules = ::mkwvk::xess_rules;
enum DlssWhy { DLSS_OK, DLSS_NO_RUNTIME };
enum FsrWhy { FSR_OK, FSR_NO_MODEL };
enum XessWhy { XESS_OK };
DlssWhy dlss_why() { return engine_runs ? DLSS_OK : DLSS_NO_RUNTIME; }
bool dlss_fg_runtime_found() { return true; }   // (NGX's DLSS-G runtime there: the DLSS FG through setting as saved, rows_now)
FsrWhy fsr4_why() { return FSR_NO_MODEL; }
XessWhy xess_why() { return XESS_OK; }
bool sgsr2_supported() { return true; }
namespace fsr3 {
bool supported() { return true; }
}  // namespace fsr3
int env_switch(const char* name) {
    const char* e = getenv(name);
    return e && *e ? atoi(e) : -1;
}
int dlssg_upscaler(int row);
bool fsr3_chosen();
bool fsr3_on_chain();
bool fsr3_wanted();
#include "cut/temporal_chain.inc"
#include "cut/fsr3_choice.inc"
#include "cut/dlssg_state_struct.inc"
;
#include "cut/dlssg_state.inc"
#include "cut/dlssg_loaded_active.inc"
int limits_off = 0;   // (Reflex's frame limit taken off)
void apply_reflex(bool on, uint32_t) { limits_off += !on; }
#include "cut/dlssg_exit.inc"
// (the stand-in SDK)
sl::FrameToken tokens[64];
uint32_t next_token = 0;
sl::Result fake_token(sl::FrameToken*& t, const uint32_t*) {
    tokens[next_token % 64].index = next_token;
    t = &tokens[next_token++ % 64];
    return sl::Result::eOk;
}
sl::Result fake_sleep(const sl::FrameToken&) {
    note("sleep in");
    {
        std::unique_lock l(ev_mu);
        ev_cv.wait(l, [] { return sleep_go; });
    }
    note("sleep out");
    return sl::Result::eOk;
}
sl::Result fake_marker(sl::PCLMarker, const sl::FrameToken&) {
    note("marker");
    return sl::Result::eOk;
}
sl::Result fake_options(const sl::ViewportHandle&, const sl::DLSSGOptions& o) {
    note(o.mode == sl::DLSSGMode::eOff ? "off" : "on");
    return sl::Result::eOk;
}
sl::Result fake_state(const sl::ViewportHandle&, sl::DLSSGState&, const void*) { return sl::Result::eOk; }
sl::Result fake_shutdown() {
    note("slShutdown");
    return sl::Result::eOk;
}
bool closing() {
    std::lock_guard l(st().mu);
    return st().closing;
}
bool its_close = false;     // (the last dlssg_shutdown's answer: the close is Streamline's, not vk_main.cpp's)
double timed_shutdown() {   // (seconds)
    const auto t0 = std::chrono::steady_clock::now();
    its_close = dlssg_shutdown();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}
}  // namespace fx
using namespace fx;
static int run_case(const char* name) {
    const std::string mode = name;
    State& s = st();
    s.loaded = mode != "not_loaded", s.active = s.loaded && mode != "gave_up", s.ready = true;
    s.new_token = fake_token, s.reflex_sleep = fake_sleep, s.pcl_marker = fake_marker;
    s.dlssg_set_options = fake_options, s.dlssg_get_state = fake_state, s.shutdown = fake_shutdown;
    s.mode = s.active ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff, s.frames = 1;
    dlssg_marker(DLSSG_SIM_END);   /* while Streamline makes the frames, a marker goes to it; never otherwise */
    FX_CHECK(count("marker") == (s.active ? 1 : 0));
    if (mode == "gave_up" || mode == "not_loaded") {
        release(sleep_go);
        dlssg_sleep();
        FX_CHECK(size() == 0);   /* no token, no sleep, no marker */
        FX_CHECK(timed_shutdown() < 1.0);
        if (mode == "gave_up") {   /* Streamline's loader is still the renderer's: shut down all the same, DLSS-G off already */
            FX_CHECK(its_close && dev.closing.load());
            FX_CHECK(at("settle") == 0 && at("idle") == 1 && at("slShutdown") == 2 && size() == 3);
            bool held = false;   /* asked from another thread: this one holds them */
            std::thread([&] { held = !present_image_mu.try_lock() && !dev.present_mu.try_lock(); }).join();
            FX_CHECK(held);
        } else {
            FX_CHECK(size() == 0 && !closing() && !its_close && !dev.closing.load());   /* the close is vk_main.cpp's own */
            FX_CHECK(present_image_mu.try_lock() && dev.present_mu.try_lock());
            present_image_mu.unlock(), dev.present_mu.unlock();
        }
        std::printf("PASS: %s\n", mode == "gave_up" ? "given up on this GPU, nothing goes to Streamline's features and the exit shuts it down"
                                                    : "without Streamline's loader the exit does nothing");
    } else if (mode == "order") {
        std::thread sleeper([] { dlssg_sleep(); });   /* the presentation thread, in Reflex's sleep */
        FX_CHECK(seen("sleep in"));
        std::thread closer([] { (void)dlssg_shutdown(); });   /* the window's thread: the window closed */
        while (!closing()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        FX_CHECK(dev.closing.load());   /* no swapchain is made from the close on */
        const size_t began = size();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        /* it waits for the sleep, with the present lock and the queue's free: the sleeping thread presents next */
        FX_CHECK(at("idle") < 0 && at("off") < 0 && at("slShutdown") < 0);
        FX_CHECK(present_image_mu.try_lock());
        present_image_mu.unlock();
        FX_CHECK(dev.present_mu.try_lock());
        dev.present_mu.unlock();
        /* nothing is let in meanwhile: no marker, no other sleep */
        dlssg_marker(DLSSG_PRESENT_START);
        dlssg_sleep();
        FX_CHECK(size() == began);
        release(sleep_go);
        sleeper.join();
        closer.join();
        /* the sleep ended without its simulation-start marker; then idle, DLSS-G off, slShutdown */
        for (size_t i = began; i < size(); i++) FX_CHECK(event(i) != "marker");
        FX_CHECK(at("sleep out") >= 0 && at("sleep out") < at("settle") && at("settle") < at("idle") && at("idle") < at("off") &&
              at("off") < at("slShutdown"));
        FX_CHECK(count("slShutdown") == 1 && count("off") == 1 && logged("Streamline shut down for the exit"));
        /* the presents and the queue stay held until the process ends: nothing reaches Streamline after it */
        FX_CHECK(!present_image_mu.try_lock());
        FX_CHECK(!dev.present_mu.try_lock());
        /* a second close, and any call after it, does nothing, at once */
        const size_t after = size();
        FX_CHECK(timed_shutdown() < 1.0 && its_close);
        dlssg_marker(DLSSG_PRESENT_END);
        dlssg_sleep();
        FX_CHECK(size() == after && count("slShutdown") == 1);
        std::printf("PASS: the exit waits for Reflex's sleep with the presents free, lets nothing in, then idle, DLSS-G off, "
                    "slShutdown, once\n");
    } else if (mode == "stuck_present") {
        kExitWait = std::chrono::milliseconds(300);
        std::thread presenter([] {   /* a present that does not end */
            std::lock_guard l(present_image_mu);
            note("presenting");
            std::unique_lock w(ev_mu);
            ev_cv.wait(w, [] { return let_go; });
        });
        FX_CHECK(seen("presenting"));
        const double took = timed_shutdown();
        FX_CHECK(took >= 0.25 && took < 3.0 && its_close);   /* still Streamline's close: no retire through its hooks */
        FX_CHECK(at("idle") < 0 && at("off") < 0 && at("slShutdown") < 0 && logged("a present did not end within"));
        FX_CHECK(dev.present_mu.try_lock());   /* nothing left held */
        dev.present_mu.unlock();
        release(let_go);
        presenter.join();
        FX_CHECK(present_image_mu.try_lock());
        present_image_mu.unlock();
        const size_t after = size();
        dlssg_marker(DLSSG_SIM_START);   /* the exit began all the same: nothing goes to Streamline */
        FX_CHECK(size() == after);
        std::printf("PASS: a present stuck at the exit leaves Streamline as it is after the wait, nothing held\n");
    } else if (mode == "stuck_sleep") {
        kExitWait = std::chrono::milliseconds(300);
        std::thread sleeper([] { dlssg_sleep(); });
        FX_CHECK(seen("sleep in"));
        const double took = timed_shutdown();
        FX_CHECK(took >= 0.25 && took < 3.0 && its_close);
        FX_CHECK(at("idle") < 0 && at("slShutdown") < 0 && logged("Reflex sleep did not end within"));
        FX_CHECK(present_image_mu.try_lock());   /* never taken */
        present_image_mu.unlock();
        const size_t after = size();
        release(sleep_go);
        sleeper.join();
        for (size_t i = after; i < size(); i++) FX_CHECK(event(i) != "marker");
        std::printf("PASS: a Reflex sleep stuck at the exit leaves Streamline as it is after the wait, the presents free\n");
    } else if (mode == "no_engine") {
        /* DLSS FG asked (Frame generation 2x by DLSS FG, a temporal Upscaler) and making frames; then the Upscaler's engine
           does not run here (its runtime missing, NGX's answer, XeSS's DLL): DLSS-G has nothing to make frames from */
        opts.framegen = 2, opts.framegen_by = 0, opts.dlss = 1;
        s.frames_max = 1, s.inputs_frame = 0;   /* (the stand-in's first token: its inputs given) */
        for (int i = 0; i < 3; i++) dlssg_before_present(true);
        FX_CHECK(s.active && s.mode == sl::DLSSGMode::eOn);   /* the engine runs: on */
        engine_runs = false;
        dlssg_before_present(false);   /* the window's own present: not a game frame, nothing decided */
        FX_CHECK(s.active);
        menu_open = true;   /* the Insert menu open: the row may be changing, nothing decided */
        dlssg_before_present(true);
        FX_CHECK(s.active);
        menu_open = false, engine_runs = true;
        dlssg_before_present(true);
        FX_CHECK(s.active && s.mode == sl::DLSSGMode::eOn);
        const int limits_before = limits_off;
        engine_runs = false;
        dlssg_before_present(true);   /* a game frame, the menu closed, no engine: Streamline gives up */
        FX_CHECK(!s.active && s.making == 0 && logged("DLSS Frame Generation does not go through it in this run"));
        FX_CHECK(s.mode == sl::DLSSGMode::eOff && event(size() - 1) == "off" && limits_off == limits_before + 1);
        const size_t after = size();
        engine_runs = true;   /* once given up, for the run */
        dlssg_before_present(true);
        FX_CHECK(!s.active && size() == after);
        std::printf("PASS: with the Upscaler's engine not running, Streamline gives up on a game frame (DLSS-G off, Reflex's "
                    "limit off), not under the menu\n");
    } else if (mode == "upscaler_change") {
        /* Streamline started with DLAA (the rows as saved: 2x by DLSS FG) and making DLSS FG's frames; then the Upscaler row
           changed in the game. Streamline starts with DLSS or DLAA alone (dlssg_rules.h): another Upscaler waits for the
           restart, and DLSS goes on until then. With FSR 4 it ran at once: no engine on this GPU, Streamline gave up and its
           DLSS-G plugin still presented every frame */
        s.start.framegen = 2, s.start.framegen_by = 0, s.start.upscaler = ur::DLSS;
        opts.framegen = 2, opts.framegen_by = 0, opts.dlss = ur::DLSS;
        s.frames_max = 1, s.inputs_frame = 0;
        for (int i = 0; i < 3; i++) dlssg_before_present(true);
        FX_CHECK(s.active && s.mode == sl::DLSSGMode::eOn && temporal_mode() == ur::DLSS);
        for (int to : {ur::FSR4, ur::FSR3, ur::XESS, ur::SGSR2, ur::MAKO, ur::GAME, ur::OFF}) {
            opts.dlss = to;
            dlssg_before_present(true);   /* a game frame, the menu closed */
            FX_CHECK(temporal_mode() == ur::DLSS && temporal_wanted() && !temporal_spatial() && !fsr3_chosen() && !fsr3_wanted());
            FX_CHECK(s.active && s.mode == sl::DLSSGMode::eOn && s.frames == 1);   /* DLSS-G on, at 2x */
        }
        opts.dlss = ur::DLSS;   /* back to DLSS: at once */
        FX_CHECK(temporal_mode() == ur::DLSS);
        /* without Streamline's loader every change runs at once, as before */
        s.loaded = false, s.active = false;
        opts.dlss = ur::XESS;
        FX_CHECK(temporal_mode() == ur::XESS);
        opts.dlss = ur::FSR3;
        FX_CHECK(fsr3_chosen() && temporal_mode() == ur::FSR3);
        opts.dlss = ur::OFF;
        FX_CHECK(temporal_spatial());
        opts.dlss = ur::MAKO;
        FX_CHECK(temporal_spatial());
        std::printf("PASS: under Streamline an Upscaler other than DLSS or DLAA waits for the restart, DLSS and DLSS-G going on; "
                    "DLSS to DLAA, and without Streamline any change, at once\n");
    } else {
        FX_CHECK(!"a mode: order, stuck_present, stuck_sleep, gave_up, not_loaded, no_engine or upscaler_change");
    }
    return 0;
}
LS_SELF_MAIN(run_case)

TEST_CASE("the exit and giving up under Streamline") {
    for (const char* mode : {"order", "stuck_present", "stuck_sleep", "gave_up", "not_loaded", "no_engine", "upscaler_change"}) {
        CAPTURE(mode);
        const SelfRun r = run_self(mode);
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
}

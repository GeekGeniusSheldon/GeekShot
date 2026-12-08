"""Characterize the current #1519 host cap and swapchain policy with source cuts.

The game's own limiter, its nominal rate and the frame's step are the game side's (game/game.h game_presented, which
realtime_step calls with the cap it paces at: game/crates/game-core's video.rs, whose tests check the limiter, the rate and
the step); here a spy checks the cap delivered by the native present when a movie expires before or after scheduling,
including when another refresh publishes the new cap before the game gets the old frame.

Run with python -I -B tests/test_pacing_policy.py [--cxx clang++].
The Windows and non-Windows selection branches run against the same fake
surface. No game, Vulkan device, display, or real waits are needed.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import between, block  # noqa: E402
from area_settings import HOS_SETTING_C  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parent))
from menu_model_fixture import renderer_text   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]

STUBS = r'''
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/fps_stats.h"
#include "gpu/vk/vk_api.h"

namespace fps_stats = mkwvk::fps_stats;
struct { int fps_cap = 0, fps_cap_custom = 45, vsync = 0, framegen = 0; } opts;
namespace headset { bool on() { return false; } }   // (vk_headset.h)
int refresh_mhz = 0;
int display_refresh_mhz() { return refresh_mhz; }

using Ctx = void;
using LONG = int32_t;
using LONG64 = int64_t;
using DWORD = uint32_t;
#define WINAPI
int64_t clock_ns = 1000000000LL, slept_ns;
int64_t hos_now_ns() { return clock_ns; }
int64_t hos_thread_cpu_ns() { return clock_ns; }   // (host/hos_thread.c: the acquire phase's CPU time, the frame trace's)
void hos_log(const char*, ...);
void game_phase_run(GamePhase, uint64_t) {}   // (game/phases.h, through vk_api.h's game/game.h: nothing added here)
void hos_background_pause_point() {}   // (host/background_pause.c: Pause in background, never held here)
void hos_sleep_ns(int64_t ns) { slept_ns = ns; }
int hos_ab_value(const char*, int normal);
void scan_dt(long long) {}
void present_trace(int64_t, int64_t, const int64_t[4]) {}
uint64_t hos_ticks() { return 0; }
int64_t InterlockedIncrement64(volatile LONG64* n) { return __atomic_add_fetch(n, 1, __ATOMIC_RELAXED); }
static int present_interval = 1;
static int fps_refreshes;
bool per_frame = false;
int setting_value(const char* field, int fallback) {
    if (!std::strcmp(field, "frame_rate_cap")) return opts.fps_cap;
    if (!std::strcmp(field, "frame_rate_cap_custom")) return opts.fps_cap_custom;
    if (!std::strcmp(field, "game_speed")) return !per_frame;
    return fallback;
}
const LsRendererStatus* rx_status() { return nullptr; }   // (no renderer status: dynamic resolution, SDR)

// (guest memory: the VRR query writes its answer there; the resolution log reads it)
alignas(8) unsigned char guest[0x4000];
#define GP(address) (guest + (address))
uint32_t guest32;
#define G32(address) guest32
#define G64(address) ((uint64_t)0)
volatile uint64_t hos_res_module;
volatile int hos_fixed_resolution, hos_dynres_runs, hos_scene_rgba16f, hos_scene_rgba16f_wanted;
volatile uint32_t hos_fixed_scale_bits;
// (game/game.h: the movie player's last update, and the game's part of each present, the cap it was handed)
int64_t movie_seen_ns;
int64_t game_movie_seen_ns() { return movie_seen_ns; }
int menu_up_now;   // (game/game.h game_menu_up: the title and file select, the pause menu or game over)
int game_menu_up() { return menu_up_now; }
int title_up_now;   // (game/game.h game_title_up: the title and file select)
int game_title_up() { return title_up_now; }
int insert_menu_now;   // (rx_menu_open: the Insert menu)
int rx_menu_open() { return insert_menu_now; }
int loading_now;   // (game/game.h game_loading: a map loads)
int game_loading() { return loading_now; }
int refresh_mhz_now;   // (rx_display_refresh_mhz: 0 not known)
int rx_display_refresh_mhz() { return refresh_mhz_now; }
uint32_t presented_cap;
void game_presented(int64_t, uint32_t cap) { presented_cap = cap; }
// (fast-forward, #2800: nn_vi.c hands the game the held trigger's speed just before game_presented. Pacing does not
// depend on it, so the trigger reads as not held (100%) and the game's side only records what it was handed.)
int hos_fast_forward_percent() { return 100; }
int32_t fast_forward_percent = 100;
void game_set_fast_forward(int32_t percent) { fast_forward_percent = percent; }
volatile int64_t hos_acquire_slept_ns;
volatile int hos_fps_timing;
void InterlockedAdd64(volatile int64_t*, int64_t) {}

enum TickerStop { FirstSleep };
void vsync_sleep(int64_t ns) { slept_ns = ns; throw FirstSleep; }
LONG nvsync = 0;
int vsync_events[1];
void hos_system_event_signal(int) {}

uint8_t guest_vrr;
int guest_result;
#define HLE(name) void name()
#define ARG(i) (i)
#define RET(result) (guest_result = (result))

enum VkPresentModeKHR { VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR };
enum { DLSS_OK };
bool ngx_accepts = false;
bool dlss_fg_runs(int) { return ngx_accepts; }
bool dlss_fg_wanted() { return true; }  // allow the requested-but-rejected path
int dlss_why() { return DLSS_OK; }
int ngx_most = 0;
int dlss_fg_most() { return ngx_most; }
bool dlssg_active() { return false; }   // (NVIDIA Streamline making DLSS FG's frames, vk_dlssg.cpp: not in these rows)
int framegen_running() { return opts.framegen; }   // (vk_framegen.cpp: the row's value, no change waiting for a restart)
std::atomic<int> auto_dlss_settled{-1};   // (vk_framegen.cpp: Auto's multiplier by DLSS FG, none here)
void logf(const char*, ...) {}
struct VkSwapchainCreateInfoKHR {
    int type;
    int surface = 0;
    uint32_t minImageCount = 0;
};
enum { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
// (dev.policy.vsync_auto_fifo: V-Sync Auto as FIFO, on with NVIDIA's driver on Linux, device_policy.h; off here, the
// cases' Auto is mailbox as before, test_vsync_row.py has it on)
enum class Sw { vsync_auto_fifo };
struct { int surface = 1; struct { bool vsync_auto_fifo = false; bool set(Sw) const { return false; } } policy; } dev;
'''

# (the renderer's read of the game's snapshot, settings_now: the cap the host's rx_option has, the row's one value)
SNAPSHOT = r'''
LsSettings now_settings;
const LsSettings& settings_now() {
    now_settings.frame_rate_cap = opts.fps_cap;
    now_settings.frame_rate_cap_custom = opts.fps_cap_custom;
    return now_settings;
}
'''

CHECKS = r'''
void present() {
    const int64_t phases[4] = {};
    hos_vi_native_presented(phases);
}

void expect(bool ok, const char* row, const char* field) {
    if (!ok) {
        std::fprintf(stderr, "FAIL (%s): %s\n", row, field);
        std::exit(1);
    }
}

// Run each host row in a new process so production's read-once switches start fresh.
void host_row(char** args) {
    const char* name = args[1];
    opts.fps_cap = atoi(args[2]);
    per_frame = atoi(args[3]) != 0;
    const int movie_age_ns = atoi(args[4]);  // -1 means a player has never updated
    if (movie_age_ns >= 0) movie_seen_ns = clock_ns - movie_age_ns;
    const int host_cap = atoi(args[5]), overlay_cap = atoi(args[6]), interval = atoi(args[7]);
    const bool no_pacing = atoi(args[8]) != 0;

    const int64_t tick = 1000000000LL / host_cap;
    try { vsync_main(nullptr); } catch (TickerStop) {}
    expect(slept_ns == tick, name, "first ticker period");
    expect(hos_vi_native_interval(nullptr, 2) == 2 && present_interval == interval, name, "requested and effective VI interval");
    slept_ns = 0;
    fps_refreshes = 0;
    present();
    expect(fps_refreshes == 1, name, "the cap read once per present");
    expect(fps_max() == host_cap && presented_cap == (uint32_t)host_cap, name, "host cap, handed to the game");
    hos_vi_native_acquire(1);
    // (a movie raises the game's limiter and ticker to 240 whatever the cap; its presents are 60 a second)
    const bool movie_raised = host_cap == 240 && movie_age_ns >= 0 && movie_age_ns < 250000000;
    const int64_t shown = movie_raised ? 1000000000LL / 60 : tick * interval;
    expect(slept_ns == (no_pacing ? 0 : shown), name, "host texture acquire sleep");

    expect(fps_cap_now() == overlay_cap, name, "FPS overlay cap");
    const double target = overlay_cap ? 1000.0 / overlay_cap : 0;
    expect(std::abs(fps_target_ms() - target) < 1e-7, name, "FPS overlay target");

    guest[0] = 1;
    guest_result = -1;
    _ZN2nn2vi24QueryDisplayVrrSupportedEPbPKNS0_7DisplayE();
    expect(guest[0] == 0 && guest_result == 0, name, "guest QueryDisplayVrrSupported");

    if (movie_age_ns < 0) {
        // (a loading screen is presented at 60 a second at most; a cap under 60 stays)
        loading_now = 1;
        clock_ns += 1000000000LL;
        present();
        slept_ns = 0;
        hos_vi_native_acquire(1);
        const int64_t most = 1000000000LL / 60, loads = tick * interval < most ? most : tick * interval;
        expect(slept_ns == (no_pacing ? 0 : loads), name, "presents while a map loads");
        loading_now = 0;
    }

    {
        // (a menu is presented at the cap, 60 at least, the display's refresh at most, the game's limiter with it, a movie's
        // raise kept; the title screen at 60, its limiter at 60 or a movie's 240, the Insert menu over it at the menu's
        // rate. HOS_MENU_CAP=0: the title and every menu
        // at the display's refresh, a refresh not known leaving the cap or the movie's 60. A load comes first)
        const char* menu_cap_env = getenv("HOS_MENU_CAP");
        const bool menu_cap = !menu_cap_env || std::strcmp(menu_cap_env, "0") != 0;
        const int row_cap = overlay_cap ? overlay_cap : 1000;
        const int cap_period_rows = host_cap < 60 ? 1 : interval;
        for (const int screen : {0, 1, 2, 3}) {   // (the pause menu, the Insert menu, the title, the Insert menu over it)
            for (const int mhz : {0, 59940, 120000, 360000}) {
                const bool on_title = screen >= 2, insert = screen == 1 || screen == 3;
                menu_up_now = screen != 1, insert_menu_now = insert, title_up_now = on_title;
                refresh_mhz_now = mhz;
                clock_ns += 1000000000LL;
                if (movie_raised) movie_seen_ns = clock_ns;
                const bool title = menu_cap && on_title && !insert;
                const int want_mhz = (row_cap < 60 ? 60 : row_cap) * 1000;
                const int menu_mhz = title ? 0 : !menu_cap ? mhz : mhz && mhz < want_mhz ? mhz : want_mhz;
                const int hz = (menu_mhz + 500) / 1000;
                const int limit = title ? (movie_raised ? 240 : 60)
                                  : !menu_mhz ? host_cap : movie_raised && hz < 240 ? 240 : hz;
                present();   // (the first present with the menu up: its refresh, schedule and game step)
                expect(fps_max() == limit && presented_cap == (uint32_t)limit, name, "the game's rate in a menu");
                slept_ns = 0;
                hos_vi_native_acquire(1);
                const int64_t want = menu_mhz ? 1000000000000LL / menu_mhz
                                     : title || movie_raised ? 1000000000LL / 60 : tick * cap_period_rows;
                expect(slept_ns == (no_pacing ? 0 : want), name, "presents in a menu");
            }
        }
        title_up_now = 0;
        if (!movie_raised) {
            loading_now = 1;
            clock_ns += 1000000000LL;
            present();
            slept_ns = 0;
            hos_vi_native_acquire(1);
            const int64_t most = 1000000000LL / 60, loads = tick * cap_period_rows < most ? most : tick * cap_period_rows;
            expect(slept_ns == (no_pacing ? 0 : loads) && fps_max() == host_cap, name, "a load comes before a menu");
            loading_now = 0;
        }
        menu_up_now = insert_menu_now = title_up_now = refresh_mhz_now = 0;
        clock_ns += 1000000000LL;
        if (movie_raised) movie_seen_ns = clock_ns;
        present();
        expect(fps_max() == host_cap, name, "the menu closed: the rate before it");
    }

    if (movie_raised) {
        // (a movie's late frame is made up by the next ones; the cap's own schedule never bursts)
        {
            const int64_t period = 1000000000LL / 60;
            movie_seen_ns = clock_ns;
            for (int i = 0; i < 4; ++i) { clock_ns += period; movie_seen_ns = clock_ns; present(); }
            clock_ns += 3 * period;   // one frame three periods long
            movie_seen_ns = clock_ns;
            present();
            slept_ns = 0;
            hos_vi_native_acquire(1);
            expect(slept_ns == 0, name, "a movie's late frame is not waited after");
        }
        clock_ns = movie_seen_ns + 249999999LL;
        present();
        expect(fps_max() == 240 && presented_cap == 240, name, "last ns of movie override");
        ++clock_ns;
        present();
        expect(fps_max() == overlay_cap && presented_cap == (uint32_t)overlay_cap, name, "movie expiry gives the game its cap back");
        // (an interval the game asked for during the movie does not divide a cap under 60 after it)
        clock_ns += 1000000000LL;
        present();
        slept_ns = 0;
        hos_vi_native_acquire(1);
        expect(slept_ns == 1000000000LL / overlay_cap * (overlay_cap < 60 ? 1 : interval), name, "the cap's own presents after the movie");
    }
}

// The movie-start log runs after fps_refresh publishes 240 and before the present schedules the frame.
bool expire_movie_in_log;
int cap_at_movie_log;
void hos_log(const char* format, ...) {
    constexpr char movie_log[] = "vi: a movie is playing:";
    if (expire_movie_in_log && std::strncmp(format, movie_log, sizeof movie_log - 1) == 0) {
        expire_movie_in_log = false;
        cap_at_movie_log = fps_max();
        ++clock_ns;
        fps_refresh();   // Publish the expired movie's cap before the first refresh returns.
    }
}

void transition_before_scheduling(const char* name) {
    opts.fps_cap = -1;   // 30 after the movie
    movie_seen_ns = clock_ns - MOVIE_STALE_NS + 1;
    const int64_t started_at = clock_ns;
    expire_movie_in_log = true;
    present();
    expect(cap_at_movie_log == 240 && fps_max() == 30, name, "movie log sees 240 before another refresh publishes 30");
    expect(next_frame_at - started_at == 1000000000LL / 60, name, "first refresh's 60 Hz movie period is scheduled");
    expect(presented_cap == 240, name, "first refresh's movie cap is delivered");
    expect(fps_refreshes == 2, name, "only the present and the refresh during its movie log");
}

// The production HOS_STEP_SHOWN lookup runs after the schedule and before realtime_step.
bool expire_movie, publish_cap;
int published_cap;
int64_t movie_deadline;
int hos_ab_value(const char*, int normal) {
    if (expire_movie) {
        expire_movie = false;
        movie_deadline = next_frame_at;
        ++clock_ns;
        if (publish_cap) {
            hos_vi_native_interval(nullptr, 2);
            published_cap = fps_max();
        }
    }
    return normal;
}

void transition_row(const char* name, bool publish) {
    opts.fps_cap = -1;   // 30 after the movie
    movie_seen_ns = clock_ns - MOVIE_STALE_NS + 1;
    const int64_t scheduled_at = clock_ns;
    expire_movie = true;
    publish_cap = publish;
    present();
    expect(clock_ns == movie_seen_ns + MOVIE_STALE_NS, name, "movie expires between scheduling and handoff");
    expect(movie_deadline - scheduled_at == 1000000000LL / 60 && next_frame_at == movie_deadline,
           name, "movie period already scheduled");
    expect(published_cap == (publish ? 30 : 0), name, "interval update publishes the 30 cap during the present");
    expect(presented_cap == 240, name, "scheduled movie frame delivers the movie cap");
    expect(fps_refreshes == (publish ? 2 : 1), name, "only the present and optional interval update refresh");

    present();
    expect(next_frame_at - movie_deadline == 1000000000LL / 30, name, "next frame schedules the 30 cap");
    expect(presented_cap == 30, name, "next frame delivers the 30 cap");
}

void mode_rows() {
    using Mode = VkPresentModeKHR;
    constexpr Mode F = VK_PRESENT_MODE_FIFO_KHR, M = VK_PRESENT_MODE_MAILBOX_KHR, I = VK_PRESENT_MODE_IMMEDIATE_KHR;
    // Columns are no optional modes, mailbox only, immediate only, both.
    const std::vector<Mode> surfaces[] = {{F}, {F, M}, {F, I}, {F, I, M}};
    struct Row { const char* name; int vsync, fg; bool dlss; Mode expected[4]; };
    const Row rows[] = {
        {"Auto, FG off",      0, 0, false, {F, M, TEST_WINDOWS ? I : F, M}},
        {"Auto, Auto FG",     0, 1, true,  {F, M, TEST_WINDOWS ? I : F, M}},
        {"Auto, built-in 3x", 0, 3, false, {F, M, TEST_WINDOWS ? I : F, M}},
        {"Auto, DLSS 2x",     0, 2, true,  {F, F, F, F}},
        {"On, FG off",        1, 0, false, {F, F, F, F}},
        {"On, built-in 3x",   1, 3, false, {F, F, F, F}},
        {"Off, DLSS 2x",      2, 2, true,  {F, M, I, I}},
        {"Off, FG off",       2, 0, false, {F, M, I, I}},
    };
    for (const Row& row : rows) {
        opts.vsync = row.vsync;
        opts.framegen = row.fg;
        ngx_accepts = row.dlss;
        for (int refresh : {0, 60000, 165000}) {
            refresh_mhz = refresh;
            for (int surface = 0; surface < 4; ++surface)
                expect(select_swapchain(surfaces[surface], {2, 8}).mode == row.expected[surface],
                       row.name, "present mode for advertised surface modes");
        }
    }
    expect(select_swapchain({}, {2, 8}).mode == F, "no reported modes", "mandatory FIFO fallback");
    // The overlay only consults display refresh for explicit On and saved FG Off.
    opts.fps_cap = 2;
    refresh_mhz = 59940;
    opts.vsync = 0;
    opts.framegen = 2;
    ngx_accepts = true;
    expect(select_swapchain({F, M, I}, {2, 8}).mode == F &&
           std::abs(fps_target_ms() - 1000.0 / 120) < 1e-7, "Auto + DLSS FIFO", "overlay ignores actual FIFO");
    opts.vsync = 1;
    expect(std::abs(fps_target_ms() - 1000.0 / 120) < 1e-7, "On + fixed FG", "overlay ignores refresh with FG selected");
    opts.framegen = 0;
    expect(std::abs(fps_target_ms() - 1000.0 / 60) < 1e-7, "On, FG off", "overlay can use display refresh");
    refresh_mhz = 0;
    expect(std::abs(fps_target_ms() - 1000.0 / 120) < 1e-7, "On, refresh unknown", "overlay uses the cap");
    // V-Sync Auto as FIFO (dev.policy.vsync_auto_fifo, NVIDIA's driver on Linux): the refresh as with On; off, the cap
    refresh_mhz = 59940;
    opts.vsync = 0;
    dev.policy.vsync_auto_fifo = true;
    expect(std::abs(fps_target_ms() - 1000.0 / 60) < 1e-7, "Auto as FIFO, cap 120", "overlay uses the display refresh");
    opts.fps_cap = 6;
    expect(std::abs(fps_target_ms() - 1000.0 / 60) < 1e-7, "Auto as FIFO, Uncapped", "overlay uses the display refresh");
    dev.policy.vsync_auto_fifo = false;
    expect(fps_target_ms() == 0, "Auto as mailbox, Uncapped", "overlay has no target");
    opts.fps_cap = 2;
    expect(std::abs(fps_target_ms() - 1000.0 / 120) < 1e-7, "Auto as mailbox, cap 120", "overlay uses the cap");
    opts.framegen = 2;
    dev.policy.vsync_auto_fifo = true;
    expect(std::abs(fps_target_ms() - 1000.0 / 120) < 1e-7, "Auto as FIFO + FG", "overlay ignores refresh with FG selected");
    dev.policy.vsync_auto_fifo = false;
    opts.framegen = 0;
}

void fg_rows(bool timeline_off) {
    using Mode = VkPresentModeKHR;
    constexpr Mode F = VK_PRESENT_MODE_FIFO_KHR, I = VK_PRESENT_MODE_IMMEDIATE_KHR;
    struct Row { const char* name; int fg, ngx_limit, mhz; uint32_t images, slots, legacy_images; Mode mode; };
    const Row rows[] = {
        {"FIFO, 2x known refresh",    2, 0, 165000, 6, 4, 4, F},
        {"FIFO, 3x known refresh",    3, 0, 165000, 8, 6, 5, F},
        {"FIFO, 3x unknown refresh",  3, 0,      0, 5, 3, 5, F},
        {"FIFO, 8x too large",        8, 0, 165000, 6, 3, 6, F},
        {"FIFO, 8x capped to 2x",     8, 1, 165000, 6, 4, 4, F},
        {"Immediate, 3x no refresh",  3, 0,      0, 8, 6, 5, I},
        {"Immediate, 2x no refresh",  2, 0,      0, 6, 4, 4, I},
        {"FIFO, Auto FG",             1, 0, 165000, 4, 3, 4, F},
    };
    for (const Row& row : rows) {
        opts.vsync = row.mode == F ? 1 : 2;
        opts.framegen = row.fg;
        ngx_most = row.ngx_limit;
        refresh_mhz = row.mhz;
        const auto actual = select_swapchain({F, I}, {2, 8});
        const uint32_t expected_images = timeline_off ? row.legacy_images : row.images;
        expect(actual.mode == row.mode && actual.images == expected_images &&
               actual.slots == (timeline_off ? 3 : row.slots), row.name, "swapchain images and in-flight slots");
    }
    expect(fixed_on_timeline(true, timeline_off) == !timeline_off && !fixed_on_timeline(false, timeline_off),
           "fixed FG", "game timeline gate");
    expect(fifo_slot(102, 100, 10, 102) == 110 && fifo_slot(102, 100, 0, 102) == 102,
           "fixed FG FIFO", "one refresh between slots when the refresh is known");
}

int main(int argc, char** argv) {
    if (argc == 9) host_row(argv);
    else if (!std::strcmp(argv[1], "modes")) mode_rows();
    else if (!std::strcmp(argv[1], "expiry-before-scheduling")) transition_before_scheduling(argv[1]);
    else if (!std::strcmp(argv[1], "expiry")) transition_row(argv[1], false);
    else if (!std::strcmp(argv[1], "expiry-with-publication")) transition_row(argv[1], true);
    else fg_rows(!std::strcmp(argv[1], "legacy"));
}
'''


def source_cuts():
    def read(path):
        return (ROOT / path).read_text(encoding="utf-8")

    host = read("host/nn_vi.c")
    menu = renderer_text()
    main = read("gpu/vk/vk_main.cpp")
    fg = read("gpu/vk/vk_framegen.cpp")
    replay = read("gpu/vk/vk_replay.cpp")
    selection = between(main, "    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;",
                        "    ci.imageFormat = fmt.format;").replace("#ifdef _WIN32", "#if TEST_WINDOWS")
    return "\n".join([
        between(host, "enum { FPS_UNCAPPED", "static int64_t next_frame_at").replace(
            "fps_refresh(void) {", "fps_refresh(void) {\n    ++fps_refreshes;"),
        block(host, "static DWORD WINAPI vsync_main("),
        between(host, "static int64_t next_frame_at", "int hos_vi_native_interval("),
        block(host, "int hos_vi_native_interval("),
        between(host, "static int64_t shown_at", "/* (mkw-recomp) MKW's frame pacer"),
        "volatile uint64_t hos_mkw_pacer;",
        block(host, "/* (cap: the rate this present was paced at"),
        block(host, "void hos_vi_native_presented("),
        block(host, "HLE(_ZN2nn2vi24QueryDisplayVrrSupported"),
        block(menu, "int vsync_row() {"),
        block(menu, "int fps_cap_now() {"),
        block(menu, "double fps_target_ms() {"),
        block(fg, "int framegen_capped("),
        block(fg, "int framegen_now() {"),
        block(fg, "bool fixed_on_timeline("),
        block(fg, "int64_t fifo_slot("),
        block(main, "int swapchain_framegen() {"),
        block(main, "bool swapchain_dlssg() {"),
        between(read("gpu/vk/vk_internal.h"), "constexpr int kPresentSlotsMax", ";") + ";",
        block(replay, "int present_slots_for("),
        """struct Caps { uint32_t minImageCount, maxImageCount; };
struct Selection { VkPresentModeKHR mode; uint32_t images, slots; };
Selection select_swapchain(const std::vector<VkPresentModeKHR>& modes, Caps caps) {""",
        selection,
        "    return {mode, ci.minImageCount, slots_made};\n}",
    ])


# name, cap row, Per frame, movie age in ns, host cap, overlay cap, VI interval, and optional read-once switches.
HOST_ROWS = [
    ("30 real time",         -1, 0,        -1,   30,  30, 1, {}),
    ("30 Per frame, movie",  -1, 1,         0,  240,  30, 2, {}),
    ("45 movie",             -2, 0,         0,  240,  45, 1, {}),
    ("60 real time",          0, 0,        -1,   60,  60, 1, {}),
    ("60 Per frame",          0, 1,        -1,   60,  60, 2, {}),
    ("60 Per frame, movie",   0, 1,         0,  240,  60, 2, {}),
    ("60 stale boundary",     0, 0, 250000000,   60,  60, 1, {}),
    ("60 movie disabled",     0, 0,         0,   60,  60, 1, {"HOS_MOVIE_PACE": "0"}),
    ("120 Per frame, movie",  2, 1,         0,  240, 120, 2, {}),
    ("uncapped",              6, 0,        -1, 1000,   0, 1, {}),
    ("120, no acquire pace",  2, 0,        -1,  120, 120, 1, {"HOS_NO_PACING": "1"}),
    ("env overrides 120",     2, 0,         0,  240,  60, 1, {"HOS_FPS_MAX": "60"}),
    ("custom default 45",     7, 0,        -1,   45,  45, 1, {}),
    ("40 preset",             8, 0,        -1,   40,  40, 1, {}),
    ("48 preset, Per frame",  9, 1,        -1,   48,  48, 1, {}),
    ("72 preset",            11, 0,        -1,   72,  72, 1, {}),
    ("180 preset",           14, 0,        -1,  180, 180, 1, {}),
    ("unknown cap row",      15, 0,        -1,   60,  60, 1, {}),
    ("120, menus at refresh", 2, 0,        -1,  120, 120, 1, {"HOS_MENU_CAP": "0"}),
    ("30 movie, menus at refresh", -1, 1,   0,  240,  30, 2, {"HOS_MENU_CAP": "0"}),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    args = parser.parse_args()
    fixture = "\n".join((STUBS, HOS_SETTING_C, SNAPSHOT, source_cuts(), CHECKS))
    env = {k: v for k, v in os.environ.items() if not k.startswith(("HOS_", "RX_VK_"))}
    with tempfile.TemporaryDirectory(prefix="pacing-policy-") as tmp:
        source = Path(tmp) / "fixture.cpp"
        exe = Path(tmp) / "fixture.exe"
        source.write_text(fixture, encoding="utf-8")
        for windows in (0, 1):
            subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-D_CRT_SECURE_NO_WARNINGS",
                            f"-DTEST_WINDOWS={windows}", "-I", str(ROOT), str(source), "-o", str(exe)], check=True)
            subprocess.run([exe, "modes"], env=env, check=True)
        subprocess.run([exe, "timeline"], env=env, check=True)
        subprocess.run([exe, "legacy"], env=dict(env, RX_VK_FG_TIMELINE="0"), check=True)
        for transition in ("expiry-before-scheduling", "expiry", "expiry-with-publication"):
            subprocess.run([exe, transition], env=env, check=True)
        for *row, switches in HOST_ROWS:
            cmd = [exe, *map(str, row), str(int("HOS_NO_PACING" in switches))]
            subprocess.run(cmd, env=dict(env, **switches), check=True)
    print(f"PASS: {len(HOST_ROWS)} host/overlay rows, 3 cap transitions, 192 mode cases, and 16 FG allocation cases")


if __name__ == "__main__":
    main()

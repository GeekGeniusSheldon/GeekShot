// What the renderer's files for settings, statistics, the start-up screen, dynamic resolution and Auto (this PC) share
// among themselves; the rest of the renderer includes settings/options.h.
#pragma once

#include "settings/caps_name.h"   // (a name cut on a UTF-8 character's boundary)
#include <atomic>
#include <chrono>
#include <cmath>
#include <cerrno>
#include <utility>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <deque>
#include <array>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <system_error>
#include <vector>

#include "vk_paths.h"
#include "settings/options.h"
#include "settings/settings_apply.h"   // (#2434: the modules' appliers, run by apply_settings_snapshot)
#include "../../host/hos_atomic_file.h"
#include "vk_fps.h"    // (the FPS counter's levels and numbers)
#include "vk_draw.h"   // (pipeline_cache_save: Restart now keeps what was built)
#include "vk_texture.h"   // (the FPS counter's Dev level: texture_count, texture_bytes, texture_stats)
#include "../../game/game.h"   // (the game's: the Debug tab's inventory items, GAME_CHEAT_ITEMS)
#include "vk_progress.h"   // (StartupView, version_text: the start-up screen)
#include "vk_paint.h"   // (the renderer's side of the overlay: begin, fonts, record)
#include "vk_ui.h"     // ((longshot) UI, the mods' UI in Rust: under the menu)
#include "vk_effects.h"   // (the mods' screen effects: a mod's page lists them, each with the player's switch)
#include "vk_dlss.h"
#include "vk_framegen.h"   // (Frame generation by: who makes the frames now, framegen_maker)
#include "vk_bug_report.h"   // (the Gameplay tab's Bug report: what it writes, and how)
#include "../../host/hos_wide_size.h"   // (the widescreen picture's size, as host/hos_main.c works it out)
#include "../../host/fullscreen_style.h"   // (the Fullscreen row: how the framed fullscreen window is told from a window)
#include "vk_fsr3.h"      // (the Upscaler row: whether AMD FSR 3.1 runs on this GPU)
#include "vk_fsr3fi.h"    // (the Frame generation row: whether FSR 3.1 makes the frame)
#include "vk_fsr4.h"
#include "vk_sgsr2.h"
#include "vk_xess.h"
#include "vk_headset.h"
#include "vk_temporal.h"
#include "upscale_route.h"   // (the FPS counter footer's record of the gameplay upscale as drawn)
#include "vk_reflex.h"
#include "vk_antilag.h"
#include "upscaler_rows.h"
#include "settings/module.h"
#include "settings/preset.h"   // (the Quality preset module's, still used here: Auto at the start, its tuning, set_row)
#include "settings/output.h"   // (the output module's, still used here: the bug report)
#include "settings/upscaler.h"   // (the upscaler module's, still used here: the bug report)
#include "settings/sim_turf.h"
#include "settings/dlss5.h"   // (the DLSS 5 module's: the renderer told what its rows hold, at the start)
#include "settings/framegen.h"   // (the frame generation module's, still used here: set_row, row_fixed)
#include "reshade/fx_runtime.h"   // (reshade::set_split: HOS_OPT_RESHADE_SPLIT)
#include "auto_settings.h"
#include "drs.h"
#include "threaded_rendering.h"   // (the Threaded rendering row's rule, and the one gate over its Auto)
#include "vk_lang.h"
#ifndef LONGSHOT_ENV_H   // (env_on: the switches' one rule)
#include "longshot_env.h"
#endif
#ifndef _WIN32   // (Save my pipeline list: the desktop's programs. On Windows, shell32 and ole32 are loaded when it is used)
#include <fcntl.h>
#include <spawn.h>
#include <csignal>
#include <cerrno>
#include <pthread.h>
#include <sys/stat.h>   // (save: the options file's mode)
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)
const char* mkwvk_version();   // (vk_version.cpp: the one renderer file builder/crates/build-compile gives the version to)
#ifndef LONGSHOT_VERSION   // (a test or a screenshot fixture that compiles this file may give its own)
#define LONGSHOT_VERSION mkwvk_version()
#endif


namespace mkwvk {

namespace ur = upscaler_rows;
int64_t slot_wait_ns();      // (vk_replay.cpp: the replay's waits for a recording slot so far)
int display_refresh_mhz();   // (vk_main.cpp: the window's display, asked once a second at most)
HWND app_window();
extern std::atomic<bool> present_native_pq;   // (vk_replay.cpp: the presented picture is Native HDR)
const char* framegen_maker_name();   // (vk_stats.cpp)
bool mfg_unlocker_loaded();          // (vk_stats.cpp, Windows: MFG Unlocker beside the game's program; asked once)
int mfg_unlocker_experimental_from();   // (vk_stats.cpp: the first multiplier only MFG Unlocker makes here; 0 none)
int fps_cap_now();                   // (vk_stats.cpp: the frame rate cap in effect)
double fps_target_ms();              // (vk_stats.cpp: the frame time the game runs to, 0 none)
void stats_tick();                   // (vk_stats.cpp: settings/tick.cpp's, each present)
std::string hardware_cpu_name(std::string name);
std::string hardware_gpu_name(std::string name);
const std::string& test_run_name();
extern std::atomic<bool> startup_on; // (vk_startup.cpp: the start-up screen is up)
bool filter_needed();                // (settings/caps.cpp: the window is not the picture's size)
void probe_upscalers_first();        // (settings/caps.cpp: the upscalers asked before an answer that says what runs)
extern std::atomic<bool> drs_probe_dirty;     // (settings/tick.cpp: the upscalers answered, the DRS snapshot made again)
extern std::atomic<bool> settings_inited;     // (settings/settings.cpp: settings_init ran)
extern std::recursive_mutex settings_mu;      // (settings/settings.cpp)
void fullscreen_tick();              // (settings/tick.cpp)
void presses_tick();                 // (settings/actions.cpp: the buttons the game pressed)
extern std::atomic<uint8_t> auto_load;            // (vk_auto.cpp: what Auto (this PC) measured in play)
extern std::atomic<uint32_t> auto_load_serial;
extern std::atomic<bool> auto_hw_handheld;        // (vk_auto.cpp: Auto's hardware is a handheld)
const char* dlss_preset_env();       // (settings/upscaler.cpp)

} // namespace mkwvk

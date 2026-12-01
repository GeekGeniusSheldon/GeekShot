// The Insert menu's frame generation and latency rows (#1633): the Graphics tab's section after Resolution and upscaling.
// Frame generation and who makes the frames (NVIDIA DLSS FG, the built-in one, AMD FSR 3.1: vk_framegen.h, vk_dlss.h), the
// game's frame rate cap, and NVIDIA Reflex and AMD Anti-Lag 2 where they run (vk_reflex.h, vk_antilag.h). The parts that ask
// the renderer are fenced from a layout-only build (MENU_LAYOUT_ONLY, MENU_HOOK: menu_module.h). On the Debug tab, for
// testing and not a player's choice: Frame pacing, when each made frame is shown (vk_framegen.cpp).
#include "menu_module.h"

#include "framegen_rows.h"

#ifndef MENU_LAYOUT_ONLY
#include <atomic>
#include "dlssg_rules.h"
#include "menu/framegen.h"
#include "vk_antilag.h"
#include "vk_dlss.h"
#include "vk_dlssg.h"
#include "vk_framegen.h"
#include "vk_fsr3fi.h"
#include "vk_reflex.h"
#endif

#include <algorithm>
#include <cstdio>
#include <string>

namespace mkwvk {

namespace fgr = framegen_rows;

#ifndef MENU_LAYOUT_ONLY
namespace {
std::atomic<int> live_antilag{0};
}

void menu_antilag_changed(int on) { live_antilag.store(on, std::memory_order_relaxed); }
int menu_antilag() { return live_antilag.load(std::memory_order_relaxed); }

const char* tx_framegen(int v) {
    // (Auto, chosen: who makes its frames now (vk_framegen.cpp framegen_maker, as the FPS counter names it). NVIDIA DLSS FG
    // makes them at a fixed multiplier where its 2x fits the display at the game's frame rate cap (framegen_now), else AMD
    // FSR 3.1 or the built-in one; none made lately (the game keeps up with the display): Auto alone)
    if (v == 1 && framegen_running() == 1) {
        const FgMaker m = framegen_maker();
        if (m == FgMaker::Dlss) return "Auto (DLSS FG)";
        if (m == FgMaker::Fsr3) return "Auto (FSR 3.1 FG)";
        if (m == FgMaker::BuiltIn) return "Auto (Built-in FG)";
    }
    if (v <= 0) return "Off";
    if (v == 1) return "Auto";
    return "Fixed";
}
const char* tx_framegen_mult(int v) {
    static const char* const t[] = {"2x", "3x", "4x", "5x", "6x", "7x", "8x"};
    const int capped = framegen_capped(std::clamp(v, 2, 8), dlss_fg_most());
    return t[std::clamp(capped, 2, 8) - 2];
}
/// (longshot) Whether the Frame generation by row offers DLSS FG: where DLSS-G can run in this process as far as is known
/// (vk_dlss.cpp dlss_fg_unavailable). Where it cannot, the row has FSR 3.1 FG (0, the default, and 2 the same) and Built-in
/// FG, and its line at FSR 3.1 FG says why not DLSS FG
bool framegen_by_dlss_offered() { return dlss_fg_unavailable() == FG_SKIP_NONE; }
/// Frame generation by with nothing to choose: RX_VK_DLSS_FG=1 chooses DLSS FG for the run (vk_dlss.cpp dlss_fg_forced)
bool framegen_by_fixed() { return dlss_fg_forced(); }
const char* framegen_dlss_name() { return dlssg_active() ? "DLSS FG (Streamline)" : "DLSS FG"; }
#endif

namespace {
int fg_mult_ui = 2;    // (UI-only mirror of active fixed multiplier 2..8; unsaved, synced from opts.framegen)
MODULE_HINTS(hn_pace, 0,
             "As soon as it is ready. Frame generation's fixed multipliers show each frame at its own time.",
             "At an even interval: less stutter, at up to one frame of delay. Frame generation's fixed multipliers show each "
             "frame at its own time.")
#ifndef MENU_LAYOUT_ONLY
int fg_last_fixed = 2; // (remembered fixed multiplier across Off/Auto/Fixed mode switches)
/// Frame generation mode: Off, Auto, or Fixed. Auto's second line (variant 1): Auto by NVIDIA DLSS FG at a fixed multiplier
/// (vk_framegen.cpp framegen_now), where its 2x fits the display at the game's frame rate cap
const char* hn_framegen(int v, int variant) {
    static const char* const auto_dlss = "NVIDIA DLSS Frame Generation at the highest fixed multiplier the display shows at "
                                         "the game's frame rate cap, each frame at its own time.";
    if (v == 1 && (variant == 1 || (variant < 0 && framegen_running() == 1 && framegen_now() >= 2))) return auto_dlss;
    if (variant > 0) return nullptr;
    if (v <= 0) return "Only the game's own frames: no added delay.";
    if (v == 1) return "A frame for each of the display's refreshes: none made when the game keeps up. Frame pacing does not apply.";
    return "A fixed multiplier of made frames between each two of the game's: choose 2x to 8x below.";
}
/// Frame generation multiplier (2x..8x): how many frames are made for each of the game's
const char* hn_framegen_mult(int v, int variant) {
    const int dlss_most = variant < 0 ? dlss_fg_most() : 0;
    if (variant < 0) v = framegen_capped(std::clamp(v, 2, 8), dlss_most);
    if (v == 2 && (variant < 0 ? dlss_most == 0 && fsr3fi::frames_wanted() != 0 : variant == 1))
        return "One made frame between each two of the game's, by AMD FSR 3.1 from the scene's depth and motion.";
    if (variant > 0) return nullptr;
    static char b[9][96];
    const int clamped = std::clamp(v, 2, 8);
    snprintf(b[clamped], sizeof b[clamped], "%s between each two of the game's.",
             clamped == 2 ? "One made frame" : clamped == 3 ? "Two made frames" : clamped == 4 ? "Three made frames"
             : clamped == 5 ? "Four made frames" : clamped == 6 ? "Five made frames" : clamped == 7 ? "Six made frames" : "Seven made frames");
    return b[clamped];
}
/// Frame generation by: the choice, DLSS FG (0), Built-in FG (1) or FSR 3.1 FG (2); where DLSS FG cannot run, 0 is FSR 3.1
/// FG (AMD FSR 3.1's frame interpolation, vk_fsr3fi.cpp asked); DLSS FG with RX_VK_DLSS_FG=1.
/// DLSS FG's name says DLSS FG (Streamline) where NVIDIA Streamline makes its frames in this run (framegen_dlss_name:
/// started before Vulkan, it is the run's maker until it gives up), as Auto's names its maker; who makes the frames now
/// otherwise (NGX, or none while the game's own menus give DLSS-G nothing to make them from) is the row's line and the
/// FPS counter's (framegen_maker_name: DLSS FG, Streamline or not)
const char* tx_framegen_by(int v) {
    if (framegen_by_dlss_offered() && (v == 0 || dlss_fg_forced())) return framegen_dlss_name();
    return v == 1 ? "Built-in FG" : "FSR 3.1 FG";
}
/// Why DLSS-G does not make the frames now (vk_dlss.h FgSkip; at Frame generation's Auto, FG_SKIP_COUNT its switch and
/// kAutoNoFit its 2x past the display: vk_framegen.h framegen_auto_dlss_why), the row's line after "Not DLSS FG now: ".
/// most: its runtime's most made frames, for FG_SKIP_TOO_MANY
constexpr int kAutoNoFit = FG_SKIP_COUNT + 1;   // (Auto: DLSS FG's 2x past the display at the game's cap)
const char* framegen_skip_text(int why, unsigned most) {
    switch (why) {
    case FG_SKIP_OFF: return "DLSS Frame Generation is turned off for this run (RX_VK_DLSS_FG=0).";
    case FG_SKIP_DEVICE: return "NVIDIA DLSS does not run on this GPU.";
    case FG_SKIP_START:
        return "NVIDIA's runtime did not start DLSS Frame Generation: it needs an RTX 40 or newer, and nvngx_dlssg.dll in the "
               "game's ngx folder (the builder's NVIDIA DLSS tick).";
    case FG_SKIP_TOO_MANY: {
        static char b[160];
        snprintf(b, sizeof b, "Its runtime makes %u made frames at most: a lower Frame generation, or a newer nvngx_dlssg.dll.",
                 most ? most : 1u);
        return b;
    }
    case FG_SKIP_INPUTS:
        return "No picture from a temporal Upscaler to make them from: NVIDIA DLSS or DLAA, or AMD FSR, on the Upscaler row. "
               "The game's own menus have none.";
    case FG_SKIP_REFUSED: return "NGX refused its frames.";
    case FG_SKIP_NOT_BUILT: return "This build has no NVIDIA DLSS (the builder's NVIDIA DLSS tick).";
    case FG_SKIP_COUNT: return "Frame generation's Auto makes its frames without it for this run (RX_VK_FG_AUTO_DLSS=0).";
    case kAutoNoFit:
        return "Its 2x is more frames than this display shows at the game's frame rate cap, so Auto makes them without it.";
    default: return nullptr;
    }
}
/// Its line: the choice's. Where DLSS FG cannot run in this run, why, whatever is saved ("DLSS FG cannot run: " and
/// framegen_skip_text, or for DLSS itself dlss_why_text: the log has NGX's own answer); with RX_VK_DLSS_FG=1, that it chooses.
/// At DLSS FG with the game's frames alone now (its own menus, movies and loading screens draw no 3D to make frames from:
/// vk_dlss.cpp dlss_fg_holds), that it is paused; with another making the frames now, why ("Not DLSS FG now: "). While the
/// rows take a restart for NVIDIA Streamline (vk_dlssg.h dlssg_restart_needed: it starts before Vulkan), what the restart
/// changes. At DLSS FG making the frames: through NVIDIA Streamline where it makes them (dlssg_active), or with NGX where
/// the Upscaler alone keeps Streamline out (dlssg_upscaler_keeps_out), that DLSS or DLAA brings it in. Variants (every
/// one): the choice's; at DLSS FG "Not DLSS FG now: " with each reason, and the paused line; the switch's line; then "DLSS
/// FG cannot run: " with each of its reasons; then Streamline's two restart lines; at DLSS FG, Streamline's line and the
/// Upscaler's
const char* hn_framegen_by(int v, int variant) {
    static const char* const t[] = {
        "NVIDIA DLSS Frame Generation (RTX 40 and newer), made from the Upscaler's depth and motion.",
        "The renderer's own: made from the finished picture alone.",
        "AMD FSR 3.1 frame interpolation, made from the scene's depth and motion: any GPU.",
    };
    static const char* const paused = "DLSS FG paused: the game's own menus, movies and loading screens draw no 3D to make "
                                      "frames from, so only the game's own frames show.";
    static const char* const sl_starts = "After a restart, NVIDIA Streamline makes DLSS FG's frames and shows them at even "
                                         "times. Until then, NVIDIA's NGX makes them.";
    static const char* const sl_stops = "NVIDIA Streamline runs until the game restarts, and no other maker can run beside "
                                        "it: until then no frames are made. This choice applies after a restart.";
    static const char* const sl_makes = "NVIDIA DLSS Frame Generation through NVIDIA Streamline: made from the Upscaler's "
                                        "depth and motion, and shown at even times.";
    static const char* const sl_upscaler = "With this Upscaler NVIDIA's NGX makes these frames, without NVIDIA Streamline's "
                                           "even pacing: choose NVIDIA DLSS or DLAA for it.";
    // (dlss_fg_unavailable's reasons, each for the whole run; FG_SKIP_DEVICE with each of DLSS's own, dlss_why)
    struct Cannot { int why, dlss; };
    static const Cannot cannot[] = {{FG_SKIP_OFF, 0},
                                    {FG_SKIP_DEVICE, DLSS_ENV_OFF},
                                    {FG_SKIP_DEVICE, DLSS_NEEDS_RTX},
                                    {FG_SKIP_DEVICE, DLSS_NEEDS_DRIVER},
                                    {FG_SKIP_DEVICE, DLSS_NO_RUNTIME},
                                    {FG_SKIP_DEVICE, DLSS_RUNTIME_NOT_ASCII},
                                    {FG_SKIP_START, 0},
                                    {FG_SKIP_REFUSED, 0},
                                    {FG_SKIP_NOT_BUILT, 0}};
    constexpr int kCannot = (int)(sizeof cannot / sizeof cannot[0]);
    // (at DLSS FG: 1 .. kAutoNoFit each reason, FG_SKIP_COUNT and kAutoNoFit Auto's; then the paused line)
    const int nows = v == 0 ? kAutoNoFit + 1 : 0;
    const int forced_at = nows + 1;   // (the switch's line; the reasons it cannot run after it)
    static char b[kAutoNoFit + kCannot + 4][400];
    int why = FG_SKIP_NONE, dlss = (int)DLSS_OK;
    unsigned most = 0;
    bool off = false;      // (DLSS FG cannot run: not offered)
    bool forced = false;   // (RX_VK_DLSS_FG=1 chooses)
    if (variant >= 0) {
        if (variant == 0) return t[std::clamp(v, 0, 2)];
        if (variant < nows) why = variant;
        else if (variant == nows) return paused;
        else if (variant > forced_at && variant - forced_at <= kCannot) {
            const Cannot& c = cannot[variant - forced_at - 1];
            why = c.why, dlss = c.dlss, off = true;
        } else if (variant == forced_at) {
            forced = true;
        } else {   // (Streamline's restart lines; at DLSS FG its line and the Upscaler's too)
            static const char* const sl[] = {sl_starts, sl_stops, sl_makes, sl_upscaler};
            const int k = variant - forced_at - kCannot - 1;
            return k < (v == 0 ? 4 : 2) ? sl[k] : nullptr;
        }
    } else if (dlssg_restart_needed()) {
        return dlssg_active() ? sl_stops : sl_starts;
    } else if (v == 1 && !dlss_fg_forced()) {
        return t[1];   // (Built-in FG, chosen)
    } else if ((why = dlss_fg_unavailable()) != FG_SKIP_NONE) {   // (FSR 3.1 FG makes them: why not DLSS FG)
        off = true, dlss = (int)dlss_why();
    } else if (dlss_fg_forced()) {
        forced = true;
    } else {
        if (v != 0) return t[v == 2 ? 2 : 1];
        const int running = framegen_running();   // (as it runs: a change that waits for a restart, not yet)
        const FgMaker m = running >= 1 ? framegen_maker() : FgMaker::None;
        if (m == FgMaker::DlssPaused) return paused;
        if (m == FgMaker::Dlss && dlssg_active()) return sl_makes;
        if (m == FgMaker::Dlss && dlssg_upscaler_keeps_out()) return sl_upscaler;   // (NGX's: DLSS or DLAA brings Streamline)
        if (m != FgMaker::BuiltIn && m != FgMaker::Fsr3) return t[0];
        // (Auto the renderer's own: its 2x past the display, or the switch; else why DLSS-G made none, as at a fixed one)
        const int auto_why = running == 1 ? framegen_auto_dlss_why() : 0;
        why = auto_why == 1 ? kAutoNoFit : auto_why == 2 ? (int)FG_SKIP_COUNT : dlss_fg_skip(&most);
    }
    char* out = b[variant >= 0 ? variant : kAutoNoFit + kCannot + 3];
    if (forced) {   // (as the V-Sync row's switches)
        snprintf(out, sizeof b[0], "%s is set: it chooses for this run.", "RX_VK_DLSS_FG=1");
        return out;
    }
    const char* text = off && why == FG_SKIP_DEVICE && menu_dlss_why_text(dlss) ? menu_dlss_why_text(dlss)
                                                                          : framegen_skip_text(why, most);
    if (!text) return t[off || v == 2 ? 2 : v == 1 ? 1 : 0];
    snprintf(out, sizeof b[0], off ? "DLSS FG cannot run: %s" : "Not DLSS FG now: %s", text);
    return out;
}
/// DLSS FG through: who runs DLSS Frame Generation's frames, NVIDIA Streamline (0) or NVIDIA's NGX (1); with RX_VK_DLSSG=0,
/// NGX for the run whatever is saved
const char* tx_dlss_fg_through(int v) {
    if (dlssg_through_row() == dlssg_rules::THROUGH_SWITCH) return "NGX";
    return v == dlssg_rules::kThroughNgx ? "NGX" : "Streamline";
}
/// Its line (vk_dlssg.h dlssg_through_row): the choice's; while a restart waits (its own, dlssg_through_restart, or the
/// Frame generation by row's, dlssg_restart_needed), who makes the frames until then and after it; where it has nothing to choose now (locked: its line says why), that
/// RX_VK_DLSSG=0 chooses, that Streamline makes a Fixed multiplier's frames only, or that with this Upscaler NGX makes them
/// (the Frame generation by row's own line for it). Variants (every one): the choice's, the two restart lines, the switch's,
/// Auto's, the Upscaler's
const char* hn_dlss_fg_through(int v, int variant) {
    static const char* const t[] = {
        "NVIDIA DLSS Frame Generation through NVIDIA Streamline: made from the Upscaler's depth and motion, and shown at even "
        "times.",
        "NVIDIA's NGX makes DLSS FG's frames, as in a game without NVIDIA Streamline.",
    };
    static const char* const to_ngx = "After a restart, NVIDIA's NGX makes DLSS FG's frames. Until then, NVIDIA Streamline "
                                      "makes them.";
    static const char* const to_sl = "After a restart, NVIDIA Streamline makes DLSS FG's frames and shows them at even "
                                     "times. Until then, NVIDIA's NGX makes them.";
    static const char* const at_auto = "NVIDIA Streamline makes a Fixed multiplier's frames only: choose Fixed on the Frame "
                                       "generation row for it.";
    static const char* const upscaler = "With this Upscaler NVIDIA's NGX makes these frames, without NVIDIA Streamline's "
                                        "even pacing: choose NVIDIA DLSS or DLAA for it.";
    static const char* const recovery = "DLSS FG is unavailable through NGX in this run. Try Streamline with Fixed and NVIDIA DLSS or DLAA after a restart.";
    static char forced[96];
    if (!forced[0]) snprintf(forced, sizeof forced, "%s is set: it chooses for this run.", "RX_VK_DLSSG=0");   // (as the V-Sync row's)
    const char* const choice = t[std::clamp(v, 0, 1)];
    if (variant >= 0) {
        const char* const lines[] = {choice, to_ngx, to_sl, forced, at_auto, upscaler, recovery};
        return variant < (int)(sizeof lines / sizeof lines[0]) ? lines[variant] : nullptr;
    }
    // (The recovery row stays visible when NGX refused DLSS FG; the preceding row names the fallback.)
    const int row = dlssg_through_row();
    if ((row == dlssg_rules::THROUGH_CHOICE || row == dlssg_rules::THROUGH_UPSCALER) &&
        dlss_fg_unavailable() != FG_SKIP_NONE) return recovery;
    switch (dlssg_through_row()) {
    case dlssg_rules::THROUGH_SWITCH: return forced;
    case dlssg_rules::THROUGH_AUTO: return at_auto;
    case dlssg_rules::THROUGH_UPSCALER: return upscaler;
    default: break;
    }
    // (a restart this row takes, or one the Frame generation by row takes while this row is a choice: Frame generation
    // turned on with Streamline not started, say; who makes the frames until it and after it)
    if (dlssg_through_restart() || dlssg_restart_needed()) return v == dlssg_rules::kThroughNgx ? to_ngx : to_sl;
    return choice;
}
/// Shown where DLSS FG's frames could be made both ways and DLSS FG is chosen (dlssg_through_row); locked, its line saying
/// why, where it has nothing to choose now: RX_VK_DLSSG=0, Frame generation's Auto, an Upscaler Streamline is not started
/// with
bool through_shown() { return dlssg_through_row() != dlssg_rules::THROUGH_HIDDEN; }
const char* through_locked() {
    return dlssg_through_row() == dlssg_rules::THROUGH_CHOICE ? nullptr : hn_dlss_fg_through(opts.dlss_fg_through, -1);
}
const char* tx_reflex(int v) {
    static const char* t[] = {"Off", "On", "On + Boost"};
    return t[reflex_available() ? std::clamp(v, 0, 2) : 0];
}
/// Reflex: on the value (the row is shown only where Reflex runs: row_shown). While NVIDIA Streamline runs, whatever DLSS-G
/// makes, its own Reflex runs in place of the renderer's, at least at On (Off is On), at On + Boost with the GPU's clocks
/// kept up (vk_dlssg.cpp apply_reflex), and with Reflex's frame limit under V-Sync On and Auto only while DLSS-G makes
/// frames, whatever the row (frame_limit_us: none with Frame generation Off, nor while the game's own menus pause it): the
/// lines say so in place of the driver's. The limit is said for this menu closed: it is read with the menu open, where
/// DLSS-G is off, and the limit with it (dlssg_before_present), while dlssg_making() keeps the value it had. Variants: the
/// value's, then Streamline's (DLSS-G making none, then making frames)
const char* hn_reflex(int v, int variant) {
    static const char* const t[] = {"The game as without it.", "The driver paces the frames for less latency.",
                                    "As On, and the GPU's clocks are kept up as well."};
    static const char* const sl[3][2] = {   // ([Off, On, On + Boost][DLSS-G making none, making frames])
        {"NVIDIA Streamline keeps Reflex on: Off is On here.",
         "NVIDIA Streamline keeps Reflex on: Off is On here. With this menu closed and V-Sync On or Auto, the frames shown "
         "stay just under the display's refresh (116 FPS at 120 Hz)."},
        {"Through NVIDIA Streamline: the driver paces the frames for less latency.",
         "Through NVIDIA Streamline. With this menu closed and V-Sync On or Auto, the frames shown stay just under the "
         "display's refresh (116 FPS at 120 Hz)."},
        {"Through NVIDIA Streamline: the driver paces the frames for less latency, and the GPU's clocks are kept up.",
         "Through NVIDIA Streamline, the GPU's clocks kept up. With this menu closed and V-Sync On or Auto, the frames shown "
         "stay just under the display's refresh (116 FPS at 120 Hz)."}};
    const int k = std::clamp(v, 0, 2);
    if (variant < 0)
        return dlssg_active() ? sl[k][framegen_maker() == FgMaker::Dlss ? 1 : 0] : t[k];   // (dlssg_making() == 1)
    if (variant == 0) return t[k];
    return variant <= 2 ? sl[k][variant - 1] : nullptr;
}
const char* tx_antilag(int v) { return antilag_available() && v ? "On" : "Off"; }
/// Anti-Lag 2: on the value (the row is shown only where Anti-Lag 2 runs: row_shown)
const char* hn_antilag(int v, int variant) {
    static const char* const t[] = {"The game as without it.", "The driver delays each frame's start for less latency."};
    return variant <= 0 ? t[v ? 1 : 0] : nullptr;
}
/// Steps the Frame generation Mode row (Off / Auto / Fixed, wrapping), remembering the last fixed multiplier.
int framegen_step(int now, int dir) {
    return fgr::step_mode(now, dir, &fg_last_fixed, dlss_fg_most());
}
int framegen_mult_step(int now, int dir) {
    return fgr::step_multiplier(now, dir, dlss_fg_most());
}
#endif
const char* tx_fps_cap(int v) {
    if (v == -2) return "45";
    if (v == -1) return "30";
    static const char* const t[] = {"60 (the console's)", "90", "120", "144", "165", "240", "Uncapped"};
    return t[v < 0 ? 0 : v > 6 ? 6 : v];
}
} // namespace

/// (Frame generation's value as a restart compares it, where the row takes one: 1 at a fixed multiplier, 2x and up, else 0.
/// The replay's queue's global priority follows it at the start with the Debug tab's Game queue priority row at Low and
/// NVIDIA's driver on Windows (device_policy.h replay_queue_priority; never with the row at Off, the default), and the
/// device keeps it: vk_main.cpp create_device makes the row take a restart there
/// (menu_row_takes_restart; the menu's own lines say it: After restart, Restart needed). Off and Auto run with the same
/// priority, as do 2x to 8x. Turned from one kind to the other, frame generation waits for the restart too (vk_framegen.cpp
/// framegen_hold, framegen_running); a change within a kind runs at once)
int framegen_restart_value(int v) { return v >= 2 ? 1 : 0; }
#ifndef MENU_LAYOUT_ONLY
/// (The row's restart_value in the game: framegen_restart_value, but none of the replay's queue's restart while NVIDIA
/// Streamline makes DLSS FG's frames: they follow the row at once, so Fixed to Off takes none there, as vk_framegen.cpp
/// framegen_restart_now has it. The layout-only build has no Streamline: framegen_restart_value)
constexpr auto framegen_row_restart = framegen_restart_now;
#else
constexpr auto framegen_row_restart = framegen_restart_value;
#endif

MENU_MODULE(framegen) {
    menu::tab("graphics")
        .heading("framegen", "Frame generation and latency", menu::after("resolution"))
        .row({.key = "frame_generation",
              .label = "Frame generation",
              .help = "Makes frames between the game's own, for smoother motion, at a little input delay. Fast motion or camera cuts can "
                      "show artifacts. With NVIDIA DLSS Frame Generation it goes up to what NVIDIA's runtime makes on this GPU: 6x on an "
                      "RTX 50, 2x on an RTX 40.",
              .value = &opts.framegen,
              .lo = 0, .hi = 8,
              .preset_exempt = true,
              .text = MENU_HOOK([](int v) { return std::string(tx_framegen(v)); }),
              .hint = MENU_HOOK(hn_framegen),
              .step_fn = MENU_HOOK(framegen_step),
              .on_change = MENU_HOOK([](int v) {
                  if (v >= 2) fg_last_fixed = std::clamp(v, 2, 8);
              }),
              .restart_value = framegen_row_restart})
        .row({.key = "frame_generation_multiplier",
              .label = "Frame generation multiplier",
              .help = "How many total frames are shown for each of the game's when Frame generation is Fixed. With NVIDIA DLSS Frame "
                      "Generation it stops at what NVIDIA's runtime makes on this GPU: 6x on an RTX 50, 2x on an RTX 40.",
              .kind = menu::Kind::Slider,
              .value = &fg_mult_ui,
              .lo = 2, .hi = 8, .step = 1,
              .preset_exempt = true,
              .shown = MENU_HOOK([] { return fgr::mode_of(opts.framegen) == fgr::MODE_FIXED; }),
              .locked = MENU_HOOK([] { return fgr::fixed_top(dlss_fg_most()) <= 2 ? "DLSS Frame Generation runs at 2x on this GPU." : nullptr; }),
              .text = MENU_HOOK([](int v) { return std::string(tx_framegen_mult(v)); }),
              .hint = MENU_HOOK(hn_framegen_mult),
              .step_fn = MENU_HOOK(framegen_mult_step),
              .on_change = MENU_HOOK([](int v) {
                  const int clamped = std::clamp(v, 2, fgr::fixed_top(dlss_fg_most()));
                  opts.framegen = clamped;
                  fg_last_fixed = clamped;
              }),
              .commit_on_release = true,
              .unsaved = true,
              .sync = MENU_HOOK([] { return fgr::active_multiplier(opts.framegen, dlss_fg_most()); }),
              .slider_permille = MENU_HOOK([](int v) { return fgr::multiplier_permille(v, dlss_fg_most()); }),
              .slider_value = MENU_HOOK([](int p) { return fgr::multiplier_from_permille(p, dlss_fg_most()); })})
        .row({.key = "frame_generation_by",
              .label = "Frame generation by",
              .help = "Who makes the frames at 2x and up. NVIDIA DLSS Frame Generation needs a temporal Upscaler (DLSS, DLAA or FSR) for "
                      "the scene's depth and motion. Changes at once, or after a restart where NVIDIA Streamline makes the "
                      "frames. Where Streamline could make them, a restart brings it in.",
              .value = &opts.framegen_by,
              .lo = 0, .hi = 2,
              // (NVIDIA Streamline starts before Vulkan, from the rows as saved: a change of the Frame generation rows or
              // of the Upscaler that brings it in, or takes its frames away, applies at the next start. 0 without it)
              .restart = true,
              .preset_exempt = true,
              .text = MENU_HOOK([](int v) { return std::string(tx_framegen_by(v)); }),
              .hint = MENU_HOOK(hn_framegen_by),
              .restart_value = MENU_HOOK([](int) { return dlssg_restart_needed(); }),
              // (the restart line and question name it so: the player may have changed Frame generation or the Upscaler)
              .restart_name = "Frame generation (Streamline)"})
        // (who runs DLSS FG's frames where both can: NVIDIA Streamline starts before Vulkan from this line as saved
        // (vk_dlssg.cpp saved_rows), so a change takes the restart, said here alone: dlssg_through_restart, which the Frame
        // generation by row's leaves out. RX_VK_DLSSG=0 is NGX for the run over it)
        .row({.key = "dlss_fg_through",
              .label = "DLSS FG through",
              .help = "Who runs NVIDIA DLSS Frame Generation: NVIDIA Streamline, which shows its frames at even times with its "
                      "own Reflex, or NVIDIA's NGX, as in a game without Streamline. Streamline runs at a Fixed multiplier "
                      "with NVIDIA DLSS or DLAA. Shown where both can run. Applies after a restart.",
              .value = &opts.dlss_fg_through,
              .lo = 0, .hi = 1,
              .choices = {"Streamline", "NGX"},
              .restart = true,
              .preset_exempt = true,
              .shown = MENU_HOOK(through_shown),
              .locked = MENU_HOOK(through_locked),
              .text = MENU_HOOK([](int v) { return std::string(tx_dlss_fg_through(v)); }),
              .hint = MENU_HOOK(hn_dlss_fg_through),
              .restart_value = MENU_HOOK([](int) { return dlssg_through_restart(); })})
        .row({.key = "frame_rate_cap",
              .label = "Game frame rate cap",
              .help = "Limits frames rendered by the game. Generated frames are additional. Changes at once. "
                      "Past 60 is experimental: the game keeps real time, but some cutscenes and bosses can misbehave (Gohma, the intro's "
                      "narration). 60 is the safe choice. Uncapped: as fast as the PC can, still at real time; with V-Sync on, the display's "
                      "refresh rate is the limit. 30 and 45 FPS use real-time game speed, even when Game speed is Per frame.",
              .value = &opts.fps_cap,
              .lo = -2, .hi = 6,
              .preset_exempt = true,
              .text = [](int v) { return std::string(tx_fps_cap(v)); }})
        .row({.key = "nvidia_reflex",
              .label = "NVIDIA Reflex",
              .help = "NVIDIA GPUs: each frame starts as late as it can, for less input delay. With frame generation too: it paces the "
                      "game's frames.",
              .value = &opts.reflex,
              .lo = 0, .hi = 2,
              .preset_exempt = true,
              .shown = MENU_HOOK([] { return reflex_available(); }),
              .text = MENU_HOOK([](int v) { return std::string(tx_reflex(v)); }),
              .hint = MENU_HOOK(hn_reflex)})
        .row({.key = "amd_anti-lag_2",
              .label = "AMD Anti-Lag 2",
              .help = "AMD GPUs: each frame starts as late as it can, for less input delay. With frame generation too: it paces "
                      "the game's frames.",
              .value = &opts.antilag,
              .lo = 0, .hi = 1,
              .preset_exempt = true,
              .shown = MENU_HOOK([] { return antilag_available(); }),
              .text = MENU_HOOK([](int v) { return std::string(tx_antilag(v)); }),
              .hint = MENU_HOOK(hn_antilag),
              .on_change = MENU_HOOK(menu_antilag_changed)});
    menu::tab("debug")
        .row({.key = "frame_pacing",
              .label = "Frame pacing",
              .help = "When each frame is shown.",
              .kind = menu::Kind::Toggle,
              .value = &opts.pace,
              .lo = 0, .hi = 1,
              .hint = hn_pace}, menu::after("save_pipeline_list").order(10));
}

} // namespace mkwvk

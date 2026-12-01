/* Pure helpers for the Insert menu's split Frame generation rows (Mode: Off / Auto / Fixed, and Fixed Multiplier stepped
   slider 2x..8x capped by dlss_fg_most()), and Auto's multiplier by NVIDIA DLSS Frame Generation. No Vulkan, no ImGui:
   tests/test_menu_stepped_sliders.py and tests/test_framegen_auto_dlss.py check them. */
#pragma once

#include <algorithm>

namespace mkwvk::framegen_rows {

enum Mode { MODE_OFF = 0, MODE_AUTO = 1, MODE_FIXED = 2, kModes = 3 };

/// Effective top fixed multiplier: 8x normally, or dlss_most + 1 (clamped to [2, 8]) while DLSS FG caps it.
inline int fixed_top(int dlss_most) {
    if (dlss_most <= 0) return 8;
    return std::clamp(dlss_most + 1, 2, 8);
}

/// Number of fixed multiplier stops (2x .. fixed_top): 7 normally (2x..8x), 5 on RTX 50 (2x..6x), 1 on RTX 40 (2x only).
inline int fixed_stop_count(int dlss_most) { return fixed_top(dlss_most) - 2 + 1; }

/// Mode (0 Off, 1 Auto, 2 Fixed) from opts.framegen (0 Off, 1 Auto, 2..8 Fixed).
inline int mode_of(int framegen) {
    if (framegen <= 0) return MODE_OFF;
    if (framegen == 1) return MODE_AUTO;
    return MODE_FIXED;
}

/// Step the Frame generation Mode row (Off / Auto / Fixed, wrapping) from opts.framegen.
/// Remembers last_fixed (updated whenever leaving Fixed, default 2) so switching back to Fixed restores it (capped to fixed_top).
inline int step_mode(int framegen, int dir, int* last_fixed, int dlss_most) {
    if (framegen >= 2 && last_fixed) *last_fixed = std::clamp(framegen, 2, 8);
    const int cur = mode_of(framegen);
    const int next = (cur + (dir > 0 ? 1 : kModes - 1)) % kModes;
    if (next == MODE_OFF) return 0;
    if (next == MODE_AUTO) return 1;
    const int pick = (last_fixed && *last_fixed >= 2 && *last_fixed <= 8) ? *last_fixed : 2;
    return std::min(pick, fixed_top(dlss_most));
}

/// Effective displayed/slider fixed multiplier (2 .. fixed_top) for opts.framegen >= 2.
inline int active_multiplier(int framegen, int dlss_most) {
    const int top = fixed_top(dlss_most);
    return std::clamp(framegen < 2 ? 2 : framegen, 2, top);
}

/// Step the Fixed Multiplier slider (2x .. fixed_top, stops at ends — no wrapping).
inline int step_multiplier(int framegen, int dir, int dlss_most) {
    const int top = fixed_top(dlss_most);
    const int cur = active_multiplier(framegen, dlss_most);
    return std::clamp(cur + (dir > 0 ? 1 : dir < 0 ? -1 : 0), 2, top);
}

/// Map fixed multiplier value (2..top) to permille (0..1000). Handles 1-stop (top == 2) safely without division by zero.
inline int multiplier_permille(int framegen, int dlss_most) {
    const int top = fixed_top(dlss_most);
    if (top <= 2) return 0;
    const int cur = active_multiplier(framegen, dlss_most);
    return (int)((long long)(cur - 2) * 1000 / (top - 2));
}

/// Map permille (0..1000) to fixed multiplier value (2..top). Handles 1-stop (top == 2) cleanly (returns 2).
inline int multiplier_from_permille(int permille, int dlss_most) {
    const int top = fixed_top(dlss_most);
    if (top <= 2) return 2;
    const int p = permille < 0 ? 0 : permille > 1000 ? 1000 : permille;
    const int idx = (p * (top - 2) + 500) / 1000;
    return std::clamp(2 + idx, 2, top);
}

/// Frame generation's Auto by NVIDIA DLSS Frame Generation (vk_framegen.cpp framegen_auto_dlss_update): the fixed multiplier
/// Auto runs DLSS-G at. refresh_mhz: the display's (0 or less: not known, counted as 60 Hz, as Auto's own counts it);
/// cap_fps: the game's frame rate cap (0: Uncapped); dlss_most: what DLSS-G makes at most between two of the game's frames
/// (vk_dlss.h dlss_fg_most; 0: DLSS FG does not make them here). 0: not DLSS FG's; 1: DLSS FG's 2x does not fit this display
/// at this cap (the renderer's own Auto then); else the highest multiplier from 2 to dlss_most + 1 whose frames the display
/// shows: cap x M at most the refresh x 1.005, the slack taking a /1.001 mode (119.88 Hz) as its round rate. 2x from 120 Hz
/// at 60, 3x from 180 Hz, 4x from 240 Hz. Uncapped: 2x from 120 Hz
inline int auto_dlss_multiplier(int refresh_mhz, int cap_fps, int dlss_most) {
    if (dlss_most <= 0) return 0;
    const long long shown = (long long)(refresh_mhz > 0 ? refresh_mhz : 60000) * 1005;   // (the refresh x 1.005, in millionths of Hz)
    const long long m = cap_fps > 0 ? shown / ((long long)cap_fps * 1000000) : shown >= 120LL * 1000000 ? 2 : 1;
    return (int)std::clamp<long long>(m, 1, dlss_most + 1);
}

/// Auto's multiplier by DLSS FG as it is taken (vk_framegen.cpp auto_dlss_settled): the rule's value (auto_dlss_multiplier)
/// once it has held for hold_ms, so a refresh that comes and goes (a window across two displays, a mode change) does not make
/// the sets and the swapchain again each time. At once from none (-1: Auto just chosen) or from 0 (NGX's first answer, DLSS
/// FG just chosen), and to 0 (NGX gave up, another maker chosen). A candidate of -1 (not Auto) leaves it at none. pending:
/// the new value waiting, since since_ms
struct AutoSettle {
    int value = -1, pending = -1;
    long long since_ms = 0;
};
inline int auto_settle(AutoSettle& s, int candidate, long long now_ms, long long hold_ms = 2000) {
    if (candidate < 0) {
        s = AutoSettle{};
    } else if (candidate == s.value) {
        s.pending = -1;
    } else if (s.value <= 0 || candidate == 0) {
        s.value = candidate, s.pending = -1;
    } else if (candidate != s.pending) {   // (a new value: its hold starts now)
        s.pending = candidate, s.since_ms = now_ms;
    } else if (now_ms - s.since_ms >= hold_ms) {
        s.value = candidate, s.pending = -1;
    }
    return s.value;
}

} // namespace mkwvk::framegen_rows

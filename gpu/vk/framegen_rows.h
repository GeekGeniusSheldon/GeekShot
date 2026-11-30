/* The Frame generation multiplier's top (menu/framegen.cpp: its lock and its value from the game's snapshot): 2x..8x,
   capped by dlss_fg_most(). No Vulkan, no drawing: tests/test_menu_stepped_sliders.py checks it. */
#pragma once

#include <algorithm>

namespace mkwvk::framegen_rows {

/// Effective top fixed multiplier: 8x normally, or dlss_most + 1 (clamped to [2, 8]) while DLSS FG caps it.
inline int fixed_top(int dlss_most) {
    if (dlss_most <= 0) return 8;
    return std::clamp(dlss_most + 1, 2, 8);
}

} // namespace mkwvk::framegen_rows

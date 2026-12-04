// (longshot) The unit and the frame's context of the renderer's own overlays (vk_menu.cpp; the menu's frame and pages are
// the game side's, game-ui). Sizes are points of a 720-line window times the unit (unit()).
#pragma once

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

#include "vk_paint.h"
#include "vk_ui_fonts.h"

namespace mkwvk::ui {

/// The unit: pixels per point. By the window's height and the Menu size (1 Small, 2 Medium, 3 Large; anything else, as the
/// 0 Auto of older options files: Medium, whatever the input); *margin: the edge kept clear (5% at Large, the TV size)
inline float unit(float h, int size, float* margin) {
    if (size < 1 || size > 3) size = 2;
    const float k = size == 1 ? 0.78f : size == 3 ? 1.2f : 0.9f;
    *margin = h * (size == 3 ? 0.05f : 0.025f);
    return h / 720.0f * k;
}

struct Ctx {
    paint::List* d;
    Fonts f;
    float s;      // (pixels per point)
    float w, h;   // (the window)
    float safe;   // (the margin kept clear at each edge, pixels)
    bool pad;     // (a controller was the last input: its buttons in the prompts)
    int confirm_dot = 3, back_dot = 1;   // (the face buttons that confirm and go back: vk_menu_keys.h dot, 3 the bottom, 1 the right)
    int paste_dot = 0;   // (the spare face button for Paste in text fields or Clear in the binding grid)
};

} // namespace mkwvk::ui

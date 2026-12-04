// The Insert menu's mouse: a point in the window as one in the menu's column of the window's image. Plain arithmetic, no
// Vulkan or drawing: tests/test_menu_hit.cpp checks it.
#pragma once

#include <algorithm>
#include <cmath>

namespace mkwvk::menu_hit {

/// A point in the window's pixels (the cursor's, in a window win_w x win_h pixels) in the window's image (img_w x img_h:
/// the swapchain's; the same size as a rule, but not while a resize is on its way)
inline void to_image(int x, int y, int win_w, int win_h, int img_w, int img_h, int* ix, int* iy) {
    *ix = win_w > 0 ? (int)((long long)x * img_w / win_w) : x;
    *iy = win_h > 0 ? (int)((long long)y * img_h / win_h) : y;
}
/// The menu's column in a window image w x h pixels: the whole window (its card is in it, game/crates/ui
/// menu_layout.rs, on every shape, 21:9 too), so ox is 0. draw_menu lays its pages out from x 0 in a column w wide and
/// moves what it drew over by ox, the hosted page's controls (UI, vk_ui.cpp) with them. The one transform of the menu's
/// picture, for drawing and for the mouse alike: a cursor tested against what the menu drew goes through to_column
struct Column {
    float ox = 0, w = 0;
};
inline Column column_of(float w, float h) {
    Column c;
    (void)h;
    c.w = w, c.ox = 0;
    return c;
}
/// The cursor (x, y in a window win_w x win_h pixels) in the menu column's pixels of an image img_w x img_h: to_image, then
/// back by the column's offset
inline void to_column(int x, int y, int win_w, int win_h, int img_w, int img_h, int* cx, int* cy) {
    to_image(x, y, win_w, win_h, img_w, img_h, cx, cy);
    *cx -= (int)column_of((float)img_w, (float)img_h).ox;
}

} // namespace mkwvk::menu_hit

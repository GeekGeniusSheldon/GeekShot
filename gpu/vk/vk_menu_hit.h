// The Insert menu's mouse: what a point over it is on. The menu records each control's rectangle as it draws it (Map::add, in
// the window image's pixels), and the next frame's mouse is tested against them (Map::at): the picture and the hit-test cannot
// drift apart, at any size. Plain arithmetic, no Vulkan or drawing: tests/test_menu_hit.cpp checks it.
#pragma once

#include <algorithm>
#include <cmath>

namespace mkwvk::menu_hit {

enum Part {
    kNone,      // off the menu's controls (still over the menu: a click does nothing)
    kOutside,   // off the menu
    kTabPrev,   // the tab strip's left end
    kTab,       // a tab: index
    kTabNext,   // its right end
    kRow,       // an option's row: index (the tab's own), side -1 the value's left half, 1 its right half, 0 the name
    kSlider,    // a slider row's track: index, permille 0 to 1000 along it
    kCtlOption, // the Controls page: one of its own rows above the grid (index), side -1 the value's left half, 1 its right
                // half, 0 the name
    kCtlRow,    // the Controls page: a row's name (index; index == the count: Reset to defaults)
    kCtlCell,   // a binding: index the row, side the CtlColumn
    kListLine,  // a list (the teleport list, the inventory): a line as shown (index, 0 the top one), side -1 the left half, 1 the right half
    kButton,    // the restart question's buttons: index 0 Later, 1 Restart now
};
enum CtlColumn { kCtlPrimary, kCtlAlternate, kCtlKeyboard, kCtlToggle, kCtlReset, kCtlColumns };
struct Hit {
    Part part = kNone;
    int index = -1;
    int side = 0;
    int permille = 0;
};

/// A point in the window's pixels (the cursor's, in a window win_w x win_h pixels) in the window's image (img_w x img_h:
/// the swapchain's; the same size as a rule, but not while a resize is on its way)
inline void to_image(int x, int y, int win_w, int win_h, int img_w, int img_h, int* ix, int* iy) {
    *ix = win_w > 0 ? (int)((long long)x * img_w / win_w) : x;
    *iy = win_h > 0 ? (int)((long long)y * img_h / win_h) : y;
}
/// The menu's column in a window image w x h pixels: as wide as a 16:9 screen of its height, in the middle (a window of 16:9
/// or narrower: the whole of it). draw_menu lays its pages out from x 0 in a column w wide and moves what it drew over by
/// ox, the hosted page's controls (UI, vk_ui.cpp) with them. The one transform of the menu's picture, for drawing and for the
/// mouse alike: a cursor tested against what the menu drew goes through to_column
struct Column {
    float ox = 0, w = 0;
};
inline Column column_of(float w, float h) {
    Column c;
    c.w = std::min(w, std::floor(h * 16.0f / 9.0f + 0.5f));
    c.ox = std::floor((w - c.w) * 0.5f);
    return c;
}
/// The cursor (x, y in a window win_w x win_h pixels) in the menu column's pixels of an image img_w x img_h: to_image, then
/// back by the column's offset
inline void to_column(int x, int y, int win_w, int win_h, int img_w, int img_h, int* cx, int* cy) {
    to_image(x, y, win_w, win_h, img_w, img_h, cx, cy);
    *cx -= (int)column_of((float)img_w, (float)img_h).ox;
}
/// A slider's value for a point along its track (lo to hi in steps of step), nearest step, held to its ends
inline int slider_value(int permille, int lo, int hi, int step) {
    if (step <= 0 || hi <= lo) return lo;
    const int steps = (hi - lo) / step;
    const int k = (permille * steps + 500) / 1000;
    return lo + (k < 0 ? 0 : k > steps ? steps : k) * step;
}
/// Where along the track a value is, in permille (the knob's place)
inline int slider_permille(int v, int lo, int hi) {
    if (hi <= lo) return 0;
    const int p = (int)((long long)(v - lo) * 1000 / (hi - lo));
    return p < 0 ? 0 : p > 1000 ? 1000 : p;
}
/// Where stop index (0 .. count - 1) sits along a stepped slider track in permille (0..1000).
/// A 1-stop slider returns 0 (avoiding division by zero, matching slider_permille(v, lo, lo)).
inline int slider_stop_permille(int index, int count) {
    if (count <= 1) return 0;
    const int i = index < 0 ? 0 : index >= count ? count - 1 : index;
    return (int)((long long)i * 1000 / (count - 1));
}
/// Nearest stop index (0 .. count - 1) for a track position permille (0..1000).
inline int slider_stop_index(int permille, int count) {
    if (count <= 1) return 0;
    const int p = permille < 0 ? 0 : permille > 1000 ? 1000 : permille;
    const int i = (p * (count - 1) + 500) / 1000;
    return i < 0 ? 0 : i >= count ? count - 1 : i;
}
/// Index of value v in an ordered stop list stops[0 .. count - 1], or 0 when not found / empty.
inline int slider_find_stop(int v, const int* stops, int count) {
    if (!stops || count <= 0) return 0;
    for (int i = 0; i < count; i++)
        if (stops[i] == v) return i;
    return 0;
}
/// Stop value at permille (0..1000) along an ordered stop list stops[0 .. count - 1].
inline int slider_stop_value(int permille, const int* stops, int count) {
    if (!stops || count <= 0) return 0;
    return stops[slider_stop_index(permille, count)];
}

/// State for a mouse drag on a slider row, supporting commit-on-release for heavy settings.
/// When commit_on_release is true, dragging updates preview only (leaving live option untouched)
/// and commits once when release() is called; cancel() discards the preview without committing.
struct DragState {
    int row = -1;
    int preview = 0;
    bool deferred = false;
    bool dirty = false;

    bool active() const { return row >= 0; }
    bool active_on(int r) const { return row >= 0 && row == r; }
    bool begin(int r, int v, int live, bool commit_on_release) {
        row = r;
        preview = v;
        deferred = commit_on_release;
        dirty = (v != live);
        return !deferred && dirty;
    }
    bool update(int v, int live) {
        if (row < 0) return false;
        preview = v;
        dirty = (v != live);
        return !deferred && dirty;
    }
    bool release(int* out_value) {
        const bool commit = row >= 0 && deferred && dirty;
        if (commit && out_value) *out_value = preview;
        row = -1;
        deferred = false;
        dirty = false;
        return commit;
    }
    void cancel() {
        row = -1;
        deferred = false;
        dirty = false;
    }
};

/// What a left click on an option's row does after it selects the row (side: the Hit's): kClickSelect nothing more, kClickRight
/// and kClickLeft as Right and Left, kClickConfirm as Enter. The name only selects the row and shows its help: a click there
/// used to change the value as Right, so clicking "Output resolution" to read about it moved it a step, and closing the menu
/// asked to restart. A choice's halves lower and raise it; a toggle's halves are its two values (left lo, right hi), so the half already
/// chosen leaves it as it is (on: the toggle is at hi) and the other flips it. A row without a value (a page, Restart, Quit)
/// opens
enum RowClick { kClickLeft = -1, kClickSelect = 0, kClickRight = 1, kClickConfirm = 2 };
inline RowClick row_click(bool has_value, bool toggle, int side, bool on = false) {
    if (!has_value) return kClickConfirm;
    if (side == 0) return kClickSelect;
    if (toggle) return (side > 0) == on ? kClickSelect : kClickRight;   // (a toggle's Right flips it either way)
    return side > 0 ? kClickRight : kClickLeft;
}

/// The controls as last drawn
struct Map {
    struct Box {
        float x0, y0, x1, y1;
        Part part;
        int index;
        float v0, v1;   // (a value's span, for its halves: side -1 left of the middle, 1 right; v0 >= v1: none)
        float t0, t1;   // (a slider's track: kSlider along it; t0 >= t1: none)
        int side;       // (a fixed side: the Controls page's cells)
    };
    static constexpr int kMax = 128;   // (the Controls grid including its hold-to-toggle cells)
    static constexpr float kGrab = 6;   // (a click this far past either end of a track still takes the end, in pixels)
    Box box[kMax];
    int n = 0;
    float ax0 = 0, ay0 = 0, ax1 = 0, ay1 = 0;   // (the menu's area: off it, kOutside)

    void clear(float x0, float y0, float x1, float y1) { n = 0, ax0 = x0, ay0 = y0, ax1 = x1, ay1 = y1; }
    void add(float x0, float y0, float x1, float y1, Part part, int index, float v0 = 0, float v1 = 0, float t0 = 0, float t1 = 0,
             int side = 0) {
        if (n < kMax) box[n++] = {x0, y0, x1, y1, part, index, v0, v1, t0, t1, side};
    }
    Hit at(float x, float y) const {
        Hit hit;
        if (x < ax0 || y < ay0 || x >= ax1 || y >= ay1) return hit.part = kOutside, hit;
        for (int i = n - 1; i >= 0; i--) {   // (the last drawn on top)
            const Box& b = box[i];
            if (x < b.x0 || y < b.y0 || x >= b.x1 || y >= b.y1) continue;
            hit.part = b.part, hit.index = b.index, hit.side = b.side;
            if (b.t0 < b.t1 && x >= b.t0 - kGrab && x < b.t1 + kGrab) {
                hit.part = kSlider;
                hit.permille = permille(b, x);
                return hit;
            }
            if (b.v0 < b.v1 && x >= b.v0 && x < b.v1) hit.side = x < (b.v0 + b.v1) / 2 ? -1 : 1;
            return hit;
        }
        return hit;
    }
    /// A drag that started on row's slider: the point's place along its track, held to its ends, wherever the cursor went;
    /// -1 when the row has no track now
    int drag(float x, int row) const {
        for (int i = 0; i < n; i++)
            if (box[i].part == kRow && box[i].index == row && box[i].t0 < box[i].t1) return permille(box[i], x);
        return -1;
    }
    static int permille(const Box& b, float x) {
        const int p = (int)((x - b.t0) * 1000 / (b.t1 - b.t0));
        return p < 0 ? 0 : p > 1000 ? 1000 : p;
    }
};

} // namespace mkwvk::menu_hit

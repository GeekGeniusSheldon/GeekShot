// The Insert menu's mouse (gpu/vk/vk_menu_hit.h): a cursor over what is drawn comes back to the same place in the menu's
// column, at any aspect and through a window whose pixels are not the swapchain's.
#include "../gpu/vk/vk_menu_hit.h"

#include <cmath>
#include <cstdio>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

using namespace mkwvk::menu_hit;

int main() {
    // ---- a window of 1280 x 720 pixels over a 2560 x 1440 image (the swapchain not yet resized, or a scaled window) ----
    int ix = 0, iy = 0;
    to_image(640, 360, 1280, 720, 2560, 1440, &ix, &iy);
    CHECK("to the image's pixels", ix == 1280 && iy == 720);
    to_image(5, 7, 0, 0, 2560, 1440, &ix, &iy);
    CHECK("no window size: as it is", ix == 5 && iy == 7);

    // ---- a click lands where it is drawn, at any aspect: the menu's column (and the hosted page in it, UI's controls) is laid
    // out from x 0 and drawn moved over by column_of's ox; the cursor goes back by the same ox (to_column). Before, the hosted
    // page's pointer went through to_image alone, so on a window wider than 16:9 a click landed ox pixels right of the cursor.
    // Each window: its image's pixels and the desktop's scale (SDL reports the cursor in the window's points) ----
    struct Win { const char* name; int w, h; float scale; };
    const Win wins[] = {
        {"16:9", 1920, 1080, 1}, {"21:9", 2560, 1080, 1}, {"21:9 3440", 3440, 1440, 1}, {"32:9", 5120, 1440, 1},
        {"16:10", 1920, 1200, 1}, {"4:3", 1600, 1200, 1}, {"16:9 at 125 %", 1920, 1080, 1.25f},
        {"21:9 at 150 %", 3440, 1440, 1.5f}, {"16:10 at 125 %", 2560, 1600, 1.25f}, {"odd 1366 x 767", 1366, 767, 1},
        {"odd 1366 x 767 at 150 %", 1366, 767, 1.5f},
    };
    for (const Win& win : wins) {
        const Column col = column_of((float)win.w, (float)win.h);
        CHECK(win.name, col.w > 0 && col.w <= (float)win.w && col.ox >= 0 && col.ox + col.w <= (float)win.w);
        CHECK(win.name, col.ox == 0 && col.w == (float)win.w);   // (the whole window: the settings column its left third)
        // (the centres of a grid of controls over the whole column, as the hosted page's tabs, rows and value halves cover it;
        // the window in points at that scale; the cursor in points made pixels as host/posix/display_sdl.c
        // pointer_publish_at does)
        const int ww = (int)((float)win.w / win.scale), wh = (int)((float)win.h / win.scale);
        const int cols = 6, rows = 12;
        for (int r = 0; r < rows; r++)
            for (int k = 0; k < cols; k++) {
                const double x = col.w * (k + 0.5) / cols, y = (double)win.h * (r + 0.5) / rows;
                const double cx = x + col.ox, cy = y;   // (as drawn)
                const double pt_x = cx * ww / win.w, pt_y = cy * wh / win.h;
                const int px = (int)std::floor(pt_x * win.w / ww), py = (int)std::floor(pt_y * win.h / wh);
                int ux = 0, uy = 0;
                to_column(px, py, win.w, win.h, win.w, win.h, &ux, &uy);
                if (std::fabs(ux - x) > 2 || std::fabs(uy - y) > 2) {
                    std::fprintf(stderr, "FAIL %s: drawn at %.1f,%.1f, the cursor there was %d,%d\n", win.name, x, y, ux, uy);
                    return 1;
                }
            }
        // (a window resized and its image not yet: the image's column, not the window's)
        int ux = 0, uy = 0;
        to_column((int)((col.ox + col.w * 0.5f) / 2), win.h / 4, win.w / 2, win.h / 2, win.w, win.h, &ux, &uy);
        CHECK(win.name, ux >= (int)(col.w * 0.5f) - 2 && ux <= (int)(col.w * 0.5f) + 2);
    }

    std::printf("PASS: the cursor in the menu's column\n");
    return 0;
}

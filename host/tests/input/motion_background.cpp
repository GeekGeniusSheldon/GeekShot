// A pad's motion counts only when its buttons do (host/nn_hid.c motion_counts, cut): with the window in front, or behind
// another when "Controller in background" or HOS_INPUT_BACKGROUND=1 asks (=0 keeps them to the front); else at rest.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/compat/longshot_env.h"
#include "cut/motion_counts.inc"

TEST_CASE("motion counts as the buttons do") {
    const struct { int front; const char* env; int menu, want; } cases[] = {
        {1, nullptr, 0, 1}, {1, "0", 0, 1}, {0, nullptr, 0, 0}, {0, nullptr, 1, 1}, {0, "1", 0, 1}, {0, "0", 1, 0}};
    for (const auto& c : cases) {
        CAPTURE(c.front);
        CAPTURE(c.env ? c.env : "unset");
        CAPTURE(c.menu);
        CHECK(motion_counts(c.front, c.env, c.menu) == c.want);
    }
}
int hos_popout_focused(void) { return 0; }   /* (host/display.c, posix/display_sdl.c: none) */
int hos_headset_live(void) { return 0; }   /* (host/headset_pad.c: no headset) */

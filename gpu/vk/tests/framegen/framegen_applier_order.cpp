// Frame generation runs at the multiplier the settings snapshot's own Frame generation by and Upscaler allow.
//
// settings/framegen.cpp's `framegen` applier once capped a fixed multiplier at what DLSS FG makes when it took it, but
// dlss_fg_most() reads opts.framegen_by (the `framegen_rows` applier, after it in the file) and the Upscaler (settings/
// upscaler.cpp's, by the link order): the cap read the snapshot before's rows. On an RTX 40 (2x at most) at a fixed 4x, going
// from DLSS FG back to Built-in FG, or turning the Upscaler off under DLSS FG, stored 2x, and the game sends no new snapshot
// until a setting moves: the menu said 4x, the renderer ran 2x. The cap is where the multiplier runs now (vk_framegen.cpp
// framegen_now: framegen_capped of what the applier published, framegen_row_publish).
//
// Each step is one snapshot: the two appliers in the file's order, then the Upscaler's stand-in. The multiplier that runs is
// framegen_capped of the value PUBLISHED to the renderer (not opts.framegen, which no other thread reads).
#include "check.h"
#include <algorithm>
#include "gpu/vk/framegen_rows.h"
#include "cut/fg_capped.inc"

struct LsSettings {
    int frame_generation = 0, frame_generation_multiplier = 2, frame_generation_by = 0, nvidia_reflex = 0, amd_anti_lag_2 = 0;
    int dlss = 1;
};
namespace mkwvk {
struct { int framegen = 0, framegen_by = 0, reflex = 0, dlss = 1; } opts;
static int published = 0;   // (what framegen_row_publish handed the renderer's other threads)
static const int most_known = 1;   // (an RTX 40: DLSS-G makes one frame between two of the game's, 2x at most)
// (vk_dlss.cpp dlss_fg_most: DLSS FG's most only while it is chosen, opts.framegen_by == 0, and an upscaler's engine runs)
static int dlss_fg_most() { return opts.framegen_by == 0 && opts.dlss ? most_known : 0; }
static void framegen_row_publish(int v) { published = v; }
static void reflex_row_publish(int) {}
static void antilag_row_changed(int) {}
static bool take_setting(int& held, int value) { return held != value ? (held = value, true) : false; }
namespace fgr = framegen_rows;
#include "cut/fg_applier_framegen.inc"
#include "cut/fg_applier_rows.inc"
// (settings/upscaler.cpp's applier, linked after framegen.cpp: the Upscaler row)
static void applier_upscaler(const LsSettings& now) { take_setting(opts.dlss, now.dlss); }
}  // namespace mkwvk

TEST_CASE("a fixed multiplier runs as its own snapshot's rows allow") {
    using namespace mkwvk;
    struct Step { int by, upscaler, want; const char* what; };
    // (fixed at 4x throughout; by 0 DLSS FG, 1 Built-in FG; the Upscaler on (an engine) or off)
    const Step steps[] = {
        {1, 1, 4, "Built-in FG at a fixed 4x"},
        {0, 1, 2, "DLSS FG chosen: 2x, what it makes here"},
        {1, 1, 4, "Built-in FG again: the 4x the menu shows"},
        {0, 1, 2, "DLSS FG again"},
        {0, 0, 4, "the Upscaler off: no DLSS FG, the renderer's own 4x"},
    };
    LsSettings now;
    now.frame_generation = 2, now.frame_generation_multiplier = 4;
    opts.framegen_by = 1, opts.framegen = 2, published = 2;   // (the snapshot before: Built-in FG at Fixed 2x; the first step must publish 4x afresh)
    for (const Step& s : steps) {
        now.frame_generation_by = s.by, now.dlss = s.upscaler;
        applier_framegen(now), applier_rows(now), applier_upscaler(now);   // (settings.cpp: every applier, in order)
        CHECK_MESSAGE(framegen_capped(published, dlss_fg_most()) == s.want, s.what);   // (framegen_now)
    }
}

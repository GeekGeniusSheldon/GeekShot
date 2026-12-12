// The CRT filter's raster as the output effects make it (gpu/vk/fx_list.h step_size of the crt mod's first pass,
// { lines, maxScale: 0.5 }): value for value the renderer's old CRT pass's (crt_policy.h, gone). And the output stage's
// place in the present: after the scaling and frame generation, before the HDR pass and overlays, never on PQ codes.
#include "check.h"
#include "gpu/vk/fx_list.h"
#include "std_all.h"
// (the mod's raster: crt_lines 0, 1, 2 as 240, 480, 720 lines, capped at half the output's height)
static fx_list::StepSize raster(uint32_t w, uint32_t h, int choice) {
    GameOutStep o{};
    o.size = GAME_OUT_SIZE_LINES;
    o.lines = choice <= 0 ? 240u : choice == 1 ? 480u : 720u;
    o.max_scale = 0.5f;
    return fx_list::step_size(o, false, w, h);
}
TEST_CASE("the CRT mod's raster is the renderer's old CRT raster for every output size; output and scale sizes") {
    CHECK((raster(1920, 1080, 0).h == 240 && raster(1920, 1080, 0).w == 427));
    CHECK((raster(3840, 2160, 0).h == 240 && raster(3840, 2160, 0).w == 427));
    CHECK((raster(3840, 2160, 1).h == 480 && raster(3840, 2160, 1).w == 853));
    CHECK((raster(3840, 2160, 2).h == 720 && raster(3840, 2160, 2).w == 1280));
    CHECK((raster(1280, 720, 2).h == 360 && raster(1280, 720, 2).w == 640));
    CHECK((raster(3440, 1440, 0).h == 240 && raster(3440, 1440, 0).w == 573));
    CHECK((raster(5120, 1440, 1).w == 1707));
    CHECK((raster(1, 1, 2).w == 1 && raster(1, 1, 2).h == 1));
    CHECK((raster(1081, 1081, 2).h == 540));
    // (every output size the old policy took, its raster to the pixel: min(lines, max(1, h / 2)), width rounded)
    for (uint32_t h = 1; h <= 2400; h += 7)
        for (uint32_t w : {h, h * 4 / 3 + 1, h * 16 / 9, h * 21 / 9 + 3}) {
            if (!w) continue;
            for (int c = 0; c < 3; c++) {
                const uint32_t lines[] = {240, 480, 720};
                const uint32_t eh = std::min(lines[c], std::max(1u, h / 2));
                const uint32_t ew = std::max(1u, (uint32_t)(((uint64_t)w * eh + h / 2) / h));
                const fx_list::StepSize r = raster(w, h, c);
                CHECK((r.w == ew && r.h == eh));
            }
        }
    // (the last pass and an output-sized one: the output's; a scale: rounded, at least 1)
    GameOutStep o{};
    CHECK((fx_list::step_size(o, false, 1920, 1080).w == 1920));
    o.size = GAME_OUT_SIZE_LINES, o.lines = 240;
    CHECK((fx_list::step_size(o, true, 1920, 1080).h == 1080 && fx_list::step_size(o, false, 1920, 1080).h == 240));
    o.size = GAME_OUT_SIZE_SCALE, o.scale = 0.5f;
    CHECK((fx_list::step_size(o, false, 1921, 1081).w == 961 && fx_list::step_size(o, false, 1, 1).h == 1));
}

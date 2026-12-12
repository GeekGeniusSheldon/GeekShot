// DLSS's feature made before the game's first 3D frame (RX_VK_DLSS_PREWARM, on by default): the first gameplay frame
// after a load made it (70-120 ms of the replay thread). dlss_checks.h's rule for the DLAA-mode feature and the sizes
// played, then where the renderer calls the pieces (vk_replay.cpp, vk_temporal.cpp, vk_dlss.cpp, the menu).
#include "check.h"
#include <cstdio>
#include "gpu/vk/dlss_checks.h"
#include "gpu/vk/upscaler_rows.h"
namespace dc = mkwvk::dlss_checks;
namespace ur = mkwvk::upscaler_rows;
TEST_CASE("DLSS's DLAA-mode feature rule and the sizes the prewarm makes the feature for") {
    auto check = [&](const char* what, bool ok) { CHECK_MESSAGE(ok, what); };
    // DLAA asked: its feature at a full-size frame, with the switch or not
    check("DLAA, full size", dc::dlaa_feature(true, true, false) && dc::dlaa_feature(true, true, true));
    // DLSS at a full-size frame: DLAA's mode without the switch (as before), the scaled mode with it
    check("DLSS full size, no switch", dc::dlaa_feature(true, false, false));
    check("DLSS full size, the switch", !dc::dlaa_feature(true, false, true));
    // a smaller frame never takes DLAA's mode here (mode_for picks the scaled one)
    check("smaller frame", !dc::dlaa_feature(false, false, false) && !dc::dlaa_feature(false, true, true));
    // the scaled modes' ranges hold the full size at 2560x1440 (MaxQuality's 1280x720 to 2560x1440): taken by it
    dc::ModeRange r[2] = {{1280, 720, 2560, 1440}, {854, 480, 1280, 720}}, took;
    check("full size in MaxQuality's range", dc::mode_for(2560, 1440, 2560, 1440, r, 2, &took) == 0);
    // the size the game draws at a share (share_size, its twelfth, both sides rounded up), the largest size the prewarm and
    // prepare make the feature for
    auto share = [](uint32_t ow, uint32_t oh, int scale, uint32_t w, uint32_t h) {
        uint32_t sw = 0, sh = 0;
        ur::share_size(ow, oh, scale / 10000.0f, sw, sh);
        return sw == w && sh == h;
    };
    check("Quality at 3840x2160: 2560x1440", share(3840, 2160, 6667, 2560, 1440));
    check("75 % at 2560x1440: 1920x1080", share(2560, 1440, 7500, 1920, 1080));
    check("58 % at 2048x1152: the game's 1195x672", share(2048, 1152, 5833, 1195, 672));
    check("a third of 4416x1864: the game's 1472x622", share(4416, 1864, 3333, 1472, 622));
    check("Auto's top, 11/12 of 3840x2160: 3520x1980", share(3840, 2160, 9167, 3520, 1980));
}

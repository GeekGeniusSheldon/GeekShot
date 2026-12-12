// vk_framegen.cpp's flow_tiled_fits: fg_flow.comp's tiled path where its LDS tiles fit the device's shared memory (R <= 8
// at 16 KB), the untiled fallback where R = 9..16 do not.
#include "check.h"
#include <cstdint>
#include "cut/framegen_flow_fits.inc"

TEST_CASE("flow_tiled_fits picks the tiled flow only where its tiles fit") {
    CHECK(flow_lds_bytes(8) == 16000u);
    CHECK(flow_lds_bytes(9) == 16848u);
    CHECK(flow_lds_bytes(16) == 23680u);
    CHECK(flow_tiled_fits(1, 16384u));
    CHECK(flow_tiled_fits(8, 16384u));
    CHECK(!flow_tiled_fits(9, 16384u));
    CHECK(!flow_tiled_fits(16, 16384u));
    CHECK(flow_tiled_fits(12, 20000u));
    CHECK(!flow_tiled_fits(13, 20000u));
    CHECK(flow_tiled_fits(16, 23680u));
    CHECK(flow_tiled_fits(16, 32768u));
    CHECK(flow_tiled_fits(16, 65536u));
}

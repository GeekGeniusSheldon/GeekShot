// A pass hazard does not walk every texture the pass sampled (vk_draw.cpp draw_hazards): earlier draws record the targets
// they sampled as bits (draw_key.h writes_sampled_target), and a later draw writing one of them is the hazard.
#include "check.h"
#include "gpu/vk/draw_key.h"
using namespace mkwvk;

TEST_CASE("a draw hazards only the targets earlier draws sampled") {
    CHECK(writes_sampled_target(1u, 1u));
    CHECK(writes_sampled_target(0x100u, 0x100u));
    CHECK(writes_sampled_target(0x5u, 0x4u));
    CHECK(!writes_sampled_target(1u, 2u));
    CHECK(!writes_sampled_target(0u, 0x1FFu));
    CHECK(!writes_sampled_target(0x1FFu, 0u));
}

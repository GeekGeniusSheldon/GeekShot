// bc_levels.h: the size a block-compressed texture is padded to so every level halves evenly down to 16 texels.
#include "check.h"
#include "gpu/vk/bc_levels.h"

using namespace mkwvk::bc_levels;

TEST_CASE("blocks and the first uneven level") {
    CHECK((blocks(1) == 1 && blocks(4) == 1 && blocks(5) == 2 && blocks(1365) == 342));
    CHECK((first_uneven(2048, 2048, 12) == 12 && first_uneven(512, 256, 10) == 10));
    CHECK(first_uneven(1365, 1365, 11) == 2);
    CHECK(first_uneven(683, 683, 10) == 1);
    CHECK(first_uneven(768, 768, 10) == 7);
    CHECK(first_uneven(1536, 1536, 11) == 8);
    CHECK(first_uneven(1024, 1365, 11) == 2);   // (either side)
}

TEST_CASE("even sizes") {
    CHECK(even_size(1365, 11) == 1536);
    CHECK(even_size(683, 10) == 768);
    CHECK((even_size(768, 10) == 768 && even_size(1536, 11) == 1536));
    CHECK((even_size(2048, 12) == 2048 && even_size(256, 9) == 256));
    CHECK((even_size(171, 8) == 192 && even_size(12, 4) == 12));
    for (uint32_t w = 16; w <= 2048; w++) {
        uint32_t levels = 1, big = 0;
        while ((w >> levels) > 0) levels++;
        const uint32_t e = even_size(w, levels);
        while (big < levels && (e >> big) >= 16) big++;
        CAPTURE(w);
        REQUIRE((e >= w && first_uneven(e, e, levels) >= big));
    }
}

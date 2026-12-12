// keep_rendered.h: how long an unused texture the GPU drew is kept, by the memory in use and the presents' rate.
#include "check.h"
#include "gpu/vk/keep_rendered.h"

TEST_CASE("a minute far from the limit, 600 presents near it; the age by presents, with a 120-present floor") {
    const uint64_t MB = 1ull << 20, allowed = 7244 * MB;   // (an 8 GB RX 7700S)
    using keep_rendered::presents;
    using keep_rendered::keeps;
    CHECK(presents(false, 0, 0) == 3600);
    CHECK(presents(true, 3000 * MB, allowed) == 3600);
    CHECK(presents(true, allowed / 100 * 96, allowed) == 3600);
    CHECK(presents(true, allowed / 100 * 97, allowed) == 600);
    CHECK(presents(true, allowed, allowed) == 600);   // (AMD's report clamped at what it allows)
    CHECK(presents(true, allowed + 600 * MB, allowed) == 600);
    CHECK((keeps(3599, 3599, 3600) && !keeps(3600, 3600, 3600)));
    CHECK(!keeps(210, 3600, 3600));                   // (a minute at 3.5 fps)
    CHECK((keeps(119, 2000, 600) && !keeps(120, 2057, 600)));
    CHECK((keeps(59, 1000, 60) && !keeps(60, 1000, 60)));
}

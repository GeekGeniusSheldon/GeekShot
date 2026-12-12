// Simulated turf's adaptive capacity (sim_turf_capacity.h): a grown target installed or given up, and the stock-compatible
// copy of forward and reverse lists.
#include "check.h"
#include "gpu/vk/sim_turf_capacity.h"
using namespace mkwvk::sim_turf_capacity;

TEST_CASE("the mirror keeps forward lists at their start, reverse ones at their occupied end") {
    CHECK((mirror_span(200, 100, 8, false) == MirrorSpan{0, 0, 800}));
    CHECK((mirror_span(200, 100, 8, true) == MirrorSpan{800, 0, 800}));
    CHECK((mirror_span(50, 100, 8, true) == MirrorSpan{0, 400, 400}));
    CHECK((mirror_span(0, 100, 8, true) == MirrorSpan{}));
}

TEST_CASE("a target grows, is installed or dropped, and never shrinks") {
    Policy blades{143360, 1048576}, pool{138240, 786432};
    CHECK((blades.capacity() == 143360 && blades.target() == 143360));
    CHECK((pool.capacity() == 138240 && pool.target() == 138240));
    blades.reserve(90000);
    CHECK(blades.target() == blades.capacity());
    blades.reserve(196608);
    CHECK((blades.target() == 196608 && blades.capacity() == 143360));
    CHECK(pool.target() == 138240);
    blades.install_failed();
    CHECK((blades.target() == 143360 && blades.capacity() == 143360));
    blades.reserve(196608);
    blades.installed();
    CHECK(blades.capacity() == 196608);
    blades.reserve(0);
    CHECK(blades.target() == 196608);
    pool.reserve(UINT32_MAX);
    CHECK((pool.target() == 786432 && pool.capacity() == 138240));
    pool.installed();
    CHECK(pool.capacity() == 786432);
}

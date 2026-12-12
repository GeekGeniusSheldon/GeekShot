// ram_budget.h's plan: programs before the title, the shader modules kept and the pipeline cache's file read, each taken
// while it fits in the RAM less what the game and the system hold.
#include "check.h"
#include "gpu/vk/ram_budget.h"
using namespace mkwvk::ram_budget;

TEST_CASE("the RAM's room for the three choices") {
    auto all = [](const Plan& p) { return p.start && p.keep_modules && p.read_pcache; };
    CHECK(all(plan(0, 1400, true)));   // RAM not known: all three
    for (const uint32_t ram : {15832u, 16384u, 14766u, 12288u}) {   // 16 GB, a Steam Deck: none
        const Plan p = plan(ram, 1400, true);
        CHECK((!p.start && !p.keep_modules && !p.read_pcache));
    }
    CHECK(plan(16384, 1400, true, 900).start);   // a start measured small enough still fits
    CHECK((!plan(24576, 1400, true, 11700).start && plan(32768, 1400, true, 11700).start));
    CHECK_FALSE(plan(16384, 1400, true, 26000).start);
    const Plan p24 = plan(24576, 1400, true);
    CHECK((!p24.start && p24.keep_modules && p24.read_pcache && p24.room_mb == 24576 - kBaseMb));
    CHECK(plan(24576, 1400, true, 4608).start);
    const Plan first = plan(24576, 1400, true, 6000);   // a start that fits comes first
    CHECK((first.start && first.keep_modules == (24576 - kBaseMb - 6000 >= kModulesMb)));
    const Plan nm = plan(20480, 1400, false);   // no marker: never start
    CHECK((!nm.start && nm.keep_modules && nm.read_pcache));
    for (const uint32_t ram : {32768u, 31900u, 65536u}) CHECK(all(plan(ram, 1500, true)));
    CHECK(plan(15832, 200, true).read_pcache);   // a small file is read all the same
    Plan last = plan(8192, 1400, true), last_nm = plan(8192, 1400, false);
    for (uint32_t ram = 8448; ram <= 65536; ram += 256) {   // more RAM never takes start or (no marker) the modules away
        const Plan p = plan(ram, 1400, true), q = plan(ram, 1400, false);
        CHECK(p.start >= last.start);
        CHECK(q.keep_modules >= last_nm.keep_modules);
        last = p, last_nm = q;
    }
}

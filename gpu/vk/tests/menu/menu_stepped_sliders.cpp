// The Frame generation multiplier's top (framegen_rows.h fixed_top), and the rows that commit on release (Resolution, the
// multiplier) beside the Dynamic resolution toggle (system/graphics).
#include "check.h"
#include "mod_toml.h"
#include <tuple>
#include "gpu/vk/framegen_rows.h"

TEST_CASE("the multiplier's top: 8x, or DLSS FG's most + 1 while it caps it; the rows' kinds") {
    namespace fgr = mkwvk::framegen_rows;
    CHECK((fgr::fixed_top(0) == 8 && fgr::fixed_top(-1) == 8));
    CHECK(fgr::fixed_top(5) == 6);   // (RTX 50)
    CHECK(fgr::fixed_top(1) == 2);   // (RTX 40)
    CHECK(fgr::fixed_top(9) == 8);
    const std::string toml = read_repo_file("game/mods/graphics/mod.toml");
    for (auto [key, kind, commit] : {std::tuple{"dynamic_resolution", "\"toggle\"", ""}, std::tuple{"resolution", "\"choice\"", "true"},
                                     std::tuple{"frame_generation_multiplier", "\"slider\"", "true"}}) {
        CAPTURE(key);
        const std::string row = mod_setting(toml, key);
        REQUIRE(!row.empty());
        CHECK(toml_line(row, "type") == kind);
        if (*commit) CHECK(toml_line(row, "commitOnRelease") == commit);
    }
}

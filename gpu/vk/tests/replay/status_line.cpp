// The renderer's status line (status_line.h): its video-memory text and warning; and vk_replay.cpp's status_tick uses them, one
// line every 600 frames with DLSS's details in it, not a line of the upscalers' own.
#include "check.h"
#include "src_rules.h"
#include "gpu/vk/status_line.h"

#include <cstring>

TEST_CASE("the video-memory text, the warning past the allowance (once, again after dropping under), DLSS's advice") {
    namespace sl = mkwvk::status_line;
    constexpr uint64_t GB = 1ull << 30;
    char b[256];
    sl::vram_text(b, sizeof b, 7 * GB + GB / 10, 8 * GB, true);
    CHECK(std::string(b) == std::string("VRAM 7.1 of 8.0 GB"));
    sl::vram_text(b, sizeof b, 3 * GB, 0, false);
    CHECK(std::string(b) == std::string("VRAM 3.0 GB in the game's allocations (no budget from the driver)"));
    sl::vram_text(b, sizeof b, 3 * GB, 6 * GB, false);
    CHECK((std::strstr(b, "no budget") && !std::strstr(b, "of 6.0")));

    // the warning: once when the use passes the allowance, again only after a reading back under it
    bool over = false;
    CHECK((!sl::crossed(over, 7 * GB, 8 * GB) && !over));
    CHECK(!sl::crossed(over, 8 * GB, 8 * GB));
    CHECK((sl::crossed(over, 8 * GB + 1, 8 * GB) && over));
    CHECK((!sl::crossed(over, 9 * GB, 8 * GB) && over));
    CHECK((!sl::crossed(over, 7 * GB, 8 * GB) && !over));
    CHECK(sl::crossed(over, 9 * GB, 8 * GB));
    bool unknown = false;
    CHECK((!sl::crossed(unknown, 9 * GB, 0) && !unknown));

    sl::over_text(b, sizeof b, 8 * GB + 3 * GB / 10, 8 * GB, 1, true);
    CHECK(std::string(b) == std::string("vk: over the driver's video-memory allowance (8.3 of 8.0 GB): DLAA may stutter here; "
                                            "Quality or Balanced uses less"));
    sl::over_text(b, sizeof b, 8 * GB + 3 * GB / 10, 8 * GB, 1, false);
    CHECK(std::strstr(b, ": DLSS may stutter here; a lower Render resolution mode uses less"));
    sl::over_text(b, sizeof b, 8 * GB + 3 * GB / 10, 8 * GB, 0, false);
    CHECK(std::string(b) == std::string("vk: over the driver's video-memory allowance (8.3 of 8.0 GB)"));
}

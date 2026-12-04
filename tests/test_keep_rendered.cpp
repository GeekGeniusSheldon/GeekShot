// keep_rendered::presents (gpu/vk/keep_rendered.h): how long an unused texture the GPU drew is kept. tests/test_keep_rendered.py
#include "../gpu/vk/keep_rendered.h"

#include <cstdio>
#include <cstdlib>

static int failures = 0;
static void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        failures++;
    }
}

int main() {
    const uint64_t MB = 1ull << 20;
    const uint64_t allowed = 7244 * MB;   // (an 8 GB RX 7700S)
    using keep_rendered::presents;
    expect(presents(false, 0, 0) == 3600, "unknown use: a minute");
    expect(presents(true, 3000 * MB, allowed) == 3600, "far from the limit: a minute");
    expect(presents(true, allowed / 100 * 96, allowed) == 3600, "under 97%: a minute");
    expect(presents(true, allowed / 100 * 97, allowed) == 600, "at 97%: 600");
    expect(presents(true, allowed, allowed) == 600, "AMD's report clamped at what it allows: 600");
    expect(presents(true, allowed + 600 * MB, allowed) == 600, "past it: 600");
    // (age: the presents unused, more under 60 fps; 120 presents at least, whatever the age)
    using keep_rendered::keeps;
    expect(keeps(3599, 3599, 3600) && !keeps(3600, 3600, 3600), "60 fps or more: as counted");
    expect(!keeps(210, 3600, 3600), "a minute at 3.5 fps: 210 presents, not 3600 (17 minutes)");
    expect(keeps(119, 2000, 600) && !keeps(120, 2057, 600), "ten seconds at 3.5 fps: the 120-present floor, not 35");
    expect(keeps(59, 1000, 60) && !keeps(60, 1000, 60), "the floor is never more than the wait itself");
    if (failures) return EXIT_FAILURE;
    std::printf("keep rendered: all checks passed\n");
    return EXIT_SUCCESS;
}

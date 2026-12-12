// RX_VK_READBACK_LATE's rules (readback_late.h) and vk_replay.cpp's readback_late_wanted (cut; a process each, as it reads
// the switch once): unset, the culling camera block's 0x3980 bytes read late, on a handheld the newest submission's too;
// =0 none; `newest` and hex sizes over it. And invalidate asks the rule before its wait; the by-range log only with its switch.
#include "self_run.h"
#include "source_text.h"
#include "gpu/vk/readback_late.h"
static void logf(const char*, ...) {}
static struct { struct { bool readback_late_newest; } policy; } dev;
#include "cut/readback_late_wanted.inc"

static int run_case(const char* c) {   // "<handheld> <size hex> <newest>"
    int handheld = 0, newest = 0;
    char size[32];
    if (std::sscanf(c, "%d %31s %d", &handheld, size, &newest) != 3) return 2;
    dev.policy.readback_late_newest = handheld;
    std::printf("%d", readback_late_wanted(std::strtoull(size, nullptr, 16), newest != 0) ? 1 : 0);
    return 0;
}

TEST_CASE("the rules") {
    using namespace readback_late;
    const Rules none = parse(nullptr), empty = parse("");
    CHECK((!none.any() && !empty.any() && !wanted(none, 0x3980, true) && !wanted(empty, 0x3980, true)));
    const Rules newest = parse("newest");
    CHECK((newest.any() && newest.newest && newest.sizes.empty()));
    CHECK((wanted(newest, 64, true) && wanted(newest, 0x3980, true) && !wanted(newest, 64, false) && !wanted(newest, 0x3980, false)));
    const Rules size = parse("3980");   // (hex)
    CHECK((size.any() && !size.newest && size.sizes == std::vector<uint64_t>{0x3980}));
    CHECK((wanted(size, 0x3980, false) && wanted(size, 0x3980, true)));
    CHECK((!wanted(size, 0x3981, true) && !wanted(size, 0x397f, true) && !wanted(size, 3980, true)));
    const Rules both = parse("newest,3980,c0");
    CHECK((both.newest && both.sizes.size() == 2 && both.sizes[1] == 0xc0));
    CHECK((wanted(both, 0x40, true) && wanted(both, 0xc0, false) && !wanted(both, 0x40, false)));
    CHECK((!parse("0").any() && !parse("off,,x").any()));
    Rules unset;
    unset.sizes = default_sizes();
    CHECK((unset.any() && !unset.newest && unset.sizes == std::vector<uint64_t>{0x3980}));
    CHECK((wanted(unset, 0x3980, false) && !wanted(unset, 0x3981, true) && !wanted(unset, 0x8b040, true) && !wanted(unset, 64, true)));
}

TEST_CASE("readback_late_wanted as the renderer reads the switch") {
    const struct { const char* value; const char* args; const char* want; } cases[] = {   // (the switch; handheld size newest)
        {nullptr, "0 3980 0", "1"}, {nullptr, "0 3980 1", "1"}, {nullptr, "0 8b040 1", "0"}, {nullptr, "0 40 1", "0"},
        {"", "0 3980 0", "1"}, {"", "0 40 1", "0"},
        {nullptr, "1 3980 0", "1"}, {nullptr, "1 8b040 1", "1"}, {nullptr, "1 40 1", "1"}, {nullptr, "1 40 0", "0"}, {"", "1 40 1", "1"},
        {"0", "0 3980 0", "0"}, {"0", "0 3980 1", "0"}, {"0", "1 40 1", "0"}, {"newest", "0 3980 0", "0"}, {"newest", "0 40 1", "1"},
        {"c0", "0 c0 0", "1"}, {"c0", "0 3980 1", "0"}, {"c0", "1 40 1", "0"}};
    for (const auto& c : cases) {
        const std::string what = std::string(c.value ? c.value : "(unset)") + " " + c.args;
        INFO(what);
        ScopedEnv e("RX_VK_READBACK_LATE", c.value);
        const SelfRun r = run_self(c.args);
        CHECK((r.status == 0 && r.out == c.want));
    }
}

LS_SELF_MAIN(run_case)

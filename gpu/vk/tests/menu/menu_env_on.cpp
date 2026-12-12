// A Debug row read before the menu loads (vk_draw.cpp switch_env_on, desc_reuse_level, sampler_cache_on; cut): the
// start's value, a switch over it, and the rows changed in play. The start's snapshot is read once: a process a case.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include "gpu/vk/compat/longshot_env.h"
using DWORD = unsigned long;
// (the start's snapshot, settings/settings_apply.h settings_start: the case's values)
struct LsSettings { int descriptor_reuse, sampler_cache; };
static const LsSettings& settings_start() {
    static const LsSettings s{atoi(getenv("TEST_DESC_REUSE")), atoi(getenv("TEST_SAMPLER_CACHE"))};
    return s;
}
static void logf(const char*, ...) {}
#include "cut/menu_env_on.inc"

static int fixture_main(int argc, char **argv) {
    if (argc != 3) return 2;
    const int reuse = desc_reuse_level();
    const bool sampler = sampler_cache_on();
    if (reuse != atoi(argv[1]) || sampler != (atoi(argv[2]) != 0)) {
        fprintf(stderr, "FAIL: descriptor reuse level %d (want %s), sampler_cache %d (want %s)\n", reuse, argv[1], sampler, argv[2]);
        return 1;
    }
    // (the menu loaded, then each row changed in play: RX_VK_DESC_REUSE holds the level, the rows' values apply otherwise)
    const bool held = getenv("RX_VK_DESC_REUSE") != nullptr;
    for (const int on : {0, 1, 0}) {
        debug_rows_apply(on, !on);
        const int want = held ? reuse : on ? 2 : 1;
        if (desc_reuse_level() != want || sampler_cache_on() != !on) {
            fprintf(stderr, "FAIL: in play, rows %d/%d: level %d (want %d), sampler_cache %d\n", on, !on, desc_reuse_level(), want,
                    sampler_cache_on());
            return 1;
        }
    }
    return 0;
}

static int run_case(const char* want) {   // ("level sampler")
    std::string a = want, b = a.substr(a.find(',') + 1);
    a = a.substr(0, a.find(','));
    char exe[] = "x";
    char* argv[] = {exe, a.data(), b.data()};
    return fixture_main(3, argv);
}

TEST_CASE("the start's Descriptor reuse and Sampler cache; RX_VK_DESC_REUSE over them, and never; both rows in play") {
    ScopedEnv a("RX_VK_DESC_REUSE", nullptr), b("RX_VK_SAMPLER_CACHE", nullptr);
    const struct { const char *reuse, *sampler, *env, *want; } cases[] = {
        {"1", "0", nullptr, "2,0"}, {"0", "1", nullptr, "1,1"}, {"1", "1", nullptr, "2,1"}, {"0", "0", "1", "2,0"},
        {"1", "0", "0", "1,0"}, {"1", "0", "off", "1,0"}, {"0", "0", "never", "0,0"}, {"1", "0", "never", "0,0"}};
    for (const auto& c : cases) {
        CAPTURE(c.reuse); CAPTURE(c.sampler); CAPTURE(c.env);
        ScopedEnv r("TEST_DESC_REUSE", c.reuse), s("TEST_SAMPLER_CACHE", c.sampler), e("RX_VK_DESC_REUSE", c.env);
        const SelfRun run = run_self(c.want);
        CHECK_MESSAGE(run.status == 0, run.out);
    }
}

LS_SELF_MAIN(run_case)

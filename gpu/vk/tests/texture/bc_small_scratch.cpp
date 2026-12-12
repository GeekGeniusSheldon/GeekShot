// ASTC levels of 1024 or less re-encode to BC eight layers a run, through a small scratch of their own (#1720, #1843):
// bc_small_layers() is 8 only where runs of 8 were seen clean (device_policy.h bc_small_runs: RADV, NVIDIA's, AMD's
// Windows driver; #2006, #2015, #2107, #2110), 1 elsewhere, RX_VK_BC_SMALL_LAYERS over both; RX_VK_BC_LEVELS=0 turns the
// level groups off. Both read their switch once: each case runs in a process of its own. Then the wiring.
#include "self_run.h"

#include "std_all.h"

constexpr uint32_t kBcLayers = 8;
struct Policy { bool bc_small_runs = false; };
static struct Dev { Policy policy; } dev;   // (device_policy.h's field, as create_device fills it)
// (the bc_small_layers setting as the game sets it from RX_VK_BC_SMALL_LAYERS: its whole number, 0 Auto)
static struct { int bc_small_layers = 0; } settings;
static const auto& settings_start() {
    settings.bc_small_layers = std::getenv("RX_VK_BC_SMALL_LAYERS") ? std::atoi(std::getenv("RX_VK_BC_SMALL_LAYERS")) : 0;
    return settings;
}
#include "cut/tex_bc_small_layers.inc"

// (case "1": a driver whose runs of 8 were seen clean; "0": any other)
static int run_case(const char* runs) {
    dev.policy.bc_small_runs = runs[0] == '1';
    std::printf("%u %d\n", bc_small_layers(), (int)bc_levels_on());
    return 0;
}
LS_SELF_MAIN(run_case)

namespace {
std::string field(const std::string& out, int at) {
    size_t from = 0;
    for (int i = 0; i < at; i++) from = out.find(' ', from) + 1;
    return out.substr(from, out.find_first_of(" \n", from) - from);
}
}  // namespace

TEST_CASE("a small level's run: 8 layers on the drivers seen clean, 1 on others, RX_VK_BC_SMALL_LAYERS over both") {
    const struct { const char* runs; const char* value; const char* want; } cases[] = {
        {"1", nullptr, "8"}, {"0", nullptr, "1"}, {"1", "1", "1"}, {"1", "4", "4"}, {"1", "99", "8"},
        {"1", "0", "8"}, {"0", "8", "8"}, {"0", "4", "4"}, {"0", "1", "1"}};
    for (const auto& c : cases) {
        ScopedEnv e("RX_VK_BC_SMALL_LAYERS", c.value), l("RX_VK_BC_LEVELS", nullptr);
        CAPTURE(c.runs);
        CAPTURE(c.value ? c.value : "(unset)");
        const SelfRun r = run_self(c.runs);
        REQUIRE(r.status == 0);
        CHECK(field(r.out, 0) == c.want);
    }
}

TEST_CASE("the level groups are on unless RX_VK_BC_LEVELS=0") {
    const struct { const char* value; const char* want; } cases[] = {{nullptr, "1"}, {"1", "1"}, {"0", "0"}};
    for (const auto& c : cases) {
        ScopedEnv e("RX_VK_BC_LEVELS", c.value), s("RX_VK_BC_SMALL_LAYERS", nullptr);
        CAPTURE(c.value ? c.value : "(unset)");
        const SelfRun r = run_self("1");
        REQUIRE(r.status == 0);
        CHECK(field(r.out, 1) == c.want);
    }
}

#include "source_text.h"

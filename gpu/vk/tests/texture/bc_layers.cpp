// The BC3 scratch has the layers a run uses, not more (vk_texture.cpp bc_layers, cut): RX_VK_BC_LAYERS (the bc_layers
// setting) is a run's layers, 1 to 8, the scratch and its output buffer sized for them (20 MB at one layer, 160 at 8).
// bc_layers reads the setting once: each value runs in a process of its own.
#include "self_run.h"

#include "std_all.h"

constexpr uint32_t kBcDim = 2048, kBcLayers = 8;
// (the bc_layers setting as the game sets it from RX_VK_BC_LAYERS: its whole number, 0 Auto)
static struct { int bc_layers = 0; } settings;
static const auto& settings_start() {
    settings.bc_layers = std::getenv("RX_VK_BC_LAYERS") ? std::atoi(std::getenv("RX_VK_BC_LAYERS")) : 0;
    return settings;
}
#include "cut/tex_bc_layers.inc"

static int run_case(const char*) {
    const uint32_t n = bc_layers();
    const uint64_t image = (uint64_t)kBcDim * kBcDim * 4 * n, out = (uint64_t)(kBcDim / 4) * (kBcDim / 4) * n * 16;
    std::printf("%u %llu\n", n, (unsigned long long)((image + out) >> 20));
    return 0;
}
LS_SELF_MAIN(run_case)

TEST_CASE("a run's layers, and the scratch's megabytes, by RX_VK_BC_LAYERS") {
    const struct { const char* value; const char* want; } cases[] = {
        {nullptr, "1 20"}, {"1", "1 20"}, {"4", "4 80"}, {"8", "8 160"}, {"99", "8 160"}, {"0", "1 20"}};
    for (const auto& c : cases) {
        ScopedEnv e("RX_VK_BC_LAYERS", c.value);
        const SelfRun r = run_self("layers");
        CAPTURE(c.value ? c.value : "(unset)");
        REQUIRE(r.status == 0);
        CHECK(r.out.substr(0, r.out.find('\n')) == c.want);
    }
}

#include "source_text.h"

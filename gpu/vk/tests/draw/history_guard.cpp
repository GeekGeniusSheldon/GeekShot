// A mod's history blend (gfx.programs.blendHistory) runs once after its program's draw, never while armed, and only for the
// program a hook names (vk_draw.cpp's HistoryGuard); history_blend ends the pass first and keeps its state under its lock.
#include "check.h"
#include "gpu/vk/program_hooks.h"
using VkCommandBuffer = uint64_t;
constexpr VkCommandBuffer VK_NULL_HANDLE = 0;
struct Texture {};
static std::shared_ptr<const program_hooks::Table> now;
static const program_hooks::Table* program_hooks_now() { return now.get(); }
static std::vector<int> events;
static float want_weight = 0;
static void history_blend(VkCommandBuffer cmd, Texture* tex, uint32_t level, uint32_t layer, const program_hooks::History& hk) {
    CHECK((cmd == 1 && tex && level == 2 && layer == 3 && hk.weight == want_weight && hk.channels == 6));
    events.push_back(2);
}
static void production_draw(uint64_t key, int targets) {
    struct { uint64_t key; } p{key};
    Texture texture;
    struct { int n; Texture* color[1]; uint32_t color_level[1], color_layer[1]; } at{targets, {&texture}, {2}, {3}};
    VkCommandBuffer cmd = 1;
#include "cut/history_guard.inc"
    CHECK(events.empty());
    events.push_back(1);
}
static void run(uint64_t key, int targets, float weight, std::vector<int> expected) {
    events.clear();
    want_weight = weight;
    std::vector<GameProgramHook> hooks;
    if (weight > 0) {
        GameProgramHook h{};
        h.kind = GAME_HOOK_HISTORY, h.program = 0x77, h.history_weight = weight, h.history_channels = 6;
        hooks.push_back(h);
    }
    const GameProgramHookList l{1, (uint32_t)hooks.size(), hooks.data()};
    now = program_hooks::take(&l);
    production_draw(key, targets);
    CHECK(events == expected);
}

TEST_CASE("the blend once after its program's draw") {
    run(0x77, 1, .85f, {1, 2});
    run(0x77, 1, 0, {1});
    run(0x77, 0, .85f, {1});
    run(0x78, 1, .85f, {1});
    now.reset();
    events.clear();
    production_draw(0x77, 1);
    CHECK(events == std::vector<int>{1});
}

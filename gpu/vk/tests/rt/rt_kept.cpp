// The ray tracing scene's rules for kept bottom levels: a model the game no longer draws let go (rt_remember.h), a skinned
// one refit in place (rt_refit.h), and the static shadow casters let go past a loading screen into an area with no batch.
#include "check.h"
#include "src_rules.h"
#include "gpu/vk/rt_refit.h"
#include "gpu/vk/rt_remember.h"

#include "cut/rt_statics_orphaned.inc"

namespace rt = mkwvk::rt;

TEST_CASE("a kept model goes only when in the camera's view and undrawn for 30 frames") {
    const float vp[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, -1, 0};   // (at the origin, looking down -z)
    const struct { float at[3]; bool in; } cases[] = {
        {{0, 0, -10}, true}, {{0, 0, 10}, false}, {{-20, 0, -10}, false}, {{-9.5f, 0, -10}, false},
        {{-8.5f, 0, -10}, true}, {{0, 0, -0.05f}, false}, {{0, 9.5f, -10}, false}};
    for (const auto& c : cases) CHECK(rt::in_view(vp, c.at) == c.in);
    const float edge[3] = {-9.5f, 0, -10};
    CHECK(rt::in_view(vp, edge, 1.0f));
    CHECK(rt::kUnseen == 30);
    src_has_all(read_repo_file("gpu/vk/vk_rt_scene.cpp"),
                {"#include \"rt_remember.h\"", "if (!gone && S.cam.valid && frame - r.seen > rt::kUnseen)",
                 "gone = rt::in_view(S.cam.vp, at);", "S.st_remembered_unseen++", "let go: in the view and not drawn"});
}

TEST_CASE("a skinned bottom level is refit only for the same triangles, between full builds") {
    namespace refit = rt::refit;
    const refit::Shape shape{1200, 799, 0x10000, 1};
    const refit::Held held{true, true, shape, 100};
    CHECK(refit::may_update(held, shape, false, false, 101));
    CHECK(refit::may_update(held, shape, false, false, 100 + refit::kFullEvery - 1));
    CHECK(!refit::may_update(held, shape, false, false, 100 + refit::kFullEvery));
    CHECK(!refit::may_update(held, shape, false, false, 101, false));
    CHECK(!refit::may_update({false, true, shape, 100}, shape, false, false, 101));
    CHECK(!refit::may_update({true, false, shape, 100}, shape, false, false, 101));
    CHECK(!refit::may_update(held, shape, true, false, 101));
    CHECK(!refit::may_update(held, shape, false, true, 101));
    CHECK(!refit::may_update(held, shape, false, false, 99));
    for (int k = 0; k < 4; k++) {
        refit::Shape other = shape;
        if (k == 0) other.prims = 1199;
        if (k == 1) other.max_vertex = 800;
        if (k == 2) other.index = 0x20000;
        if (k == 3) other.index_type = 2;
        CAPTURE(k);
        CHECK(!refit::may_update(held, other, false, false, 101));
    }
    const std::string scene = read_repo_file("gpu/vk/vk_rt_scene.cpp");
    CHECK(src_count(scene, "VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR") == 1);
    CHECK(src_count(scene, "VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR") == 1);
    src_has_all(repo_block("gpu/vk/vk_rt_scene.cpp", "void drop_blas("), {"b.updatable = false;"});
}

TEST_CASE("the static casters go past a loading screen into an area that draws no batch") {
    const struct { uint64_t frame, gap_at, gap_from, static_frame, gap_stale, statics; bool go; } cases[] = {
        {7454 + kStaticWait, 7454, 7347, 7300, 1528, 58, true},    // (the Market's walk, the wait over)
        {7454 + kStaticWait - 1, 7454, 7347, 7300, 1528, 58, false},
        {9000, 8000, 7990, 7000, 0, 1586, false},                  // (a pause that wrote nothing)
        {7500, 7400, 7347, 7420, 1528, 1600, false},               // (a batch during the loading screen)
        {7600, 7454, 7347, 7500, 1528, 1600, false},               // (a batch after it)
        {7600, 7454, 7347, 7300, 1528, 0, false},                  // (nothing left)
        {100, 0, 0, 0, 0, 0, false}};
    for (const auto& c : cases) {
        CAPTURE(c.frame);
        CHECK(statics_orphaned(c.frame, c.gap_at, c.gap_from, c.static_frame, c.gap_stale, c.statics) == c.go);
    }
    const std::string scene = read_repo_file("gpu/vk/vk_rt_scene.cpp");
    const std::string begin = src_block(scene, "void begin_frame(State& S, uint64_t frame) {");
    src_has_all(begin, {"S.gap_from = S.scene_frame", "S.gap_at = frame", "S.gap_stale = 0"});
    src_has_all(scene, {"S.gap_stale += before_gap;"});
    src_in_order(scene, {"if (statics_orphaned(S.frame, S.gap_at, S.gap_from, S.static_frame, S.gap_stale,", "let_statics_go(S);",
                         "if (!S.statics_gone.empty()) {"});
    CHECK(src_count(scene, "let_statics_go(S);") >= 2);
}

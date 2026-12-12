// gpu/vk/fx_list.h against game/game.h: only GAME_PASS_SHADER passes become effects, in the list's order, each at its
// own point (OUTPUT before the HUD), switch, params and SPIR-V copied; no SPIR-V, an unknown point or too large a block
// kept with the reason it stops; the cap; an output effect's passes taken together with their images, inputs and fills.
#include "check.h"
#include "gpu/vk/fx_list.h"
#include "gpu/vk/fx_spirv.h"
#include "std_all.h"
TEST_CASE("the game side's shader passes as the renderer's effects (fx_list.h)") {
    static const uint32_t spirv[3] = {0x07230203u, 0x00010000u, 7u};
    static const uint8_t block[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    static uint8_t big[200];
    GamePass p[7] = {};
    p[0].id = 1, p[0].kind = 1, p[0].point = GAME_PASS_OUTPUT, p[0].owner = "system/old";   // (a kind that is no effect)
    p[1].id = 10, p[1].kind = GAME_PASS_SHADER, p[1].point = GAME_PASS_BEFORE_UPSCALE, p[1].spirv = spirv, p[1].spirv_words = 3;
    p[1].block = block, p[1].block_len = 8, p[1].enabled = 1, p[1].revision = 4, p[1].owner = "local/sepia";
    p[2].id = 11, p[2].kind = GAME_PASS_SHADER, p[2].point = GAME_PASS_OUTPUT, p[2].spirv = spirv, p[2].spirv_words = 3;
    p[2].enabled = 0, p[2].owner = "local/sepia";
    p[3].id = 12, p[3].kind = GAME_PASS_SHADER, p[3].point = GAME_PASS_AFTER_UPSCALE, p[3].owner = "local/none";
    p[4].id = 13, p[4].kind = GAME_PASS_SHADER, p[4].point = 9, p[4].spirv = spirv, p[4].spirv_words = 3, p[4].owner = "x/y";
    p[5].id = 14, p[5].kind = GAME_PASS_SHADER, p[5].point = GAME_PASS_AFTER_UPSCALE, p[5].spirv = spirv, p[5].spirv_words = 3;
    p[5].block = big, p[5].block_len = sizeof big, p[5].owner = "x/big";
    p[6].id = 15, p[6].kind = GAME_PASS_SHADER, p[6].point = GAME_PASS_AFTER_UPSCALE, p[6].spirv = spirv, p[6].spirv_words = 3;
    p[6].owner = "x/huge";
    GamePassList l{3, 7, p};
    // (one larger than a shader may be: the renderer's cap given as 2 words here)
    std::vector<fx_list::Taken> t = fx_list::take(&l, 3);
    REQUIRE(t.size() == 6);   // (a pass of another kind is not an effect)
    CHECK((t[0].e.id == 10 && t[0].e.point == MKWVK_FX_BEFORE_UPSCALE && t[0].e.on == 1 && t[0].e.revision == 4));
    CHECK((t[0].e.push_bytes == 8 && !std::memcmp(t[0].e.params, block, 8) && !std::strcmp(t[0].e.mod, "local/sepia")));
    CHECK((!t[0].why && t[0].words.size() == 3 && t[0].words[0] == 0x07230203u && t[0].words.data() != spirv));
    CHECK((t[1].e.point == MKWVK_FX_BEFORE_HUD && t[1].e.on == 0 && !t[1].why));   // (OUTPUT: before the HUD; switched off)
    CHECK((t[2].why && std::strstr(t[2].why, "no SPIR-V") && t[2].words.empty()));
    CHECK((t[3].why && std::strstr(t[3].why, "point")));
    CHECK((t[4].why && std::strstr(t[4].why, "128 bytes") && t[4].e.push_bytes == 0));
    std::vector<fx_list::Taken> small = fx_list::take(&l, 2);
    REQUIRE(!small.empty());
    CHECK((small[0].why && std::strstr(small[0].why, "larger than a shader may be")));
    CHECK((fx_list::point_of(GAME_PASS_AFTER_UPSCALE) == MKWVK_FX_AFTER_UPSCALE && fx_list::point_of(7) == -1));
    CHECK((fx_list::any_shader(&l) && !fx_list::any_shader(nullptr)));
    GamePassList other{1, 1, p};
    CHECK((!fx_list::any_shader(&other) && fx_list::take(&other, 3).empty()));
    // (an output effect: its passes listed together under its id, each with its images; one listed apart refused)
    GameOutStep raster{}, tube{};
    raster.size = GAME_OUT_SIZE_LINES, raster.lines = 240, raster.max_scale = 0.5f, raster.format = GAME_OUT_RGBA8;
    raster.ninputs = 1, raster.inputs[0].from = GAME_OUT_FROM_PICTURE;
    raster.nfills = 1, raster.fills[0] = {GAME_FILL_OUTPUT_SIZE, 0};
    tube.ninputs = 2, tube.inputs[0] = {GAME_OUT_FROM_PREVIOUS, 0, 1, 1}, tube.inputs[1] = {GAME_OUT_FROM_STEP, 0, 0, 0};
    static const uint8_t fx_block[16] = {};
    GamePass q[3] = {};
    for (int k = 0; k < 2; k++) {
        q[k].id = 40, q[k].kind = GAME_PASS_OUTPUT_FX, q[k].point = GAME_PASS_PRESENT, q[k].spirv = spirv, q[k].spirv_words = 3;
        q[k].enabled = 1, q[k].owner = "system/crt", q[k].step = (uint32_t)k, q[k].steps = 2, q[k].hdr = 1;
        q[k].when = GAME_OUT_NO_WORLD, q[k].block = fx_block, q[k].block_len = 16, q[k].out = k ? &tube : &raster;
    }
    q[2] = p[1];
    GamePassList fx{5, 3, q};
    CHECK(fx_list::any_shader(&fx));
    std::vector<fx_list::Taken> o = fx_list::take(&fx, 3);
    REQUIRE(o.size() == 2);
    CHECK((o.size() == 2 && o[0].e.id == 40 && o[0].e.point == MKWVK_FX_OUTPUT && !o[0].why && o[0].steps.size() == 2));
    CHECK((o[0].hdr == 1 && o[0].when == GAME_OUT_NO_WORLD && o[0].words.empty() && o[1].e.id == 10));
    CHECK((o[0].steps[0].out.lines == 240 && o[0].steps[1].out.ninputs == 2 && o[0].steps[1].words.size() == 3));
    CHECK((o[0].steps[0].push_bytes == 16 && o[0].steps[0].words.data() != spirv));
    q[1].step = 0;   // (its second pass not where it belongs)
    o = fx_list::take(&fx, 3);
    REQUIRE(!o.empty());
    REQUIRE(o.size() == 3);
    CHECK((o.size() == 3 && o[0].why && std::strstr(o[0].why, "listed together") && o[0].steps.empty()));
    q[1].step = 1, tube.inputs[1].step = 1;   // (a pass that samples itself)
    o = fx_list::take(&fx, 3);
    REQUIRE(!o.empty());
    CHECK((o[0].why && std::strstr(o[0].why, "not before it")));
    tube.inputs[1].step = 0, raster.fills[0].offset = 14;   // (a fill past its block)
    o = fx_list::take(&fx, 3);
    REQUIRE(!o.empty());
    CHECK((o[0].why && std::strstr(o[0].why, "outside its block")));
    // (the sizes: lines capped at half the output, as wide as its aspect; the last pass the output's)
    raster.fills[0].offset = 0;
    CHECK((fx_list::step_size(raster, false, 1920, 1080).w == 427 && fx_list::step_size(raster, false, 1920, 1080).h == 240));
    CHECK(fx_list::step_size(raster, true, 1920, 1080).h == 1080);
    // (the cap: MKWVK_FX_MAX effects of every mod together)
    std::vector<GamePass> many(MKWVK_FX_MAX + 5, p[1]);
    for (size_t i = 0; i < many.size(); i++) many[i].id = 100 + i;
    GamePassList lots{4, (uint32_t)many.size(), many.data()};
    CHECK(fx_list::take(&lots, FX_SPIRV_MAX_WORDS).size() == (size_t)MKWVK_FX_MAX);
    // (the states the renderer reports are game_post_report's)
    static_assert((int)MKWVK_FX_WAITING == (int)GAME_PASS_WAITING && (int)MKWVK_FX_RUNNING == (int)GAME_PASS_RUNNING &&
                  (int)MKWVK_FX_STOPPED == (int)GAME_PASS_STOPPED && (int)MKWVK_FX_UNSUPPORTED == (int)GAME_PASS_UNSUPPORTED,
                  "the states");
    static_assert((int)MKWVK_FX_PARAM_BYTES == (int)FX_PARAM_BYTES, "the params block");
}

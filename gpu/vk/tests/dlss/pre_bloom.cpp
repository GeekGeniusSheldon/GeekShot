// NVIDIA DLAA before the game's bloom and tone map (gpu/vk/pre_bloom.h): the place learned from the frame before (the
// first reader of the scene after its last draw), played on the Market frame's passes and the cases around them. Also the
// renderer's use of it (vk_draw.cpp, vk_temporal.cpp, vk_dlss.cpp) and its row in the graphics mod.
#include "check.h"
#include "gpu/vk/pre_bloom.h"
#include "gpu/vk/upscaler_rows.h"
#include "std_all.h"
namespace pb = mkwvk::pre_bloom;

// One pass of a frame, as vk_temporal.cpp temporal_pre_bloom sees it: a draw into the scene ('D') or one that reads it ('R',
// with its program)
struct Pass {
    char kind;
    uint64_t key;
};

// The Market's frame (DLAA at 5120x2160; RX_VK_DUMP of main 7887c497, steps 240 to 295): scene draws, the game's copies of
// the scene at a quarter and at half the size, more scene draws (the shadowed transparents, the particles), a second half-size
// copy, a quarter-size one, the last scene draws, then the bloom's first draw (to an eighth of the size), and the scene
// mapping draw (the scene with the bloom through the tone curve)
constexpr uint64_t kQuarterCopy = 0xb7914ae65792d0c8ull, kHalfCopy = 0xed4819446f84dcb4ull, kQuarter2 = 0x1b464cb9d32aaae5ull;
constexpr uint64_t kBloom = 0x95937683d9f74e95ull, kMapping = 0xab3681946f93594aull;
static const std::vector<Pass> kMarket = {
    {'D', 0}, {'D', 0}, {'D', 0},
    {'R', kQuarterCopy}, {'R', kHalfCopy},
    {'D', 0}, {'D', 0},
    {'R', kHalfCopy},
    {'D', 0},
    {'R', kQuarter2},
    {'D', 0}, {'D', 0}, {'D', 0},
    {'R', kBloom},
    {'R', kMapping},
};

// Draws one frame's passes with the trigger t: where DLAA ran (-1: nowhere), and the frame for learn()
static int play(const std::vector<Pass>& passes, const pb::Trigger& t, pb::Frame& f) {
    f = {};
    int ran = -1;
    for (size_t i = 0; i < passes.size(); i++) {
        if (passes[i].kind == 'D') f.scene_draw();
        else if (f.sampler(passes[i].key, t)) ran = (int)i;
    }
    return ran;
}

TEST_CASE("DLAA before the bloom: where in the frame it runs") {
    pb::Frame f;
    CHECK_MESSAGE((play(kMarket, {}, f) == -1), "first frame: nowhere");
    const pb::Trigger t = pb::learn(f);
    CHECK_MESSAGE((t.valid), "learned");
    CHECK_MESSAGE((t.key == kBloom), "the bloom's first draw");
    CHECK_MESSAGE((t.place == 4), "its place: the fifth reader");
    CHECK_MESSAGE((f.samplers == 6), "six readers");
    CHECK_MESSAGE((play(kMarket, t, f) == 13), "next frame: before the bloom");
    CHECK_MESSAGE((!f.late), "no late draw");
    CHECK_MESSAGE((pb::learn(f) == t), "the same place again");
    {
        const pb::Trigger first{kQuarterCopy, 0, true};
        CHECK_MESSAGE((play(kMarket, first, f) == 3), "a copy's place: DLAA runs there");
        CHECK_MESSAGE((f.late), "the draws after it: late");
        CHECK_MESSAGE((!pb::learn(f).valid), "late teaches nothing");
    }
    {
        std::vector<Pass> other = kMarket;
        other[13].key = kHalfCopy;
        CHECK_MESSAGE((play(other, t, f) == -1), "another program at the place: nowhere");
        CHECK_MESSAGE((pb::learn(f).key == kHalfCopy && pb::learn(f).place == 4), "it teaches that one");
    }
    {
        std::vector<Pass> more = kMarket;
        more.insert(more.begin() + 9, Pass{'R', kHalfCopy});
        CHECK_MESSAGE((play(more, t, f) == -1), "one reader more: nowhere");
        const pb::Trigger m = pb::learn(f);
        CHECK_MESSAGE((m.valid && m.key == kBloom && m.place == 5), "learned there");
        CHECK_MESSAGE((play(more, m, f) == 14), "then before the bloom");
    }
    {
        const std::vector<Pass> none = {{'D', 0}, {'R', kQuarterCopy}, {'D', 0}};
        CHECK_MESSAGE((play(none, t, f) == -1), "none: nowhere");
        CHECK_MESSAGE((!pb::learn(f).valid), "none: nothing learned");
        const std::vector<Pass> empty = {};
        CHECK_MESSAGE((play(empty, t, f) == -1 && !pb::learn(f).valid), "an empty frame: nothing learned");
    }
    {
        pb::Frame g;
        const pb::Trigger at0{kBloom, 0, true};
        g.scene_draw();
        CHECK_MESSAGE((g.sampler(kBloom, at0)), "fires");
        CHECK_MESSAGE((!g.sampler(kBloom, at0) && !g.sampler(kBloom, at0)), "then not again");
        CHECK_MESSAGE((g.ran && g.ran_at == 0), "ran at 0");
    }
    {
        pb::Frame g;
        for (uint32_t i = 0; i < pb::kSamplers + 4; i++) (void)g.sampler(i + 1, {});
        g.scene_draw();
        (void)g.sampler(0x77, {});
        CHECK_MESSAGE((!pb::learn(g).valid), "past the list: nothing learned");
        pb::Frame h;
        for (uint32_t i = 0; i < pb::kSamplers - 1; i++) (void)h.sampler(i + 1, {});
        h.scene_draw();
        (void)h.sampler(0x77, {});
        const pb::Trigger last = pb::learn(h);
        CHECK_MESSAGE((last.valid && last.key == 0x77 && last.place == pb::kSamplers - 1), "the list's last place: learned");
    }
    // ---- the menu's DLAA before the bloom row (upscaler_rows.h): changeable at DLAA alone (DLSS's other modes draw the
    // scene smaller than DLSS's picture) ----
    {
        namespace ur = mkwvk::upscaler_rows;
        CHECK_MESSAGE((!ur::pre_bloom_fixed(ur::DLSS, true)), "changeable: fixed 100% DLSS (DLAA)");
        CHECK_MESSAGE((ur::pre_bloom_fixed(ur::DLSS, false)), "fixed: DLSS below Native");
        CHECK_MESSAGE((ur::pre_bloom_fixed(ur::FSR4, true)), "fixed: non-DLSS at 100%");
    }
}

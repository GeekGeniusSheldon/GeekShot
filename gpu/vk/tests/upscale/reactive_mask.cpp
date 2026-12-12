// The temporal upscalers' reactive mask: which scene draws are transparent and when the scene is copied before them
// (reactive_policy.h); vk_draw.cpp copies outside a pass for the jittered scene only; FSR, GSR 2 and DLSS take the mask
// and run without one. SPV: reactive_mask_comp_spv.h is made from the shader as it is (glslangValidator).
#include "check.h"
#include "source_text.h"
#include <regex>
#include "gpu/vk/reactive_policy.h"
namespace rp = mkwvk::reactive_policy;
#ifndef SPV
TEST_CASE("which draws, and one copy before each transparent run") {
    CHECK(rp::classify(false, false, true, true) == rp::kNothing);   // (colour written, blend, depth test, depth write)
    CHECK(rp::classify(false, true, true, false) == rp::kNothing);
    for (bool test : {true, false}) CHECK(rp::classify(true, false, test, false) == rp::kOpaque);
    CHECK(rp::classify(true, false, true, true) == rp::kOpaque);
    CHECK(rp::classify(true, true, true, false) == rp::kTransparent);
    CHECK(rp::classify(true, true, true, true) == rp::kNothing);     // has a depth to follow
    CHECK(rp::classify(true, true, false, false) == rp::kNothing);   // over the whole scene
    const uint64_t scene = 0x1000, other = 0x2000;
    rp::Run r;
    CHECK_FALSE(rp::copy_before(r, 7, scene, rp::kNothing));
    CHECK_FALSE(rp::copy_before(r, 7, scene, rp::kOpaque));
    CHECK(rp::copy_before(r, 7, scene, rp::kTransparent));
    for (int i = 0; i < 100; i++) CHECK_FALSE(rp::copy_before(r, 7, scene, rp::kTransparent));
    CHECK_FALSE(rp::copy_before(r, 7, scene, rp::kNothing));
    CHECK_FALSE(rp::copy_before(r, 7, scene, rp::kTransparent));
    CHECK((r.copies == 1 && !r.capped));
    CHECK((rp::copy_before(r, 8, scene, rp::kTransparent) && r.copies == 1));   // a new frame
    rp::Run o;
    for (int i = 0; i < 50; i++) CHECK_FALSE(rp::copy_before(o, 1, scene, rp::kOpaque));
    CHECK(o.copies == 0);
    rp::Run a;   // opaque after a run: the next run copies again; so does another target
    CHECK(rp::copy_before(a, 3, scene, rp::kTransparent));
    CHECK_FALSE(rp::copy_before(a, 3, scene, rp::kOpaque));
    CHECK(rp::copy_before(a, 3, scene, rp::kTransparent));
    CHECK((!rp::copy_before(a, 3, scene, rp::kTransparent) && a.copies == 2));
    rp::Run t;   // another target's run copies it
    CHECK(rp::copy_before(t, 3, scene, rp::kTransparent));
    CHECK(rp::copy_before(t, 3, other, rp::kTransparent));
    CHECK_FALSE(rp::copy_before(t, 3, other, rp::kTransparent));
    CHECK(rp::copy_before(t, 3, scene, rp::kTransparent));
    rp::Run c;   // alternating: held to kCopies a frame
    int copies = 0;
    for (int i = 0; i < 40; i++) copies += rp::copy_before(c, 5, scene, rp::kTransparent), rp::copy_before(c, 5, scene, rp::kOpaque);
    CHECK((copies == rp::kCopies && c.copies == rp::kCopies && c.capped));
    CHECK((rp::copy_before(c, 6, scene, rp::kTransparent) && !c.capped && c.copies == 1));
    rp::Run e;   // a last run with no opaque draw after it is no cap
    for (int i = 0; i < rp::kCopies - 1; i++) rp::copy_before(e, 2, scene, rp::kTransparent), rp::copy_before(e, 2, scene, rp::kOpaque);
    CHECK(rp::copy_before(e, 2, scene, rp::kTransparent));
    CHECK((!rp::copy_before(e, 2, scene, rp::kTransparent) && !e.capped));
}

#define ALL(text, ...) for (const char* n : {__VA_ARGS__}) CHECK_MESSAGE(src_has(text, n), n)

#else
TEST_CASE("reactive_mask_comp_spv.h is made from reactive_mask.comp as it is") {
    TempDir dir;
    REQUIRE(run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.3 --vn REACTIVE_MASK_COMP_SPV -o \"" + dir / "h.h" +
                        "\" \"" + repo_path("gpu/vk/shaders/reactive_mask.comp") + "\"") == 0);
    const std::regex word("0x[0-9a-f]{8}");
    auto words = [&](const std::string& t) {
        std::string w;
        for (std::sregex_iterator i(t.begin(), t.end(), word), e; i != e; ++i) w += i->str();
        return w;
    };
    CHECK(words(read_file(dir / "h.h")) == words(read_repo_file("gpu/vk/shaders/reactive_mask_comp_spv.h")));
}
#endif

// #1449: a fragment-stage scroll's slide in the motion image (vk_temporal.cpp scroll_step; vk_temporal.h CaptureScroll).
// The game looks a scrolled texture up at UV + clock x speed, with a clock that is a cycle of 1 (Zora's River's falls:
// about 10 s at 30 fps). The step from one frame to the next is the clock's step x the speed, and the clock's step is
// taken the nearer way round first: when the clock starts again the step is the same small one as in every other frame.
// Also the push constants of shaders/dlss_scroll.vert and .frag against ScrollPush, and the capture's strides.
#include "check.h"
#include "source_text.h"
#include "capture_push.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "cut/capture_scroll.inc"
;
#include "cut/capture_scroll_step.inc"
#include "cut/capture_scroll_push.inc"
;

static CaptureScroll at(float clock, float u, float v) {
    CaptureScroll c;
    c.clock = clock, c.speed[0] = u, c.speed[1] = v;
    return c;
}

TEST_CASE("a scroll's step is the clock's step x the speed, the same when the clock starts again") {
    float step[2] = {9, 9};
    // (the foam at the falls' base: two layers at -6 and -5 a cycle, their mean -5.5; a frame is about 0.0033 of the clock)
    CHECK(scroll_step(at(0.5033f, 0, -5.5f), at(0.5f, 0, -5.5f), step));
    CHECK(step[0] == 0.0f);
    CHECK(step[1] == doctest::Approx(0.0033 * -5.5).epsilon(1e-3));
    const float usual = step[1];
    // (the clock starts again: 0.998 to 0.0013 is the same 0.0033 on, not 0.9967 back)
    CHECK(scroll_step(at(0.0013f, 0, -5.5f), at(0.998f, 0, -5.5f), step));
    CHECK(step[1] == doctest::Approx(usual).epsilon(1e-3));
    CHECK_MESSAGE((std::fabs(step[1]) < 0.05f), "no part of a texture repeat in the frame the clock starts again");
    // (a clock that runs back over its start: the same step the other way)
    CHECK(scroll_step(at(0.998f, 0, -5.5f), at(0.0013f, 0, -5.5f), step));
    CHECK(step[1] == doctest::Approx(-usual).epsilon(1e-3));
    // (both directions of the UV, each with its own speed; a whole-number speed as one of the falls' sheet's layers, -15)
    CHECK(scroll_step(at(0.25f, 2, -15), at(0.24f, 2, -15), step));
    CHECK(step[0] == doctest::Approx(0.02).epsilon(1e-3));
    CHECK(step[1] == doctest::Approx(-0.15).epsilon(1e-3));
    // (this frame's speed is the one that counts)
    CHECK(scroll_step(at(0.25f, 0, 4), at(0.24f, 0, -4), step));
    CHECK(step[1] == doctest::Approx(0.04).epsilon(1e-3));
}

TEST_CASE("a scroll that does not slide says so, and its step is 0") {
    float step[2] = {9, 9};
    CHECK_MESSAGE((!scroll_step(at(0.4f, 0, -5.5f), at(0.4f, 0, -5.5f), step) && step[0] == 0 && step[1] == 0), "a clock that stands (a paused game)");
    step[0] = step[1] = 9;
    CHECK_MESSAGE((!scroll_step(at(0.5f, 0, 0), at(0.4f, 0, 0), step) && step[0] == 0 && step[1] == 0), "no speed");
    // (a clock that is not a number: no slide, never a step that is not finite in the motion image)
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    for (const float bad : {nan, inf, -inf}) {
        CAPTURE(bad);
        step[0] = step[1] = 9;
        CHECK(!scroll_step(at(bad, 3, -5.5f), at(0.4f, 3, -5.5f), step));
        CHECK((step[0] == 0 && step[1] == 0));
        step[0] = step[1] = 9;
        CHECK(!scroll_step(at(0.4f, 3, -5.5f), at(bad, 3, -5.5f), step));
        CHECK((step[0] == 0 && step[1] == 0));
    }
}

TEST_CASE("the scroll shaders' push constants are ScrollPush's, and each capture is read at the stride it was taken at") {
    // (std430: the two addresses, then a vec2 at 16, two uints, and the step, a vec2, at 32)
    CHECK(offsetof(ScrollPush, now) == 0u);
    CHECK(offsetof(ScrollPush, then) == 8u);
    CHECK(offsetof(ScrollPush, jitter_then) == 16u);
    CHECK(offsetof(ScrollPush, tolerance) == 24u);
    CHECK(offsetof(ScrollPush, pad) == 28u);
    CHECK(offsetof(ScrollPush, step) == 32u);
    CHECK(sizeof(ScrollPush) == 48u);
    const std::vector<std::string> want = {"uint64_t now", "uint64_t then", "vec2 jitter_then", "uint tolerance", "uint pad", "vec2 step"};
    for (const char* name : {"dlss_scroll.vert", "dlss_scroll.frag"}) {
        CAPTURE(name);
        CHECK(declarations(read_repo_file(std::string("gpu/vk/shaders/") + name), "uniform P {", "} pc;") == want);
    }
    // the slide goes into the motion through the UV's screen derivatives, where they can be turned round
    const std::string frag = read_repo_file("gpu/vk/shaders/dlss_scroll.frag");
    CHECK(src_has(frag, "const mat2 j = mat2(dFdx(uv), dFdy(uv));"));
    CHECK(src_has(frag, "if (abs(det) > 1e-14) px += inverse(j) * pc.step;"));
    // the chain gives the step of a draw that was a scroll in the frame before too (one that was not has no clock then)
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "if (it->second->scroll) scroll_step(c.sc, it->second->sc, sd.push.step);"));
    // a frame's captures are that frame's alone: those an upscale did not take are dropped at the next frame's first
    // capture, before the room is counted (kept, they would pair as the next frame's draws)
    const size_t take = src_at(chain, "bool temporal_capture_take(uint64_t model,");
    const size_t stale = chain.find("if (const uint64_t frame = texture_frame_no(); s.captures_frame != frame) {", take);
    const size_t room = chain.find("if (s.captures.size() >= 4096 || s.arena_used + bytes > kCaptureArena) return false;", take);
    CHECK((stale != std::string::npos && room != std::string::npos && stale < room));
    CHECK(src_has(chain, "s.captures.clear(), s.arena_used = 0, s.captures_frame = frame;"));
    // the strides: 16 bytes a corner (its position), 64 with a flow map's three UVs, 32 with a scroll's UV; the draw asks
    // for the room and the capture's size with the same numbers, and each shader steps through its corners by them
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK(src_has(draw, "is_flow ? 64 : is_scroll ? 32 : 16, is_flow ? &flow : nullptr,"));
    CHECK(src_has(draw, "(VkDeviceSize)corners * (extra == 1 ? 64 : extra == 2 ? 32 : 16)"));
    CHECK(src_has(chain, "(stride != 16 && stride != 32 && stride != 64)"));
    CHECK(src_has(read_repo_file("gpu/vk/shaders/dlss_capture.vert"), "Clips(pc.now).c[gl_VertexIndex]"));
    CHECK(src_has(read_repo_file("gpu/vk/shaders/dlss_flow.vert"), "const uint at = uint(gl_VertexIndex) * 4u;"));
    CHECK(src_has(read_repo_file("gpu/vk/shaders/dlss_scroll.vert"), "const uint at = uint(gl_VertexIndex) * 2u;"));
}

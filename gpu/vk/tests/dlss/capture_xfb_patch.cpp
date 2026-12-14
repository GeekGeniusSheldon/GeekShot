// #1449: vk_rt_scene.cpp xfb_patch on vertex stages made by hand. It gives a stage transform feedback: the capability,
// the entry point's Xfb mode, and the position at offset 0 of buffer 0. For the temporal chain's motion capture it also
// captures the stage's outputs at Locations 6, 8 and 10 (extra 1: a flow-map water's three UVs, 64 bytes a vertex) or at
// Location 6 (extra 2: a fragment-stage scroll's UV, 32 bytes a vertex). Nothing else of the stage changes, and a stage
// it cannot patch is left as it was.
#include "check.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "cut/capture_xfb_patch.inc"

using Words = std::vector<uint32_t>;
using Ops = std::vector<Words>;   // (an instruction each: its opcode, then its operands)

static void op(Words& w, uint32_t code, std::initializer_list<uint32_t> operands) {
    w.push_back((uint32_t)(operands.size() + 1) << 16 | code);
    w.insert(w.end(), operands);
}

// What a stage is made with
struct Stage {
    bool block = false;         // (the position a member of a block, as GLSL's gl_PerVertex, not a variable of its own)
    bool feedback = false;      // (the stage declares the TransformFeedback capability itself)
    bool position = true;       // (it has a position at all)
    uint32_t model = 0;         // (the entry point's execution model: 0 Vertex, 4 Fragment)
    uint32_t location_a = 6;    // (the Location of the first vec4 output, id 7)
    uint32_t location_b = 8;    // (... of the second, id 8)
    uint32_t location_c = 10;   // (... of the third, id 16)
};

// A vertex stage: a position (id 6), vec4 outputs at Locations a (7), b (8), c (16) and 2 (13), and a vec4 INPUT at
// Location 6 (10)
static Words stage(const Stage& s) {
    Words w = {0x07230203, 0x00010500, 0, 20, 0};
    op(w, 17, {1});                                             // OpCapability Shader
    if (s.feedback) op(w, 17, {53});                            // OpCapability TransformFeedback
    op(w, 14, {0, 1});                                          // OpMemoryModel Logical GLSL450
    op(w, 15, {s.model, 11, 0x6e69616d, 0, 6, 7, 8, 10, 13, 16});   // OpEntryPoint <model> %11 "main" ...
    if (s.model == 4) op(w, 16, {11, 7});                       // OpExecutionMode %11 OriginUpperLeft
    if (s.position && s.block) {
        op(w, 71, {14, 2});                                     // OpDecorate %14 Block
        op(w, 72, {14, 0, 11, 0});                              // OpMemberDecorate %14 0 BuiltIn Position
    } else if (s.position) {
        op(w, 71, {6, 11, 0});                                  // OpDecorate %6 BuiltIn Position
    }
    op(w, 71, {7, 30, s.location_a});                           // OpDecorate %7 Location a
    op(w, 71, {8, 30, s.location_b});
    op(w, 71, {16, 30, s.location_c});
    op(w, 71, {10, 30, 6});                                     // (the input's Location 6: not an output)
    op(w, 71, {13, 30, 2});
    op(w, 19, {1});                                             // OpTypeVoid
    op(w, 33, {2, 1});                                          // OpTypeFunction
    op(w, 22, {3, 32});                                         // OpTypeFloat 32
    op(w, 23, {4, 3, 4});                                       // OpTypeVector %3 4
    op(w, 32, {5, 3, 4});                                       // OpTypePointer Output %4
    op(w, 32, {9, 1, 4});                                       // OpTypePointer Input %4
    if (s.block) {
        op(w, 30, {14, 4});                                     // OpTypeStruct %4
        op(w, 32, {15, 3, 14});                                 // OpTypePointer Output %14
        op(w, 59, {15, 6, 3});                                  // OpVariable %15 %6 Output
    } else {
        op(w, 59, {5, 6, 3});                                   // OpVariable %5 %6 Output
    }
    op(w, 59, {5, 7, 3});
    op(w, 59, {5, 8, 3});
    op(w, 59, {9, 10, 1});                                      // OpVariable %9 %10 Input
    op(w, 59, {5, 13, 3});
    op(w, 59, {5, 16, 3});
    op(w, 54, {1, 11, 0, 2});                                   // OpFunction
    op(w, 248, {12});                                           // OpLabel
    op(w, 253, {});                                             // OpReturn
    op(w, 56, {});                                              // OpFunctionEnd
    return w;
}

// A module's instructions (empty: not a whole module)
static Ops ops_of(const Words& w) {
    Ops out;
    for (size_t i = 5; i < w.size();) {
        const uint32_t n = w[i] >> 16;
        if (!n || i + n > w.size()) return {};
        Words one = {w[i] & 0xffff};
        one.insert(one.end(), w.begin() + (ptrdiff_t)i + 1, w.begin() + (ptrdiff_t)(i + n));
        out.push_back(one);
        i += n;
    }
    return out;
}

// What the patch added: the patched module's instructions that are not the stage's own, each with the instruction of the
// stage it follows (its opcode; 0: none). `rest`: whether the stage's own instructions are all there, in their order
struct Added {
    Words what;
    uint32_t after = 0;
    bool operator==(const Added& o) const { return what == o.what && after == o.after; }
};
static std::vector<Added> added_by(const Words& before, const Words& patched, bool* rest) {
    const Ops a = ops_of(before), b = ops_of(patched);
    std::vector<Added> out;
    size_t at = 0;
    for (const Words& one : b) {
        if (at < a.size() && one == a[at]) at++;
        else out.push_back({one, at ? a[at - 1][0] : 0u});
    }
    *rest = at == a.size() && !b.empty() && std::equal(before.begin(), before.begin() + 5, patched.begin());
    return out;
}

// The three decorations of a captured output: Offset, XfbBuffer 0 and XfbStride, after the instruction `after`
static void captured(std::vector<Added>& want, uint32_t id, uint32_t offset, uint32_t stride, uint32_t after = 71) {
    want.push_back({{71, id, 35, offset}, after});
    want.push_back({{71, id, 36, 0}, after});
    want.push_back({{71, id, 37, stride}, after});
}

TEST_CASE("a vertex stage patched for the capture: the capability, the Xfb mode, the position and the asked outputs") {
    bool rest = false;
    {   // the position alone (the ray tracing's cascades, a plain motion capture): 16 bytes a vertex
        const Words before = stage({});
        Words w = before;
        REQUIRE(xfb_patch(w, 0));
        std::vector<Added> want = {{{17, 53}, 17}, {{16, 11, 11}, 15}};
        captured(want, 6, 0, 16);
        CHECK(added_by(before, w, &rest) == want);
        CHECK_MESSAGE(rest, "the stage's own instructions as they were");
    }
    {   // extra 1, a flow-map water: the position, then the outputs at Locations 6, 8 and 10, 64 bytes a vertex
        const Words before = stage({});
        Words w = before;
        REQUIRE(xfb_patch(w, 1));
        std::vector<Added> want = {{{17, 53}, 17}, {{16, 11, 11}, 15}};
        captured(want, 6, 0, 64);
        captured(want, 7, 16, 64);
        captured(want, 8, 32, 64);
        captured(want, 16, 48, 64);
        CHECK(added_by(before, w, &rest) == want);
        CHECK(rest);
    }
    {   // ... in that order whichever id has which Location
        Stage s;
        s.location_a = 8, s.location_b = 6;
        const Words before = stage(s);
        Words w = before;
        REQUIRE(xfb_patch(w, 1));
        std::vector<Added> want = {{{17, 53}, 17}, {{16, 11, 11}, 15}};
        captured(want, 6, 0, 64);
        captured(want, 8, 16, 64);
        captured(want, 7, 32, 64);
        captured(want, 16, 48, 64);
        CHECK(added_by(before, w, &rest) == want);
        CHECK(rest);
    }
    {   // extra 2, a fragment-stage scroll: the position, then the output at Location 6, 32 bytes a vertex
        const Words before = stage({});
        Words w = before;
        REQUIRE(xfb_patch(w, 2));
        std::vector<Added> want = {{{17, 53}, 17}, {{16, 11, 11}, 15}};
        captured(want, 6, 0, 32);
        captured(want, 7, 16, 32);
        CHECK(added_by(before, w, &rest) == want);
        CHECK(rest);
    }
    {   // the position a block's member: its three decorations are the member's
        Stage s;
        s.block = true;
        const Words before = stage(s);
        Words w = before;
        REQUIRE(xfb_patch(w, 2));
        std::vector<Added> want = {{{17, 53}, 17}, {{16, 11, 11}, 15}};
        want.push_back({{72, 14, 0, 35, 0}, 72});
        want.push_back({{72, 14, 0, 36, 0}, 72});
        want.push_back({{72, 14, 0, 37, 32}, 72});
        captured(want, 7, 16, 32, 72);
        CHECK(added_by(before, w, &rest) == want);
        CHECK(rest);
    }
    {   // a stage that has the capability: not declared twice
        Stage s;
        s.feedback = true;
        const Words before = stage(s);
        Words w = before;
        REQUIRE(xfb_patch(w, 0));
        std::vector<Added> want = {{{16, 11, 11}, 15}};
        captured(want, 6, 0, 16);
        CHECK(added_by(before, w, &rest) == want);
        CHECK(rest);
    }
}

TEST_CASE("a stage that cannot be patched is refused and left as it was") {
    const auto refused = [](Words w, int extra) {
        const Words before = w;
        return !xfb_patch(w, extra) && w == before;
    };
    Stage s;
    // an asked output that the stage does not have
    s.location_b = 9;
    CHECK_MESSAGE(refused(stage(s), 1), "a flow-map water with no output at Location 8");
    CHECK_MESSAGE((!refused(stage(s), 2) && !refused(stage(s), 0)), "... which a scroll and a plain capture do not ask for");
    s = {};
    s.location_c = 11;
    CHECK_MESSAGE(refused(stage(s), 1), "a flow-map water with no output at Location 10");
    CHECK_MESSAGE((!refused(stage(s), 2) && !refused(stage(s), 0)), "... which a scroll and a plain capture do not ask for");
    s = {};
    s.location_a = 5;
    CHECK_MESSAGE(refused(stage(s), 2), "Location 6 is an input's alone: a scroll with no output there");
    CHECK_MESSAGE(refused(stage(s), 1), "... and a flow-map water");
    CHECK_MESSAGE(!refused(stage(s), 0), "... which a plain capture does not ask for");
    // an extra that is not known
    for (const int extra : {3, 7, -1}) {
        CAPTURE(extra);
        CHECK(refused(stage({}), extra));
    }
    // not a vertex stage with a position
    s = {};
    s.position = false;
    CHECK_MESSAGE(refused(stage(s), 0), "no position");
    s = {};
    s.model = 4;
    CHECK_MESSAGE(refused(stage(s), 0), "a fragment stage");
    // not a whole module
    Words w = stage({});
    w[0] = 0x03022307;
    CHECK_MESSAGE(refused(w, 0), "not SPIR-V");
    CHECK_MESSAGE(refused({0x07230203, 0x00010500, 0, 20, 0}, 0), "a header alone");
    CHECK_MESSAGE(refused({}, 0), "nothing");
    w = stage({});
    w[5] = (9u << 16) | 17u;   // (the first instruction says it is 9 words: the next ones are read as its operands)
    CHECK_MESSAGE(refused(w, 0), "the declarations lost in a wrong word count");
    w = stage({});
    w[5] = 17u;
    CHECK_MESSAGE(refused(w, 0), "an instruction of no words");
    w = stage({});
    w.resize(8);               // (cut inside the memory model)
    CHECK_MESSAGE(refused(w, 0), "cut short");
}

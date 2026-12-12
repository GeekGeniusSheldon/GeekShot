// A fragment program the game asks to run after its depth and stencil tests (NVN2 control +0x5b) gets EarlyFragmentTests
// (#1463): not one that writes depth, not another stage's control, not with RX_VK_EARLY_FRAGMENT_TESTS=0. Both fragment
// translations set force_early_z from that choice, and the SPIR-V back end emits the execution mode.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include <array>
namespace Shader { struct ProgramHeader { uint8_t raw[0x50]; }; }
// (#2434: a fragment stage's words for the mods' CURVE hooks, gpu/vk/program_hooks.h: none needed here)
namespace program_hooks { struct Words { static Words of(const uint8_t*, size_t) { return {}; } }; }
#include "cut/shader_early_code.inc"
;
#include "cut/shader_early_head.inc"
    return c;
}
#include "cut/shader_early_choice.inc"
#define EXPECT(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
static Code parse(uint16_t stage, std::initializer_list<int> set) {
    std::vector<uint8_t> ctl(216), area(256);
    std::memcpy(ctl.data() + 0x56, &stage, 2);
    for (const int at : set) ctl[at] = 1;
    return parse_head(ctl.data(), area, 7);
}
static int run_case(const char* mode) {
    const bool on = std::strcmp(mode, "off") != 0;
    const Code asks = parse(1, {0x5b});
    EXPECT(asks.early_fragment_tests);
    EXPECT(fragment_tests_early(asks, false) == on);
    EXPECT(!fragment_tests_early(asks, true));   // (a program that writes depth cannot be tested first)
    const Code plain = parse(1, {});
    EXPECT(!plain.early_fragment_tests && !fragment_tests_early(plain, false));
    const Code depth = parse(1, {0x58, 0x59, 0x5f});   // (the bytes of a program that writes depth)
    EXPECT(!depth.early_fragment_tests && !fragment_tests_early(depth, true));
    const Code vertex = parse(0, {0x5b});   // (another stage's control: not the fragment flag)
    EXPECT(!vertex.early_fragment_tests && !fragment_tests_early(vertex, false));
    std::printf("early fragment tests %s: asked %d, plain %d, depth %d, vertex %d\n", on ? "on" : "off",
                (int)fragment_tests_early(asks, false), (int)fragment_tests_early(plain, false),
                (int)fragment_tests_early(depth, true), (int)fragment_tests_early(vertex, false));
    return 0;
}

TEST_CASE("early fragment tests where the program asks, and the switch turns them off") {
    {
        ScopedEnv off("RX_VK_EARLY_FRAGMENT_TESTS", nullptr);
        const SelfRun r = run_self("on");
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
    {
        ScopedEnv off("RX_VK_EARLY_FRAGMENT_TESTS", "0");
        const SelfRun r = run_self("off");
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
}

LS_SELF_MAIN(run_case)

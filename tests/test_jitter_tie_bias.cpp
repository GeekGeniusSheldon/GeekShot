// tests/test_jitter_tie_bias.py's C++ unit part: gpu/vk/jitter_tie_bias.h on the Master Sword cutscene's light wall and the
// draws it must leave as the game set them. (The Python part runs dynamic_state's own lines over consecutive draws.)
#include "../gpu/vk/jitter_tie_bias.h"

#include <cstdio>
#include <cstdlib>

namespace jt = mkwvk::jitter_tie;

static int checks = 0, failures = 0;

static void check(bool ok, const char* what) {
    checks++;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}

// (the light wall's draws: blended over what is there, testing the scene's depth LESS_OR_EQUAL, not writing it, no bias of
// their own, while a temporal upscaler's jitter is on the scene's camera)
static jt::Draw wall() {
    jt::Draw d;
    d.switch_on = true, d.scene_jittered = true, d.tests = true, d.writes = false, d.reads_destination = true;
    d.ties_win = true, d.own_bias = false;
    return d;
}

int main() {
    check(jt::wanted(wall()), "the light wall with the jitter on: the tie bias");
    float b[3] = {0.0f, 0.0f, 0.0f};
    bool on = false;
    jt::apply(true, b, on);
    check(on && b[0] == -5.0f && b[1] == 0.0f && b[2] == -0.5f, "the tie bias: constant -5, clamp 0, slope -0.5, on");
    float g[3] = {-2.0f, 0.0f, -1.0f};
    bool g_on = true;
    jt::apply(false, g, g_on);
    check(g_on && g[0] == -2.0f && g[2] == -1.0f, "no tie bias: the draw's own bias as it was");

    // (each condition on its own)
    jt::Draw d = wall();
    d.switch_on = false;
    check(!jt::wanted(d), "RX_VK_JITTER_TIE_BIAS=0: none");
    d = wall();
    d.scene_jittered = false;
    check(!jt::wanted(d), "no jitter on the scene's camera (Upscaler Off, the game's own network, another view): none");
    d = wall();
    d.own_bias = true;
    check(!jt::wanted(d), "a bias of its own (the game's polygon offset, a mod's override): kept, none of ours");
    d = wall();
    d.writes = true;
    check(!jt::wanted(d), "a draw that writes depth: none");
    d = wall();
    d.reads_destination = false;
    check(!jt::wanted(d), "a draw whose colour does not depend on what is under it: none");
    d = wall();
    d.tests = false;
    check(!jt::wanted(d), "a draw that does not test depth: none");
    d = wall();
    d.ties_win = false;
    check(!jt::wanted(d), "a draw that tests LESS (the game leaves ties to the surface) or anything else: none");

    // (the published key: one value for a frame and a depth texture, never 0)
    check(jt::scene_key(1, 0) != 0 && jt::scene_key(7, 42) == jt::scene_key(7, 42), "the key: never 0, the same for the same");
    check(jt::scene_key(7, 42) != jt::scene_key(8, 42) && jt::scene_key(7, 42) != jt::scene_key(7, 43),
          "the key: another frame or another depth texture is another key");

    if (failures) {
        std::fprintf(stderr, "%d of %d checks failed\n", failures, checks);
        return EXIT_FAILURE;
    }
    std::printf("jitter tie bias rule: %d checks ok\n", checks);
    return EXIT_SUCCESS;
}

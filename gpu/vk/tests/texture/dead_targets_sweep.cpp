// The dead transient render targets looked for at every present (gpu/vk/dead_targets.h, target_pool.h's idle rule): the
// code that read dead_target_sweep_presents sat behind texture_frame's `if (frame_no % 10) return;`. The rules played over
// presents, then vk_texture.cpp's wiring: the gate runs the sweep, which lets go only what the pass would, writing nothing.
#include <cstdio>
#include "check.h"
#include "gpu/vk/dead_targets.h"
#include "gpu/vk/target_pool.h"
using namespace mkwvk;
TEST_CASE("the dead targets looked for at every present; the pool's idle images go after 8 presents by default") {
    CHECK_MESSAGE((dead_targets::pass_due(10) && dead_targets::pass_due(20) && dead_targets::pass_due(600)), "the pass runs at every tenth present");
    for (unsigned long long f = 1; f < 10; f++) CHECK_MESSAGE((!dead_targets::pass_due(f) && !dead_targets::pass_due(10 + f)), "and at none between");

    // (every present: the sweep at the nine presents between two passes, never at a pass's own)
    int looked = 0, both = 0;
    for (unsigned long long f = 1; f <= 100; f++) {
        const bool pass = dead_targets::pass_due(f), sweep = dead_targets::sweep_due(f, 1, true);
        looked += pass || sweep, both += pass && sweep;
    }
    CHECK_MESSAGE((looked == 100), "at dead_target_sweep_presents=1 the dead targets are looked for at every present");
    CHECK_MESSAGE((both == 0), "never by both at one present");

    // (dead_target_sweep_presents=10: the pass alone, as it was in effect before)
    looked = 0;
    for (unsigned long long f = 1; f <= 100; f++) looked += dead_targets::sweep_due(f, 10, true);
    CHECK_MESSAGE((looked == 0), "at dead_target_sweep_presents=10 the sweep never runs");

    // (every second present: 2, 4, 6, 8 of each ten)
    looked = 0;
    for (unsigned long long f = 1; f <= 100; f++) looked += dead_targets::sweep_due(f, 2, true);
    CHECK_MESSAGE((looked == 40), "at dead_target_sweep_presents=2 the sweep runs at the even presents between");
    CHECK_MESSAGE((dead_targets::sweep_due(3, 0, true)), "0 is taken as 1");

    // (off: RX_VK_NO_EVICT)
    looked = 0;
    for (unsigned long long f = 1; f <= 100; f++) looked += dead_targets::sweep_due(f, 1, false);
    CHECK_MESSAGE((looked == 0), "off, the sweep never runs");

    // (a candidate: unused long enough, the GPU past its last use, one level and layer)
    CHECK_MESSAGE((dead_targets::candidate(12, 10, 1, 500, 500, true)), "unused for a present and the GPU done");
    CHECK_MESSAGE((!dead_targets::candidate(12, 10, 1, 501, 500, true)), "not while the GPU may still use it");
    CHECK_MESSAGE((!dead_targets::candidate(12, 10, 1, 500, 500, false)), "not one of several levels or layers");
    CHECK_MESSAGE((!dead_targets::candidate(12, 10, 3, 500, 500, true)), "dead_target_unused_presents=3 keeps one unused for two");
    CHECK_MESSAGE((dead_targets::candidate(13, 10, 3, 500, 500, true)), "and lets one unused for three go");

    // (the pool's idle time)
    CHECK_MESSAGE((target_pool::kIdlePresents == 8), "a pooled image waits 8 presents by default");
    CHECK_MESSAGE((!target_pool::idle_out(108, 100, target_pool::kIdlePresents)), "eight presents in the pool: kept");
    CHECK_MESSAGE((target_pool::idle_out(109, 100, target_pool::kIdlePresents)), "nine: given back");
    CHECK_MESSAGE((!target_pool::idle_out(220, 100, 120) && target_pool::idle_out(221, 100, 120)), "RX_VK_POOL_IDLE=120 keeps it for 120");

}

#include "source_text.h"

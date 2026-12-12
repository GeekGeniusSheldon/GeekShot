// gpu/vk/hold_gpu.h: queues stopped past hold_ms are held on while a thread of the game waits for the GPU, hold_ms after
// it, and up to the bound; and vk_replay.cpp's wait counts that thread and sync_watch asks the rule.
#include "check.h"
#include "mod_toml.h"
#include "source_text.h"
#include "gpu/vk/hold_gpu.h"

using mkwvk::hold_gpu::Choice;
using mkwvk::hold_gpu::choose;
constexpr double kHold = 50, kMost = 1000;   // (the renderer's defaults)
static_assert(choose(false, 10, 10, kHold, kMost) == Choice::Wait);
static_assert(choose(true, 50, 50, kHold, kMost) == Choice::Wait);
static_assert(choose(true, 49, 49, kHold, kMost) == Choice::Wait);
static_assert(choose(false, 51, 51, kHold, kMost) == Choice::Force);
static_assert(choose(true, 51, 0, kHold, kMost) == Choice::Hold);
static_assert(choose(true, 120, 0, kHold, kMost) == Choice::Hold);
static_assert(choose(true, 999, 0, kHold, kMost) == Choice::Hold);
static_assert(choose(false, 120, 1, kHold, kMost) == Choice::Hold);
static_assert(choose(false, 160, 50, kHold, kMost) == Choice::Hold);
static_assert(choose(false, 161, 51, kHold, kMost) == Choice::Force);
static_assert(choose(true, 1000, 0, kHold, kMost) == Choice::Force);
static_assert(choose(false, 1500, 10, kHold, kMost) == Choice::Force);
static_assert(choose(true, 51, 0, kHold, kHold) == Choice::Force);

TEST_CASE("a 100 ms GPU wait, looked at every millisecond: held throughout, never made to go") {
    int forced = 0, held = 0;
    for (int t = 0; t <= 102; t++) {
        const Choice c = choose(t <= 100, t, t <= 100 ? 0 : t - 100, kHold, kMost);
        forced += c == Choice::Force, held += c == Choice::Hold;
    }
    CHECK(forced == 0);
    CHECK(held == 52);
}

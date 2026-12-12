// span_game_pools (vk_memory.cpp, cut): a chunk-aligned import range grows over the game pools that run across its ends,
// within the span, so a binding across a chunk's end inside such a pool finds both chunks in one import.
#include "check.h"
#include <algorithm>
#include <vector>
struct GuestPool { uint64_t lo, hi; };
static std::vector<GuestPool> guest_pools;
static uint64_t span_mb = 64;
static uint64_t import_span() { return span_mb << 20; }
#include "cut/import_span_pools.inc"

TEST_CASE("the chunks of game pools across a range's ends are taken in, within the span") {
    constexpr uint64_t MB = 1ull << 20, C = 16 * MB, K = 0x1021000000;   // (the game's 16 MB pool at 0x1021745000)
    struct Case { std::vector<GuestPool> pools; uint64_t span, lo, hi, want_lo, want_hi; };
    const Case cases[] = {
        {{{K + 0x745000, K + 0x745000 + C}, {K - C, K - 4 * MB}}, 64, K, K + C, K, K + 2 * C},
        {{{K + 0x745000, K + 0x745000 + C}, {K - C, K - 4 * MB}}, 64, K + C, K + 2 * C, K, K + 2 * C},
        {{{K + MB, K + 2 * MB}}, 64, K, K + C, K, K + C},                       // (no pool across an end)
        {{{K - 2 * MB, K}, {K + C, K + C + MB}}, 64, K, K + C, K, K + C},       // (ending at lo, starting at hi)
        {{{K + C - MB, K + C + 288 * MB}}, 64, K, K + C, K, K + C},             // (too big for the span)
        {{{K + C - MB, K + 2 * C + MB}, {K + 3 * C - MB, K + 3 * C + MB}, {K + 4 * C - MB, K + 4 * C + MB}}, 64, K, K + C, K, K + 4 * C},
        {{{K - C / 2, K + C + C / 2}, {K + C - 2 * MB, K + C - MB}}, 64, K, K + C, K - C, K + 2 * C},
        {{{K + 2 * MB, K + C + 2 * MB}, {K + C - 3 * MB, K + C - 2 * MB}}, 64, K, K + C, K, K + 2 * C},
        {{{K + C - MB, K + C + MB}}, 16, K, K + C, K, K + C},                   // (a span of one chunk)
        {{{K + C - MB, K + C + MB}}, 0, K, K + C, K, K + C},                    // (RX_VK_IMPORT_SPAN_MB=0: off)
    };
    for (const Case& c : cases) {
        guest_pools = c.pools;
        std::sort(guest_pools.begin(), guest_pools.end(), [](const GuestPool& a, const GuestPool& b) { return a.lo < b.lo; });
        span_mb = c.span;
        uint64_t lo = c.lo, hi = c.hi;
        span_game_pools(lo, hi, C);
        CAPTURE(&c - cases);
        CHECK(lo == c.want_lo);
        CHECK(hi == c.want_hi);
    }
}

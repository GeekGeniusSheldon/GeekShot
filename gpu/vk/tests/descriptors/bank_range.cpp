// uniform_range's generation and byte checks, with the renderer's real c2 handles.
#include "check.h"
#include "std_all.h"

namespace {
using VkBuffer = unsigned;
constexpr VkBuffer VK_NULL_HANDLE = 0;
struct Program;
#include "cut/bank_cache.inc"

constexpr int kNvnStages = 8;
struct nvn_p_bind_buf { uint64_t addr, size; };
struct NvnState {
    uint64_t tex[kNvnStages][128]{}, img[kNvnStages][32]{}, samp[kNvnStages][128]{};
    uint64_t tex_gen[kNvnStages]{}, ssbo_gen[kNvnStages]{}, bind_gen{};
    uint32_t grid[3]{};
};
#include "cut/bank_texture_fill.inc"
    (void)entry;
}

struct Stage { int nvn_stage; };
struct Range { VkBuffer buf; uint64_t at, size; };
struct Recording { VkBuffer stream = 1; uint8_t mapped[256]{}; uint64_t used = 0; };
int desc_reuse_level() { return 1; }
bool env_on(const char*) { return false; }
uint32_t driver_bank_word(const NvnState&, int, int, uint32_t) { return 0; }
#define FINE_N(...) ((void)0)
#define logf(...) ((void)0)
Range range(Recording* cur, BankCache& c, const NvnState& s, uint32_t n) {
    constexpr uint32_t index = 2, align = 16;
    const Stage st{0};
    const Range bi{};
    auto stream_alloc = [&](uint32_t len, uint32_t) {
        const auto at = cur->used;
        if (at + len > sizeof(cur->mapped)) return UINT64_MAX;
        cur->used += len;
        return at;
    };
#include "cut/bank_cache_range.inc"
}
#undef logf
#undef FINE_N
}

TEST_CASE("a shorter c2 comparison cannot confirm changed handles outside the prefix") {
    NvnState s;
    Recording rec;
    BankCache cache;
    cache.at = UINT64_MAX;
    s.tex[0][2] = 17;  // slot 2 is at byte 48
    const auto old = range(&rec, cache, s, 64);
    REQUIRE(old.size == 64);
    s.tex[0][2] = 41;
    s.tex_gen[0] = ++s.bind_gen;
    const auto prefix = range(&rec, cache, s, 48);
    REQUIRE(prefix.at == old.at);
    CHECK(prefix.size == 48);
    ++s.bind_gen;  // another program, still the same stage's texture bindings
    const auto longer = range(&rec, cache, s, 64);
    REQUIRE(longer.size == 64);
    uint32_t handle;
    std::memcpy(&handle, rec.mapped + longer.at + 48, sizeof(handle));
    CHECK_MESSAGE(handle == 41, "the wider range returned a stale texture handle");
    CHECK(range(&rec, cache, s, 64).at == longer.at);
}

TEST_CASE("a shorter c2 comparison keeps an unchanged wider upload") {
    NvnState s;
    Recording rec;
    BankCache cache;
    cache.at = UINT64_MAX;
    s.tex[0][2] = 17;
    const auto old = range(&rec, cache, s, 64);
    REQUIRE(old.size == 64);
    s.tex[0][4] = 41;  // slot 4 starts at byte 64, outside both reads
    s.tex_gen[0] = ++s.bind_gen;
    REQUIRE(range(&rec, cache, s, 48).at == old.at);
    ++s.bind_gen;
    const auto wider = range(&rec, cache, s, 64);
    REQUIRE(wider.size == 64);
    CHECK_MESSAGE(wider.at == old.at, "the wider read uploaded identical bytes again");
    CHECK(rec.used == 64);
}

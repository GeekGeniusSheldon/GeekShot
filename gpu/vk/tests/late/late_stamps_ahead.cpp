// The late pages' fix's stamps made ahead (vk_memory.cpp stamp_blocks_around, RX_VK_LATE_STAMPS_AHEAD, cut): a late page
// whose stamp block is made gets its pool's neighbouring blocks with it.
#include "self_run.h"
#include "std_all.h"
#include "gpu/vk/compat/longshot_env.h"
#define NEED(ok) do { if (!(ok)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #ok); std::exit(1); } } while (0)
void logf(const char*, ...) {}
constexpr unsigned kStampShift = 16;
constexpr uint64_t kStampBlock = 1ull << kStampShift, kStampMask = kStampBlock - 1;
struct Pool { uint64_t lo = 0, hi = 0; };
std::set<uint64_t> made;   // (block keys)
enum class StampMake { own, ahead, back };   // (vk_memory.cpp's)
void stamp_block_make(Pool& p, uint64_t guest, StampMake kind) {
    NEED(kind == StampMake::ahead);   // (made ahead: it lets no block go at the budget)
    NEED(guest >= p.lo && guest + kStampBlock <= p.hi);   // (never a block reaching outside the pool)
    NEED((guest & kStampMask) == 0);
    made.insert(guest >> kStampShift);
}
#include "cut/late_ahead_on.inc"
#include "cut/late_around.inc"
static int fixture_main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    {   // (on unless RX_VK_LATE_STAMPS_AHEAD=0)
        NEED(late_stamps_ahead_on());
    }
    {   // an 8 MB pool: all its 128 blocks
        Pool p{0x103d000000ull, 0x103d800000ull};
        made.clear();
        stamp_blocks_around(p, 0x103d3a2000ull);
        NEED(made.size() == 128);
        NEED(*made.begin() == (0x103d000000ull >> 16) && *made.rbegin() == ((0x103d800000ull >> 16) - 1));
    }
    {   // a 16 MB pool: all of it too
        Pool p{0x1000000000ull, 0x1001000000ull};
        made.clear();
        stamp_blocks_around(p, 0x1000ff0000ull);
        NEED(made.size() == 256);
    }
    {   // a 132 MB pool: the 2 MB around the page (32 blocks), within the pool
        Pool p{0x1178400000ull, 0x1180800000ull};
        made.clear();
        stamp_blocks_around(p, 0x11789a4000ull);
        NEED(made.size() == 32);
        NEED(*made.begin() == (0x1178800000ull >> 16) && *made.rbegin() == ((0x1178a00000ull >> 16) - 1));
        made.clear();   // (a page in the pool's first 2 MB region, which starts before the pool: clipped to it)
        Pool q{0x1178500000ull, 0x1180800000ull};
        stamp_blocks_around(q, 0x1178510000ull);
        NEED(made.size() == 16);
        NEED(*made.begin() == (0x1178500000ull >> 16));
    }
    {   // a small pool not on 64 KB: only the blocks wholly inside it
        Pool p{0x2000008000ull, 0x2000038000ull};   // (192 KB, from 32 KB into a block)
        made.clear();
        stamp_blocks_around(p, 0x2000010000ull);
        NEED(made.size() == 2);   // (0x2000010000 and 0x2000020000; 0x2000000000 and 0x2000030000 reach outside)
        NEED(made.count(0x2000010000ull >> 16) && made.count(0x2000020000ull >> 16));
    }
    {   // a pool smaller than a block: none
        Pool p{0x3000001000ull, 0x3000005000ull};
        made.clear();
        stamp_blocks_around(p, 0x3000002000ull);
        NEED(made.empty());
    }
    std::puts("ok");
    return 0;
}
static int run_case(const char* name) {
    char exe[] = "x";
    std::string n = name;
    char* argv[] = {exe, n.data(), nullptr};
    return fixture_main(n == "-" ? 1 : 2, argv);
}

TEST_CASE("the stamp blocks around a late page's own are made ahead") {
    ScopedEnv c_RX_VK_LATE_STAMPS_AHEAD("RX_VK_LATE_STAMPS_AHEAD", nullptr);
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; };
    const Case cases[] = {
        {"on", {}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        std::vector<std::unique_ptr<ScopedEnv>> env;
        for (auto& [k, v] : c.env) {
            CAPTURE(k);
            env.push_back(std::make_unique<ScopedEnv>(k, v));
        }
        const SelfRun r = run_self(c.name);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}
LS_SELF_MAIN(run_case)

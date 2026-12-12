// The VRAM mirrors' rules, from their headers: the budget by the card (mirror_budget.h), the pages a remade pool's mirror
// takes from a retired one (mirror_inherit.h: only those not written since its last sync), the import trim (mirror_trim.h).
#include "check.h"
#include "gpu/vk/mirror_budget.h"
#include "gpu/vk/mirror_inherit.h"
#include "gpu/vk/mirror_trim.h"

#include <map>
#include <tuple>

TEST_CASE("the mirrors' budget by the card") {
    using namespace mkwvk::mirror_rule;
    const uint64_t MB = 1ull << 20, GB = 1ull << 30;
    // a quarter, at most 2 GB under 15 GB and 3 GB from there; on a card of 6.5 GB or less a third, at most 1700 MB; on a small
    // card an eighth, at most 256 MB; 3 GB when the card is not known. No preset or row over it
    CHECK(auto_bytes(2 * GB) == 256 * MB);                      // (Minimum's 256 MB, as before)
    CHECK(auto_bytes(4 * GB) == 256 * MB);                      // (a GTX 1650: the Minimum (4GB) preset's, not a third, 1365 MB)
    CHECK(auto_bytes(4 * GB + 512 * MB) == 256 * MB);           // (the line itself)
    CHECK(auto_bytes(1 * GB) == 128 * MB);                      // (an eighth of a smaller card)
    CHECK(auto_bytes(6 * GB) == 1700 * MB);                     // (a 2060, a 3060 Laptop: #637's, as those cards run it)
    CHECK(auto_bytes(4 * GB + 513 * MB) == (4 * GB + 513 * MB) / 3);   // (the first card past the small ones: a third, 1536 MB)
    CHECK(auto_bytes(5 * GB) == 1700 * MB);                     // (a third of 5 GB is 1706 MB: the cap)
    CHECK(auto_bytes(6 * GB + 512 * MB) == 1700 * MB);          // (the 6 GB cards' line itself)
    CHECK(auto_bytes(6 * GB + 513 * MB) == (6 * GB + 513 * MB) / 4);   // (past it: a quarter, 1664 MB)
    CHECK((six_gb_card(6 * GB) && six_gb_card(5 * GB) && !six_gb_card(4 * GB) && !six_gb_card(8 * GB) && !six_gb_card(0)));
    CHECK(auto_bytes(8 * GB) == 2048 * MB);                     // (a 3060 Ti, a 4060: not Balanced (8GB)'s 1024 that filled)
    CHECK((auto_bytes(10 * GB) == 2048 * MB && auto_bytes(12 * GB) == 2048 * MB));   // (High (12GB)'s 2 GB)
    CHECK((auto_bytes(16 * GB) == 3072 * MB && auto_bytes(24 * GB) == 3072 * MB));   // (Ultra (16GB+)'s 3 GB)
    CHECK((auto_bytes(15 * GB) == 3072 * MB && auto_bytes(15 * GB - MB) == 2048 * MB));
    CHECK(auto_bytes(0) == 3072 * MB);
    CHECK((small_card(4 * GB + 512 * MB) && !small_card(4 * GB + 513 * MB) && !small_card(0)));
}

constexpr uint64_t kShift = 12, kPage = 4096, kRegion = 512;   // (vk_memory.cpp's page and 2 MB region)
struct Case {
    std::map<uint64_t, uint32_t> gens;   // page -> generation (0 where absent)
    std::map<uint64_t, bool> kept;       // pages kept from the mirror though newer (RX_VK_PROTECT_BARE's bare entries)
    uint32_t synced = 10;
    std::vector<std::tuple<uint64_t, uint64_t, uint64_t>> runs;
    uint64_t skipped = 0;
    void run(uint64_t a, uint64_t b, uint64_t r_lo, uint64_t p_lo) {
        runs.clear();
        skipped = mirror_inherit::runs(
            a, b, r_lo, p_lo, kShift, kRegion,
            [&](uint64_t region) {
                for (uint64_t p = region * kRegion; p < (region + 1) * kRegion; p++)
                    if (gens.count(p) && gens[p] > synced) return false;
                return true;
            },
            [&](uint64_t page) { return (gens.count(page) ? gens[page] : 0u) <= synced || kept.count(page); },
            [&](uint64_t src, uint64_t dst, uint64_t size) { runs.emplace_back(src, dst, size); });
    }
};


TEST_CASE("a remade pool's mirror takes only the pages not written since the retired one's sync") {
    const uint64_t r_lo = 0x100000000ull, p_lo = 0x0ff800000ull;   // (the new pool starts 8 MB before the retired one)
    {   // nothing written since the sync: the whole part, one run
        Case c;
        c.run(r_lo, r_lo + (8 << 20), r_lo, p_lo);
        CHECK_MESSAGE((c.skipped == 0), "a clean part leaves nothing to guest memory");
        CHECK_MESSAGE((c.runs.size() == 1), "a clean part is one run");
        CHECK_MESSAGE((c.runs.size() == 1 && c.runs[0] == std::make_tuple(uint64_t{0}, r_lo - p_lo, uint64_t{8 << 20})),
                      "the run's offsets are the retired and the new mirror's");
    }
    {   // a page the CPU wrote since the sync is left to guest memory; the run around it splits
        Case c;
        const uint64_t page = (r_lo >> kShift) + 3;
        c.gens[page] = 11;
        c.run(r_lo, r_lo + 16 * kPage, r_lo, p_lo);
        CHECK_MESSAGE((c.skipped == kPage), "the newer page is the bytes left to guest memory");
        CHECK_MESSAGE((c.runs.size() == 2), "the part splits around the newer page");
        if (c.runs.size() == 2) {
            CHECK_MESSAGE((std::get<2>(c.runs[0]) == 3 * kPage && std::get<0>(c.runs[0]) == 0), "before it: three pages");
            CHECK_MESSAGE((std::get<0>(c.runs[1]) == 4 * kPage && std::get<2>(c.runs[1]) == 12 * kPage), "after it: the other twelve");
        }
    }
    {   // a page stamped at or before the sync (what the GPU wrote then) comes from the retired mirror
        Case c;
        c.gens[(r_lo >> kShift) + 5] = 10;
        c.gens[(r_lo >> kShift) + 6] = 2;
        c.run(r_lo, r_lo + 16 * kPage, r_lo, p_lo);
        CHECK_MESSAGE((c.skipped == 0 && c.runs.size() == 1), "pages up to the sync's generation are inherited");
    }
    {   // a part that does not start or end on a page: the runs stay inside it
        Case c;
        c.gens[(r_lo >> kShift) + 1] = 12;
        const uint64_t a = r_lo + 100, b = r_lo + 3 * kPage - 100;
        c.run(a, b, r_lo, p_lo);
        uint64_t total = c.skipped;
        for (const auto& run : c.runs) total += std::get<2>(run);
        CHECK_MESSAGE((total == b - a), "the runs and the skipped bytes cover the part exactly");
        CHECK_MESSAGE((c.skipped == kPage), "the newer page whole");
        CHECK_MESSAGE((!c.runs.empty() && std::get<0>(c.runs[0]) == 100), "the first run starts where the part does");
    }
    {   // a newer page in a later 2 MB region: the clean region before it is one step, and the runs still meet
        Case c;
        const uint64_t page = (r_lo >> kShift) + kRegion + 7;
        c.gens[page] = 20;
        c.run(r_lo, r_lo + 2 * kRegion * kPage, r_lo, p_lo);
        CHECK_MESSAGE((c.skipped == kPage), "one page left");
        CHECK_MESSAGE((c.runs.size() == 2), "one run before it (the clean region and the pages after), one after");
        if (c.runs.size() == 2) CHECK_MESSAGE((std::get<2>(c.runs[0]) == (kRegion + 7) * kPage), "the first run spans the clean region");
    }
    {   // a newer page the caller still counts current (a bare entry's, as mirror_sync keeps it) is inherited
        Case c;
        const uint64_t page = (r_lo >> kShift) + 3;
        c.gens[page] = 11;
        c.kept[page] = true;
        c.gens[page + 1] = 11;
        c.run(r_lo, r_lo + 16 * kPage, r_lo, p_lo);
        CHECK_MESSAGE((c.skipped == kPage), "only the newer page not kept is left to guest memory");
        CHECK_MESSAGE((c.runs.size() == 2 && std::get<2>(c.runs[0]) == 4 * kPage), "the kept page joins the run before it");
    }
}

struct GuestPool { uint64_t lo, hi; };

TEST_CASE("the import trim's rules") {
    using namespace mirror_trim;
    const uint64_t MB = 1ull << 20, chunk = 4 * MB;
    {   // the Market entered from Hyrule Field: the field's 224 MB import with the Market's 45 MB pool inside it
        const uint64_t lo = 0x108c000000, hi = 0x109a000000;
        const std::vector<GuestPool> pools{{0x1000000000, 0x1001000000}, {0x108c711000, 0x108c711000 + 45 * MB}, {0x10a0000000, 0x10a1000000}};
        const auto parts = live(lo, hi, chunk, kJoin, pools);
        CHECK(parts.size() == 1);
        CHECK((parts[0].lo == 0x108c400000 && parts[0].hi == 0x108f800000));   // (out to its 4 MB chunks)
        CHECK(bytes(parts) == 52 * MB);
        CHECK(worth(hi - lo, parts));
    }
    {   // an import its game pools fill, or nearly: left alone
        const uint64_t lo = 0x1178400000, hi = lo + 104 * MB;
        const std::vector<GuestPool> full{{lo + 0x1000, hi - 0x1000}};
        CHECK(!worth(hi - lo, live(lo, hi, chunk, kJoin, full)));
        const std::vector<GuestPool> nearly{{lo, lo + 88 * MB}};   // (16 MB dead: under kMinDead)
        CHECK(!worth(hi - lo, live(lo, hi, chunk, kJoin, nearly)));
        const std::vector<GuestPool> fifth{{lo, lo + 500 * MB}};   // (a pool past its end: clipped to the import)
        CHECK(bytes(live(lo, hi, chunk, kJoin, fifth)) == hi - lo);
    }
    {   // a large import with a small dead share: at least kMinDead, but under a quarter
        const uint64_t lo = 0x7fb0000000, hi = lo + 200 * MB;
        const std::vector<GuestPool> pools{{lo, lo + 160 * MB}};
        const auto parts = live(lo, hi, chunk, kJoin, pools);
        CHECK((bytes(parts) == 160 * MB && !worth(hi - lo, parts)));
    }
    {   // no game pool in it at all: nothing binds it, its mirror goes by the idle rules, not here
        const uint64_t lo = 0x1072c00000, hi = lo + 68 * MB;
        const std::vector<GuestPool> pools{{0x1000000000, 0x1001000000}, {hi, hi + 8 * MB}, {lo - 8 * MB, lo}};
        const auto parts = live(lo, hi, chunk, kJoin, pools);
        CHECK((parts.empty() && !worth(hi - lo, parts)));
    }
    {   // live parts: near ones are one import, far ones their own; overlapping game pools count once
        const uint64_t lo = 0x7f00000000, hi = lo + 256 * MB;
        const std::vector<GuestPool> pools{{lo + 1 * MB, lo + 9 * MB},     // (chunks 0..12 MB)
                                           {lo + 2 * MB, lo + 6 * MB},     // (inside the first)
                                           {lo + 18 * MB, lo + 19 * MB},   // (chunk 16..20: 4 MB from the first part, joined)
                                           {lo + 100 * MB, lo + 110 * MB}, // (chunks 100..112: far)
                                           {lo + 250 * MB, lo + 300 * MB}};   // (clipped at the import's end)
        const auto parts = live(lo, hi, chunk, kJoin, pools);
        CHECK(parts.size() == 3);
        CHECK((parts[0].lo == lo && parts[0].hi == lo + 20 * MB));
        CHECK((parts[1].lo == lo + 100 * MB && parts[1].hi == lo + 112 * MB));
        CHECK((parts[2].lo == lo + 248 * MB && parts[2].hi == hi));
        CHECK((bytes(parts) == 40 * MB && worth(hi - lo, parts)));
        // with a join of 0 the two near parts stay apart; touching ones are still one
        CHECK(live(lo, hi, chunk, 0, pools).size() == 4);
    }
    {   // too many live parts: each would be an import of its own
        const uint64_t lo = 0x7e00000000, hi = lo + 512 * MB;
        std::vector<GuestPool> pools;
        for (uint64_t i = 0; i < 6; i++) pools.push_back({lo + i * 64 * MB, lo + i * 64 * MB + 4 * MB});
        const auto parts = live(lo, hi, chunk, kJoin, pools);
        CHECK((parts.size() == 6 && !worth(hi - lo, parts)));
    }
    {   // no chunks (imports by whole pool): nothing to trim to
        const std::vector<GuestPool> pools{{0x1000, 0x2000}};
        CHECK(live(0, 64 * MB, 0, kJoin, pools).empty());
    }
    // the wait grows fourfold each time a range is trimmed again, then it is left alone
    CHECK((wait(0) == kWait && wait(1) == 4 * kWait && wait(2) == 16 * kWait && wait(kMaxTrims) == 0 && wait(200) == 0));
    // a range's trims count only while they are recent: a scene change minutes later starts over
    CHECK((counted(2, 100) == 2 && counted(3, kForget) == 3 && counted(3, kForget + 1) == 0 && counted(0, 5) == 0));
    CHECK((wait(counted(kMaxTrims, 1000)) == 0 && wait(counted(kMaxTrims, kForget + 1)) == kWait));
    // only while VRAM is short
    CHECK((!pressed(5000 * MB, 7000 * MB) && pressed(5700 * MB, 7000 * MB) && !pressed(5700 * MB, 0)));
}

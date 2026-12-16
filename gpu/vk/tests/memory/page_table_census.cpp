// The guest pools the page table cannot reach (page_table_census.h): named as they come (the first 30), summed at close,
// and RX_VK_GP_TABLE's cover of a binding's pages, with PR #2103's L1 cases and a model of the renderer's memory.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/page_table_census.h"
#include "gpu/vk/eden/shader_recompiler/backend/spirv/guest_page_fast32.h"
#include <functional>

using namespace mkwvk;
struct GuestPool { uint64_t lo, hi; };
constexpr uint64_t KB = 1ull << 10, MB = 1ull << 20, GB = 1ull << 30;
using Entries = std::vector<uint64_t>;
static auto setter(Entries& e) {
    return [&e](uint64_t lo, uint64_t hi, uint64_t address) {
        page_table_runs(lo, hi, address, [&](uint64_t first, uint64_t count, uint64_t at) {
            for (uint64_t i = 0; i < count; i++) e[first + i] = at ? at + (i << 12) : 0;
        });
    };
}
static std::string pool_line(uint64_t lo, uint64_t hi, const char* size, const char* part = nullptr) {
    char b[256];
    if (part) std::snprintf(b, sizeof b, "vk: page table: pool %#llx..%#llx (%s) is partly outside its windows (%s of it): a pointer into "
                            "those bytes that no bound buffer holds reads 0", (unsigned long long)lo, (unsigned long long)hi, size, part);
    else std::snprintf(b, sizeof b, "vk: page table: pool %#llx..%#llx (%s) is outside its windows: a pointer into it that no bound "
                       "buffer holds reads 0", (unsigned long long)lo, (unsigned long long)hi, size);
    return b;
}

TEST_CASE("the census's windows are the shaders'") {
    uint64_t first = 0;
    for (int i = 0; i < 3; i++) {
        CHECK(kPageWindows[i].base == Shader::Backend::SPIRV::kGuestPageWindows[i].base);
        CHECK(kPageWindows[i].bytes == Shader::Backend::SPIRV::kGuestPageWindows[i].bytes);
        CHECK(kPageWindows[i].first == first);
        first += kPageWindows[i].bytes >> 12;
    }
    CHECK(kPageTableEntries == first);
}

TEST_CASE("pools outside the windows are named, counted and summed") {
    CHECK(page_table_outside(0x1000000000ull, 0x1004000000ull) == 0);
    CHECK(page_table_outside(0x2000000000ull, 0x2004000000ull) == 64 * MB);
    for (uint64_t at : {0x11ffff0000ull, 0x0fffff0000ull, 0x7fffff0000ull}) CHECK(page_table_outside(at, at + 128 * KB) == 64 * KB);
    CHECK(page_table_outside(0, 512 * GB) == 488 * GB);
    CHECK((page_table_outside(0x2000000000ull, 0x2000000000ull) == 0 && page_table_outside(5, 4) == 0));
    const GuestPool in_a{0x1000000000ull, 0x1004000000ull}, across_a{0x11ffff0000ull, 0x1200010000ull},
        at_128{0x2000000000ull, 0x2004000000ull}, at_504{0x7a00000000ull, 0x7a00100000ull}, in_b{0x7f00000000ull, 0x7f40000000ull},
        across_b{0x7fffff0000ull, 0x8000010000ull};
    PageTableCensus none;
    CHECK(none.refresh(std::vector<GuestPool>{in_a, in_b}).empty());
    CHECK(none.summary("close") == "vk: page table census (close): no pool outside its windows, 64-72 GB and 496-512 GB and 1024-1028 GB "
                                   "(2 pools in the table now)");
    PageTableCensus c;
    const std::vector<GuestPool> first{in_a, across_a, at_128, at_504, in_b, across_b};
    CHECK(c.refresh(first) == std::vector<std::string>{pool_line(across_a.lo, across_a.hi, "128 KB", "64 KB"),
                                                       pool_line(at_128.lo, at_128.hi, "64.0 MB"), pool_line(at_504.lo, at_504.hi, "1.0 MB"),
                                                       pool_line(across_b.lo, across_b.hi, "128 KB", "64 KB")});
    CHECK(c.refresh(first).empty());
    CHECK((c.came == 4 && c.came_bytes == 64 * MB + 1 * MB + 128 * KB));
    std::vector<GuestPool> second{in_a, across_a, at_504, in_b, across_b};
    std::vector<std::string> named;
    for (uint64_t i = 0; i < 40; i++) {
        second.push_back({0x3000000000ull + i * MB, 0x3000000000ull + (i + 1) * MB});
        if (i < 26) named.push_back(pool_line(second.back().lo, second.back().hi, "1.0 MB"));
    }
    CHECK(c.refresh(second) == named);
    CHECK((c.came == 44 && c.named == 30 && c.outside.size() == 43));
    second.push_back(at_128);   // (back: counted again, not named past the 30)
    CHECK(c.refresh(second).empty());
    CHECK((c.came == 45 && c.outside.size() == 44 && c.most == 44 && c.pools == 46));
    CHECK(c.summary("close") == "vk: page table census (close): 45 pools outside its windows, 64-72 GB and 496-512 GB and 1024-1028 GB, "
                                "came into the pool table (the first 30 named above), 169.1 MB of them outside; at most 44 at once "
                                "(105.1 MB), 44 now of 46 pools; between 0x11ffff0000 and 0x8000010000");
}

TEST_CASE("a binding's cover looks at every page") {
    Entries e(kPageTableEntries, 0);
    auto set = setter(e);
    const uint64_t a = 0x1000000000ull;
    set(a, a + 64 * KB, 0xabc000ull);
    PageCover c = page_table_cover(e.data(), nullptr, 0, a + 4 * KB + 8, 16, 0xabc000ull + 4 * KB + 8);
    CHECK((!c.outside && c.pages == 1 && !c.wrong));
    c = page_table_cover(e.data(), nullptr, 0, a, 64 * KB, 0xabc000ull);
    CHECK((c.pages == 16 && !c.wrong));
    c = page_table_cover(e.data(), nullptr, 0, a + 60 * KB, 8 * KB, 0xabc000ull + 60 * KB);
    CHECK((c.pages == 2 && c.wrong == 1 && !c.conflicts));
    CHECK(page_table_cover(e.data(), nullptr, 0, a, 4 * KB, 0x123000ull).wrong == 1);
    set(a + 1 * MB, a + 1 * MB + 128 * 4 * KB, 0x800000ull);
    e[(1 * MB >> 12) + 67] = 0x123000ull;   // (one odd page in the middle: none sampled past)
    c = page_table_cover(e.data(), nullptr, 0, a + 1 * MB, 128 * 4 * KB, 0x800000ull);
    CHECK((c.pages == 128 && c.wrong == 1));
    CHECK(page_table_cover(e.data(), nullptr, 0, 0x2000000000ull, 4, 0x1000ull).outside);
    CHECK(page_table_cover(e.data(), nullptr, 0, 0x11fffff000ull, 8 * KB, 0x1000ull).outside);
    CHECK(page_table_cover(e.data(), nullptr, 0, ~0ull - 100, 200, 0x1000ull).outside);
    CHECK(page_table_cover(e.data(), nullptr, 0, a, 4, 0).outside);
    CHECK(!page_table_cover(e.data(), nullptr, 0, 0x10000000000ull, 4, 0x5000ull).outside);
    const PageTableRun add[] = {{16, 4, 0x123000ull}}, other[] = {{0, 1, 0x999000ull}};
    CHECK(!page_table_cover(e.data(), add, 1, a + 64 * KB, 16 * KB, 0x123000ull).wrong);
    c = page_table_cover(e.data(), other, 1, a, 4 * KB, 0xabc000ull);
    CHECK((c.wrong == 1 && c.conflicts == 1));
    const PageTableRun ordered[] = {{0, 4, 0xabc000}, {1, 2, 0}, {2, 1, 0x123000}, {0, 4, 0xabc000}};
    const unsigned wrong[] = {0, 0, 2, 2, 0};
    for (size_t prefix = 0; prefix <= 4; ++prefix) {
        CAPTURE(prefix);
        c = page_table_cover(e.data(), ordered, prefix, a + 4095, 8194, 0xabcfff);
        CHECK((c.pages == 4 && !c.outside && c.wrong == wrong[prefix] && c.conflicts == (prefix == 3)));
    }
    e[1] = 0;
    CHECK(page_table_cover(e.data(), nullptr, 0, a, 16 * KB, 0xabc000).wrong == 1);
}

TEST_CASE("PR #2103 L1: a pool at 506 GB is mapped, a virtual pool's buffer reads once covered") {
    Entries e(kPageTableEntries, 0);
    auto set = setter(e);
    auto reads = [&](uint64_t at) -> uint64_t {
        const int64_t i = page_table_index(at);
        return i < 0 || !e[(size_t)i] ? 0 : e[(size_t)i] + (at & 0xFFF);
    };
    const uint64_t pool = 0x7e95460000ull, pool_mem = 0x40000000ull;
    CHECK(page_table_outside(pool, pool + 1 * MB) == 0);
    set(pool, pool + 1 * MB, pool_mem);
    CHECK(!page_table_cover_wanted(pool + 64 * KB, false));
    for (uint64_t at = pool; at < pool + 1 * MB; at += 256) CHECK(reads(at) == pool_mem + (at - pool));
    const uint64_t v = 0x10001ef0600ull, vn = 1843200, backing = 0x40800600ull;   // (program 26fe0c70ab9fc547's binding)
    CHECK(page_table_cover_wanted(v, false));
    for (uint64_t at = v; at < v + vn; at += 4096) CHECK(reads(at) == 0);
    const PageCover before = page_table_cover(e.data(), nullptr, 0, v, vn, backing);
    CHECK((!before.outside && before.wrong == before.pages && before.pages == 451));
    set(v, v + vn, backing);
    CHECK(!page_table_cover(e.data(), nullptr, 0, v, vn, backing).wrong);
    for (uint64_t at = v; at < v + vn; at += 64) CHECK(reads(at) == backing + (at - v));
    CHECK(page_table_cover(e.data(), nullptr, 0, 0x2000000000ull, 4096, 0x1000ull).outside);
    CHECK((page_table_cover_wanted(0x2000000000ull, true) && !page_table_cover_wanted(0x2000000000ull, false)));
}

TEST_CASE("model: every binding's bytes are found through the table at its own memory") {
    uint64_t rng = 0x9e3779b97f4a7c15ull;
    auto next = [&]() { rng += 0x9e3779b97f4a7c15ull; uint64_t z = rng; z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
                        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull; return z ^ (z >> 31); };
    struct Pool { uint64_t lo, hi, address, mirror; };
    std::vector<Pool> pools;
    uint64_t device = 0x100000000ull;
    auto take = [&](uint64_t bytes) { const uint64_t at = device; device += (bytes + 0xFFFFull) & ~0xFFFull; return at; };
    Entries e(kPageTableEntries, 0);
    std::vector<PageTableRun> pending;
    auto set = [&](uint64_t lo, uint64_t hi, uint64_t address) {
        page_table_runs(lo, hi, address, [&](uint64_t first, uint64_t count, uint64_t at) { pending.push_back({first, count, at}); });
    };
    auto submit = [&]() {
        for (const PageTableRun& r : pending)
            for (uint64_t i = 0; i < r.count; i++) e[r.first + i] = r.address ? r.address + (i << 12) : 0;
        pending.clear();
    };
    for (uint64_t lo : {0x1000000000ull, 0x1080000000ull, 0x11f0000000ull, 0x7c00000000ull, 0x7e95460000ull, 0x7fff000000ull}) {
        const uint64_t bytes = (1 + next() % 64) * 64 * KB;
        pools.push_back({lo, lo + bytes, take(bytes), 0});
        set(lo, lo + bytes, pools.back().address);
    }
    submit();
    std::vector<uint64_t> vmap(256, 0);
    auto reads_at = [&](uint64_t guest) -> uint64_t {
        for (const Pool& p : pools)
            if (guest >= p.lo && guest < p.hi) return (p.mirror ? p.mirror : p.address) + (guest - p.lo);
        return 0;
    };
    struct Bound { uint64_t gpu, n, address; };
    int bindings = 0, written = 0;
    for (int round = 0; round < 400; round++) {
        for (int k = 0; k < 3; k++) {
            Pool& p = pools[next() % pools.size()];
            const uint64_t what = next() % 3;
            if (what == 0) {   // (a mirror made or given back: the table follows)
                p.mirror = p.mirror ? 0 : take(p.hi - p.lo);
                set(p.lo, p.hi, p.mirror ? p.mirror : p.address);
            } else if (what == 1) {   // (a virtual page mapped onto a guest page, or unmapped)
                const Pool& q = pools[next() % pools.size()];
                vmap[next() % vmap.size()] = next() % 4 ? (q.lo + ((next() % ((q.hi - q.lo) >> 12)) << 12)) : 0;
            }
        }
        std::vector<Bound> bound;
        for (int k = 0; k < 6; k++) {
            Bound b{};
            if (next() % 3) {
                const Pool& p = pools[next() % pools.size()];
                const uint64_t off = (next() % (p.hi - p.lo)) & ~15ull, room = p.hi - p.lo - off;
                b.gpu = p.lo + off, b.n = std::max<uint64_t>(16, std::min<uint64_t>(room, 16 + next() % (96 * KB)) & ~15ull);
                b.address = reads_at(b.gpu);
            } else {
                const uint64_t i = next() % vmap.size();
                if (!vmap[i]) continue;
                const uint64_t off = (next() % 4096) & ~15ull;
                b.gpu = 0x10000000000ull + (i << 12) + off, b.n = std::max<uint64_t>(16, (4096 - off) & ~15ull);
                b.address = reads_at(vmap[i] + off);
            }
            const PageCover c = page_table_cover(e.data(), pending.data(), pending.size(), b.gpu, b.n, b.address);
            CHECK((!c.outside && !c.conflicts));
            if (b.gpu < 0x10000000000ull) CHECK(!c.wrong);
            else if (c.wrong) set(b.gpu, b.gpu + b.n, b.address), written++;
            CHECK(!page_table_cover(e.data(), pending.data(), pending.size(), b.gpu, b.n, b.address).wrong);
            bound.push_back(b);
            bindings++;
        }
        submit();
        for (const Bound& b : bound)
            for (uint64_t at = b.gpu; at < b.gpu + b.n; at += 512) {
                const int64_t i = page_table_index(at);
                REQUIRE(i >= 0);
                CHECK((e[(size_t)i] && e[(size_t)i] + (at & 0xFFF) == b.address + (at - b.gpu)));
            }
    }
    CHECK((bindings > 1000 && written > 50));
}

TEST_CASE("the renderer keeps the table and the census as the rules say") {
    const std::string memory = read_repo_file("gpu/vk/vk_memory.cpp"), draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string setter_fn = src_block(memory, "void guest_pages_set(");
    CHECK(src_has(setter_fn, "page_table_runs(lo, hi, address,"));
    CHECK(!src_has(setter_fn, "0x1000000000"));   // (its windows are kPageWindows, no literal of its own)
    CHECK(src_has(src_block(memory, "uint64_t memory_guest_pages("), "const uint64_t bytes = kPageTableEntries * 8;"));
    const std::string sync = src_block(memory, "void memory_sync(");
    CHECK(src_at(sync, "page_census_mu") < src_at(sync, "page_census.refresh(next)"));
    CHECK(src_at(sync, "page_census.refresh(next)") < src_at(sync, "guest_pools.swap(next);"));
    const std::string log = src_block(memory, "void page_table_census_log(const char* when)");
    CHECK((src_has(log, "page_census_mu") && src_has(log, "page_census.summary(when)")));
    const std::string cover = src_block(draw, "void gp_table_cover(");
    CHECK((src_has(cover, "page_table_cover_wanted(base, every)") && src_has(cover, "memory_table_cover(base, n, address)")));
    CHECK(src_at(draw, "if ((b || sp) && wide_n) {") < src_at(draw, "if (b) gp_table_cover(p.key, st, base, n, b);"));
}

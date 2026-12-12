// RX_VK_SPAN_HEAT_PLAIN (ubo_ssbo_fast.h whole, over ubo_ssbo_stubs): one random trace of lookups through a table with the
// plain add and one with the locked add: the same heat in both, the heat counted beside them, the same answers; and
// vk_draw.cpp's counting lookups pass span_heat_plain, read per recording through HOS_AB. (span_heat_lock: no lock prefix.)
#include "check.h"
#include "source_text.h"
#include <regex>
#include <random>
#include "vk_internal.h"
#include "cut/span_heat_header.inc"
using namespace mkwvk;

static ReadSpanTable plain_t{}, locked_t{};
TEST_CASE("a read span's hit adds the same heat with the plain add as with the locked one") {
    constexpr int kPools = 4;
    uint64_t heat_plain[kPools] = {}, heat_locked[kPools] = {}, want[kPools] = {};
    const uint64_t stamp = 7, cap = read_span_heat_cap();
    constexpr uint64_t kSpan = 0x400000ull, kEvery = 0x800000ull;   // (a pool's span of 4 MB every 8 MB, in each of its 1 MB buckets)
    for (int i = 0; i < kPools; i++) {
        const uint64_t lo = 0x10000000ull + (uint64_t)i * kEvery, hi = lo + kSpan;
        for (uint64_t at = lo; at < hi; at += 0x100000ull) {
            plain_t.insert(at, ReadSpan{lo, hi, lo, (VkBuffer)(0x100 + i), stamp, &heat_plain[i]});
            locked_t.insert(at, ReadSpan{lo, hi, lo, (VkBuffer)(0x100 + i), stamp, &heat_locked[i]});
        }
    }
    std::mt19937_64 rng(11);
    uint64_t hits = 0, capped = 0;
    for (int n = 0; n < 200000; n++) {
        const int i = (int)(rng() % kPools);
        const uint64_t lo = 0x10000000ull + (uint64_t)i * kEvery;
        const uint64_t addr = lo + rng() % kSpan;
        // (now and then 1.5 MB: past the heat's cap, and often past the span's end)
        const uint64_t size = rng() % 50 == 0 ? 0x180000ull : 1 + rng() % 0x8000;
        const bool count = rng() % 10 != 0;
        BufferRef a, b;
        const bool ha = plain_t.lookup(addr, size, stamp, a, count, true);
        const bool hb = locked_t.lookup(addr, size, stamp, b, count, false);
        CHECK(ha == hb);
        CHECK((a.buffer == b.buffer && a.offset == b.offset && a.size == b.size));
        const bool inside = addr + size <= lo + kSpan;
        if (inside && size > cap) capped++;
        CHECK(ha == inside);
        if (ha) {
            hits++;
            CHECK((a.buffer == (VkBuffer)(0x100 + i) && a.offset == addr - lo));
            if (count) want[i] += size < cap ? size : cap;
        }
    }
    for (int i = 0; i < kPools; i++) CHECK((heat_plain[i] == heat_locked[i] && heat_plain[i] == want[i]));
    CHECK((hits > 100000 && capped > 100));
}

TEST_CASE("every counting lookup passes span_heat_plain; the switch is read per recording through HOS_AB") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::regex call(R"(tl_read_span_table\.lookup\(([^;]*?)\)\)?[;)])");
    int calls = 0;
    for (std::sregex_iterator it(draw.begin(), draw.end(), call), end; it != end; ++it, ++calls) {
        std::vector<std::string> parts;
        std::stringstream args((*it)[1].str());
        for (std::string p; std::getline(args, p, ',');) parts.push_back(std::regex_replace(p, std::regex(R"(^\s+|\s+$)"), ""));
        const bool counts = parts.size() < 5 || parts[4] != "false";
        CHECK_MESSAGE((!counts || (parts.size() >= 6 && parts[5] == "span_heat_plain")), "a counting lookup without span_heat_plain: ",
                      (*it)[1].str());
    }
    CHECK(calls > 0);
    CHECK(src_has(src_block(draw, "void draw_begin_recording("), "span_heat_plain_begin_recording();"));
    CHECK(src_has(src_block(draw, "void span_heat_plain_begin_recording() {"), "host->ab_value(\"RX_VK_SPAN_HEAT_PLAIN\", env)"));
    CHECK(src_has(draw, "thread_local bool span_heat_plain = true;"));
}

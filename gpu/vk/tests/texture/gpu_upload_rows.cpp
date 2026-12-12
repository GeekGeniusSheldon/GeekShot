// Run the renderer's band planner and the shader's early exit on rounded workgroups.
#include "check.h"
#include "std_all.h"

using Ranges = std::vector<std::pair<uint64_t, uint64_t>>;
struct Texture {
    bool uploaded = true, image_empty = false, sparse = false, gpu_written = false;
    uint64_t retry_frame = 0;
};
#include "cut/gpu_upload_rows.inc"

TEST_CASE("A draw, retry or kill switch keeps the whole upload") {
    Texture t;
    CHECK(can_upload_part(t, false));
    CHECK_FALSE(can_upload_part(t, true));
    t.gpu_written = true;
    CHECK_FALSE(can_upload_part(t, false));
    t.gpu_written = false;
    t.retry_frame = 9;
    CHECK_FALSE(can_upload_part(t, false));
}

TEST_CASE("Whole GPU uploads start at zero and identical layers share a dispatch") {
    LevelGeo g{};
    g.tw = 16;
    g.th = 64;
    g.swizzled = 4096;
    Ranges full{{0, 64 * 4096}};
    auto check = [&](const Ranges* dirty, unsigned y, unsigned rows, unsigned z, unsigned n) {
        UnswizzlePush pc{};
        unsigned calls = 0;
        unswizzle_windows(g, 4096, 64, 4, dirty, [&](auto first, auto height, auto layer, auto count) {
            ++calls;
            unswizzle_window(pc, first, height, layer);
            CHECK(pc.origin[0] == 0);
            CHECK(pc.origin[1] == y);
            CHECK(pc.origin[2] == z);
            CHECK(pc.destination[1] == int(y));
            CHECK(pc.destination[2] == int(z));
            CHECK(pc.band_rows == rows);
            CHECK(count == n);
        });
        CHECK(calls == 1);
    };
    check(nullptr, 0, 64, 0, 64);
    check(&full, 0, 64, 0, 64);
    Ranges two{{4608, 4610}, {8704, 8706}};
    check(&two, 8, 8, 1, 2);
}

TEST_CASE("two short upload bands leave intervening and trailing texels alone") {
    LevelGeo g{};
    g.tw = 16;
    g.th = 58;
    g.td = 1;
    const auto geom = row_geom(g, 4);
    REQUIRE(geom.row_bytes == 512);
    constexpr uint64_t base = 4096;
    Ranges dirty{{base + 512, base + 520}};
    join_ranges(dirty, {{base + 520, base + 540}, {base + 2048, base + 2049}});
    REQUIRE(dirty.size() == 2);
    CHECK(dirty.front().second == base + 540);
    uint64_t bytes = 0;
    auto runs = dirty_runs(g, geom, base, 4096, 4, &dirty, false, &bytes);
    std::array<unsigned, 80> writes{};
    for (auto [row, count] : runs) {
        const auto [first, band_rows] = unswizzle_band(g, geom, row, count);
        for (uint32_t y = 0; y < (band_rows + 31) / 32 * 32; ++y) {
            auto invoke = [&] {
                struct { uint32_t y; } gl_GlobalInvocationID{y};
#include "cut/gpu_upload_limit.inc"
                ++writes.at(first + y);
            };
            invoke();
        }
    }
    for (size_t i = 0; i < writes.size(); ++i)
        CHECK(writes[i] == unsigned((8 <= i && i < 16) || (32 <= i && i < 40)));
    CHECK(bytes == 16 * 16 * 4);
    dirty = {{base + 3584, base + 4096}};
    runs = dirty_runs(g, geom, base, 4096, 4, &dirty, false, &bytes);
    REQUIRE(runs.size() == 1);
    CHECK(bytes == 2 * 16 * 4);
    dirty_runs(g, geom, base, 4096, 4, nullptr, true, &bytes);
    CHECK(bytes == 58 * 16 * 4);
}

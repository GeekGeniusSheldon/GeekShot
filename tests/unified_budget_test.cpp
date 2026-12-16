// The GPU's memory allowed on unified memory (gpu/vk/unified_budget.h), with made-up heaps and RAM sizes and run 22's numbers:
// tests/test_unified_budget.py compiles and runs this. No game, no GPU.
#include "../gpu/vk/unified_budget.h"
#include "../gpu/vk/vram_compact.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

namespace {

// (VkPhysicalDeviceMemoryProperties' fields, as unified() reads them)
struct Heap { uint64_t size; uint32_t flags; };
struct Type { uint32_t propertyFlags; uint32_t heapIndex; };
struct Props {
    uint32_t memoryTypeCount = 0;
    Type memoryTypes[32]{};
    uint32_t memoryHeapCount = 0;
    Heap memoryHeaps[16]{};
};
constexpr uint32_t DL = unified_budget::kDeviceLocal, HV = unified_budget::kHostVisible, HC = unified_budget::kHostCoherent;
constexpr uint32_t HCACHED = 0x8, LAZY = 0x10;   // (VK_MEMORY_PROPERTY_HOST_CACHED_BIT, _LAZILY_ALLOCATED_BIT)
constexpr uint64_t MB = unified_budget::kMB, GB = unified_budget::kGB;

Props props(std::initializer_list<Heap> heaps, std::initializer_list<Type> types) {
    Props p;
    for (const Heap& h : heaps) p.memoryHeaps[p.memoryHeapCount++] = h;
    for (const Type& t : types) p.memoryTypes[p.memoryTypeCount++] = t;
    return p;
}

unified_budget::Inputs inputs(uint64_t driver_mb, uint64_t used_mb, uint64_t physical_mb, uint64_t footprint_mb, uint64_t available_mb) {
    unified_budget::Inputs in;
    in.driver = driver_mb * MB, in.used = used_mb * MB, in.physical = physical_mb * MB;
    in.footprint = footprint_mb * MB, in.available = available_mb * MB, in.known = true;
    return in;
}

/// What vram_usage answers: the driver's allowance everywhere, unified_budget's on unified memory (vk_vma.cpp)
uint64_t answered(bool apple_unified, const unified_budget::Inputs& in) {
    return apple_unified ? unified_budget::compute(in).allowed : in.driver;
}

}  // namespace

int main() {
    using unified_budget::compute;
    // ---- unified(): which devices' memory is the RAM ----
    // MoltenVK 1.4.2 on Apple silicon (MVKDevice.mm initMemoryProperties): one device-local heap the size of RAM; private,
    // shared (device-local, host-visible, coherent) and memoryless types in it. Run 22's M4 Max: 64 GB
    const Props m4max = props({{64 * GB, unified_budget::kHeapDeviceLocal}}, {{DL, 0}, {DL | HV | HC, 0}, {DL | LAZY, 0}});
    CHECK(unified_budget::unified(m4max));
    // the same on a 16 GB Mac, and with the memoryless type missing (no Apple1 family)
    CHECK(unified_budget::unified(props({{16 * GB, unified_budget::kHeapDeviceLocal}}, {{DL, 0}, {DL | HV | HC, 0}})));
    // MoltenVK on a Mac with a discrete GPU: a second heap for shared memory, not device-local
    CHECK(!unified_budget::unified(props({{8 * GB, unified_budget::kHeapDeviceLocal}, {32 * GB, 0}},
                                         {{DL, 0}, {HV | HC, 1}, {DL | HV, 0}})));
    // an RTX 4090 on Windows or Linux, resizable BAR on: a device-local, host-visible type, but a system heap besides
    CHECK(!unified_budget::unified(props({{24 * GB, unified_budget::kHeapDeviceLocal}, {48 * GB, 0}, {256 * MB, unified_budget::kHeapDeviceLocal}},
                                         {{DL, 0}, {HV | HC, 1}, {HV | HC | HCACHED, 1}, {DL | HV | HC, 2}})));
    // a Linux iGPU (RADV): a device-local carve-out and the system heap: not this rule's (its own, vk_texture.cpp's integrated budget)
    CHECK(!unified_budget::unified(props({{2 * GB, unified_budget::kHeapDeviceLocal}, {30 * GB, 0}},
                                         {{DL, 0}, {HV | HC, 1}, {DL | HV | HC, 0}})));
    // a device-local heap with no host-visible type in it, and no heap at all
    CHECK(!unified_budget::unified(props({{64 * GB, unified_budget::kHeapDeviceLocal}}, {{DL, 0}, {DL | LAZY, 0}})));
    CHECK(!unified_budget::unified(Props{}));

    // ---- the reserve and the headroom, by RAM ----
    CHECK(unified_budget::reserve(64 * GB) == 16 * GB && unified_budget::headroom(64 * GB) == 8 * GB);
    CHECK(unified_budget::reserve(128 * GB) == 32 * GB && unified_budget::headroom(128 * GB) == 16 * GB);
    CHECK(unified_budget::reserve(16 * GB) == 8 * GB && unified_budget::headroom(16 * GB) == 2 * GB);   // (the floors)
    CHECK(unified_budget::reserve(8 * GB) == 8 * GB && unified_budget::headroom(8 * GB) == 2 * GB);

    // ---- run 22 (reports/2026-11-14-mac-startup-22.md): the driver allowed 53,084 MB of 65,536; the renderer's own heap line
    // and the 1 s samples (r22-mem-samples.tsv: the GPU's in-use memory, the game's footprint, free + file + purgeable) ----
    // At the title, 1.5 s before the A: 20,860 MB in use (vk: memory heaps), footprint 33,593 MB, 11,731 MB available
    {
        const auto in = inputs(53084, 20860, 65536, 33593, 11731);
        const auto b = compute(in);
        CHECK(b.cpu == 12733 * MB);                                   // (the guest, the translated programs, the heaps)
        CHECK(b.by_ram == (65536 - 12733 - 16384) * MB);              // 36,419 MB
        CHECK(b.by_free == (20860 + 11731 - 8192) * MB);              // 24,399 MB
        CHECK(b.allowed == 24399 * MB && b.applied);
        // the title is not short yet (85% of the allowance): nothing given back for it
        CHECK(!unified_budget::short_of(in.used, b.allowed));
        CHECK(!vram_compact::pressed(in.used, answered(false, in)) && !vram_compact::pressed(in.used, answered(true, in)));
    }
    // 1.5 s after the A: 28,559 MB in use, footprint 43,734 MB, 6,814 MB available, the pressure still normal. The driver's
    // allowance said 54%: no rule gave anything back. The unified one says past it
    {
        const auto in = inputs(53084, 28559, 65536, 43734, 6814);
        const auto b = compute(in);
        CHECK(b.allowed == (28559 + 6814 - 8192) * MB);               // 27,181 MB: by what is available
        CHECK(!vram_compact::pressed(in.used, answered(false, in)));  // (before: 54% of 53,084)
        CHECK(vram_compact::pressed(in.used, answered(true, in)));    // (after: 105% of 27,181)
        CHECK(!unified_budget::short_of(in.used, answered(false, in)) && unified_budget::short_of(in.used, answered(true, in)));
    }
    // 3.5 s after: critical pressure, 40,222 MB in use, footprint 54,970 MB, 1,831 MB available
    {
        const auto in = inputs(53084, 40222, 65536, 54970, 1831);
        const auto b = compute(in);
        CHECK(b.by_ram == (65536 - (54970 - 40222) - 16384) * MB);   // 34,404 MB
        CHECK(b.by_free == (40222 + 1831 - 8192) * MB);               // 33,861 MB
        CHECK(b.allowed == 33861 * MB);
        // the textures' 90% rule (vk_texture.cpp) takes the excess off their budget: all of a cache of 117 MB
        const uint64_t over = in.used - b.allowed / 10 * 9;
        CHECK(over > 117 * MB);
        CHECK(in.used <= answered(false, in) / 10 * 9);   // (before: under the driver's 90% line, 47,775 MB: nothing evicted)
    }
    // 44 s after: 53,263 MB, the driver's own allowance reached (the device lost a second later)
    {
        const auto in = inputs(53084, 53263, 65536, 70746, 773);
        CHECK(compute(in).allowed < in.used && unified_budget::short_of(in.used, compute(in).allowed));
    }

    // ---- the floor, the driver's allowance as a ceiling, unknown inputs ----
    // a 16 GB Mac with the guest's 12 GB: the RAM's term goes to nothing; the allowance stays 1 GB, never 0 (unknown to the rules)
    {
        const auto b = compute(inputs(10240, 2048, 16384, 14336, 1024));
        CHECK(b.by_ram == 0 && b.allowed == 1 * GB && b.applied);
    }
    // a driver that allows less than the floor: the driver's
    CHECK(compute(inputs(512, 100, 16384, 14336, 0)).allowed == 512 * MB);
    // a quiet 128 GB Mac: the driver's allowance is the least (Metal's 75% of RAM), so it stands
    {
        const auto b = compute(inputs(96000, 4096, 131072, 6144, 110000));
        CHECK(b.by_ram == (131072 - 2048 - 32768) * MB && b.by_free == (4096 + 110000 - 16384) * MB);
        CHECK(b.allowed == 96000 * MB && !b.applied);
    }
    // no VK_EXT_memory_budget (driver 0): the unified allowance alone
    {
        const auto b = compute(inputs(0, 20860, 65536, 33593, 11731));
        CHECK(b.allowed == 24399 * MB && b.applied);
    }
    // the system's memory unread (known false): the driver's, as before
    {
        auto in = inputs(53084, 20860, 65536, 33593, 11731);
        in.known = false;
        CHECK(compute(in).allowed == 53084 * MB && !compute(in).applied);
    }
    // the footprint read below the GPU's count (private heaps not yet backed are counted by Metal, not by the footprint): no CPU
    // memory, no wrap
    CHECK(compute(inputs(53084, 20860, 65536, 18000, 11731)).cpu == 0);

    // ---- the line: the first; then a move of 1 GB of the allowance or the use, at most one a second ----
    CHECK(unified_budget::line_due(true, 0, 0, 0, 0, 0));
    CHECK(!unified_budget::line_due(false, 24399 * MB, 20860 * MB, 24399 * MB, 20860 * MB, 60000));   // (nothing moved)
    CHECK(!unified_budget::line_due(false, 24399 * MB, 23683 * MB, 24399 * MB, 20860 * MB, 500));     // (too soon)
    CHECK(unified_budget::line_due(false, 24399 * MB, 23683 * MB, 24399 * MB, 20860 * MB, 1000));     // (+2.8 GB in use)
    CHECK(unified_budget::line_due(false, 23000 * MB, 20860 * MB, 24399 * MB, 20860 * MB, 1000));     // (-1.4 GB allowed)
    CHECK(!unified_budget::line_due(false, 24000 * MB, 21500 * MB, 24399 * MB, 20860 * MB, 5000));    // (under 1 GB each)
    // ---- short: past 90% of the allowance, never without one ----
    CHECK(!unified_budget::short_of(21959 * MB, 24399 * MB) && unified_budget::short_of(21960 * MB, 24399 * MB));
    CHECK(!unified_budget::short_of(60000 * MB, 0));
    // ---- the gates: the system's memory read at the first ask, whatever steady_clock's epoch, then at most every kReadMs ----
    // (run 23, 552cc3d4: the read and the presents' watch started from INT64_MIN; now - INT64_MIN overflowed to a large negative
    // number, never >= 100, so the system's memory was never read: "the system's memory unread" on all 11 lines. The same sum,
    // made with unsigned arithmetic so the test itself is defined, for clocks since boot of 1 s and of run 22's 568,435 s)
    for (const int64_t boot_ms : {int64_t{1000}, int64_t{568435968}}) {
        const int64_t old_gap = (int64_t)((uint64_t)boot_ms - (uint64_t)INT64_MIN);
        CHECK(old_gap < unified_budget::kReadMs);   // (the old gate: shut for good)
    }
    for (const int64_t start : {int64_t{0}, int64_t{1000}, int64_t{568435968}, int64_t{-5}}) {
        unified_budget::Gate g;
        CHECK(g.take(start, unified_budget::kReadMs));          // (open at the first ask)
        CHECK(!g.take(start + 50, unified_budget::kReadMs));    // (not again within 100 ms)
        CHECK(!g.take(start + 99, unified_budget::kReadMs));
        CHECK(g.take(start + 100, unified_budget::kReadMs));    // (again at 100 ms)
        CHECK(!g.take(start + 150, unified_budget::kReadMs));
        CHECK(g.take(start + 90, unified_budget::kReadMs));     // (a clock that went back: open, not shut until it catches up)
    }
    {
        unified_budget::Gate w;   // (the presents' watch: every 250 ms)
        CHECK(w.take(568435968, unified_budget::kWatchMs) && !w.take(568435968 + 249, unified_budget::kWatchMs) &&
              w.take(568435968 + 250, unified_budget::kWatchMs));
    }
    std::printf("unified_budget: all checks passed\n");
    return 0;
}

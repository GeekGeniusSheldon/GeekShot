// (longshot, macOS) The GPU's memory the renderer allows itself on unified memory, apart from Vulkan so that
// tests/test_unified_budget.py can run it with made-up heaps and RAM sizes.
//
// On Apple silicon the GPU's memory is the Mac's RAM. MoltenVK 1.4.2 says so with one heap, device-local, the size of RAM
// (MVKDevice.mm initMemoryProperties, getVRAMSize: mvkGetSystemMemorySize), and VK_EXT_memory_budget gives that heap
// Metal's recommendedMaxWorkingSetSize as its budget and currentAllocatedSize as its use (MVKDevice.mm getMemoryProperties):
// 53,084 MB allowed of a 64 GB Mac, a fixed share whatever else holds the RAM. Every rule that gives memory back near what the
// driver allows (vk_texture.cpp's texture budget, the render targets' pool, the compaction) waited for 53 GB, while the
// process's own CPU memory (the guest's, the translated programs) and the rest of the Mac took their part of the same RAM:
// run 22 (reports/2026-11-14-mac-startup-22.md) had the GPU's memory at 19.8 GB and the process at 33.6 GB at the title, then
// 53.1 GB of GPU memory 24 s after the save's load began, wired memory at 58 of 64 GB, critical pressure and a command buffer
// Metal aborted for want of memory (kIOGPUCommandBufferCallbackErrorOutOfMemory), the device lost.
//
// Here the allowance is the least of:
// - what the driver allows (heapBudget);
// - RAM, less the process's memory that is not the GPU's (its footprint, which counts its GPU memory too, less heapUsage),
//   less a reserve for the rest of the Mac: the kernel's wired memory (5.9 GB before run 22), the Metal compiler services
//   (3.8-5.4 GB in run 22, 10-15 GB each before they crashed in run 21) and the other programs: a quarter of RAM, 8 GB at least;
// - what the GPU holds now plus what the system has available now (free, file-backed and purgeable pages: system_memory.h),
//   less a headroom kept available: an eighth of RAM, 2 GB at least. In run 22 the pressure level was normal with 6.8 GB
//   available, warning at 4.0 GB and critical at 1.8 GB (r22-mem-samples.tsv, 12:38:59-12:39:01), so 8 GB on that Mac.
//   This one follows the other programs too, and it does not depend on what the driver counts as used: past it, the
//   available memory is under the headroom.
// Nowhere else: a discrete GPU's VRAM is not the RAM, and its driver's budget already says what it allows.
#pragma once

#include <algorithm>
#include <cstdint>

namespace unified_budget {

constexpr uint64_t kMB = 1ull << 20, kGB = 1ull << 30;
// (Vulkan's values: VK_MEMORY_HEAP_DEVICE_LOCAL_BIT and VK_MEMORY_PROPERTY_{DEVICE_LOCAL,HOST_VISIBLE,HOST_COHERENT}_BIT; vk_vma.cpp
// checks them against vulkan_core.h)
constexpr uint32_t kHeapDeviceLocal = 0x1;
constexpr uint32_t kDeviceLocal = 0x1, kHostVisible = 0x2, kHostCoherent = 0x4;

/// The device's memory is unified: every heap is device-local and a memory type is device-local, host-visible and coherent
/// (MoltenVK on Apple silicon, and on an Intel Mac's own GPU: one heap; a discrete GPU has a system heap besides). Props has
/// VkPhysicalDeviceMemoryProperties' fields
template <class Props>
bool unified(const Props& m) {
    if (!m.memoryHeapCount) return false;
    for (uint32_t h = 0; h < m.memoryHeapCount; h++)
        if (!(m.memoryHeaps[h].flags & kHeapDeviceLocal)) return false;
    constexpr uint32_t want = kDeviceLocal | kHostVisible | kHostCoherent;
    for (uint32_t t = 0; t < m.memoryTypeCount; t++)
        if ((m.memoryTypes[t].propertyFlags & want) == want) return true;
    return false;
}

/// What the rest of the Mac keeps of its RAM: a quarter, 8 GB at least (16 GB of a 64 GB Mac)
constexpr uint64_t reserve(uint64_t physical) { return std::max<uint64_t>(physical / 4, 8 * kGB); }
/// What stays available, free or file-backed: an eighth of RAM, 2 GB at least (8 GB of a 64 GB Mac)
constexpr uint64_t headroom(uint64_t physical) { return std::max<uint64_t>(physical / 8, 2 * kGB); }
/// Never less than this, or than what the driver allows when that is less: an allowance of 0 reads as unknown to the rules
constexpr uint64_t kFloor = 1 * kGB;

struct Inputs {
    uint64_t driver = 0;       // what the driver allows the device-local heaps (VK_EXT_memory_budget's heapBudget), 0: unknown
    uint64_t used = 0;         // what the process holds there (heapUsage: Metal's currentAllocatedSize on MoltenVK)
    uint64_t physical = 0;     // the Mac's RAM (hw.memsize)
    uint64_t footprint = 0;    // the process's footprint (phys_footprint): its CPU memory and its GPU memory, swapped or not
    uint64_t available = 0;    // the system's free, file-backed and purgeable memory
    bool known = false;        // the three above read
};

struct Budget {
    uint64_t allowed = 0;      // what the renderer goes by
    uint64_t cpu = 0;          // the process's memory that is not the GPU's: footprint less used
    uint64_t by_ram = 0;       // RAM less cpu less the reserve
    uint64_t by_free = 0;      // used plus available less the headroom
    uint64_t reserve = 0, headroom = 0;
    bool applied = false;      // less than the driver allows
};

constexpr uint64_t minus(uint64_t a, uint64_t b) { return a > b ? a - b : 0; }

inline Budget compute(const Inputs& in) {
    Budget b;
    b.allowed = in.driver;
    if (!in.known || !in.physical) return b;   // (the system's memory unread: the driver's, as before)
    b.reserve = reserve(in.physical), b.headroom = headroom(in.physical);
    b.cpu = minus(in.footprint, in.used);
    b.by_ram = minus(minus(in.physical, b.cpu), b.reserve);
    b.by_free = minus(in.used + in.available, b.headroom);
    uint64_t a = std::min(b.by_ram, b.by_free);
    a = std::max(a, in.driver ? std::min(in.driver, kFloor) : kFloor);
    if (in.driver) a = std::min(a, in.driver);
    b.applied = a < in.driver || !in.driver;
    b.allowed = a;
    return b;
}

/// The GPU's memory is short: over 90% of the allowance (the share the textures' budget, the render targets' pool and the
/// compaction already give back past). Then what can be made again when needed is not kept idle: the spare capture buffers
/// and the idle staging arenas
constexpr bool short_of(uint64_t used, uint64_t allowed) { return allowed && used > allowed / 10 * 9; }

/// A new "vk: unified memory" line: the first one, then when the allowance or the use moved by kLineStep since the last line,
/// at most one every kLineMs
constexpr uint64_t kLineStep = 1 * kGB;
constexpr int64_t kLineMs = 1000;
constexpr bool line_due(bool first, uint64_t allowed, uint64_t used, uint64_t last_allowed, uint64_t last_used, int64_t ms_since) {
    if (first) return true;
    if (ms_since < kLineMs) return false;
    const uint64_t da = allowed > last_allowed ? allowed - last_allowed : last_allowed - allowed;
    const uint64_t du = used > last_used ? used - last_used : last_used - used;
    return da >= kLineStep || du >= kLineStep;
}

/// The system's memory read at most every kReadMs, the allowance asked again by the presents at most every kWatchMs
constexpr int64_t kReadMs = 100, kWatchMs = 250;

/// A gate that opens at its first ask, whatever the clock reads, then at most every `ms`: steady_clock's epoch is unspecified
/// (on macOS the time since boot). Both gates started from INT64_MIN before: now - INT64_MIN overflows (undefined; built, a
/// large negative number), so neither ever opened. Run 23 (552cc3d4) printed "the system's memory unread" on every line and
/// the driver's 53,084 MB stayed the allowance; the presents never asked again either
struct Gate {
    bool opened = false;
    int64_t last = 0;
    bool take(int64_t now, int64_t ms) {
        if (opened && now >= last && now - last < ms) return false;   // (a clock that went back opens it too)
        opened = true, last = now;
        return true;
    }
};

}  // namespace unified_budget

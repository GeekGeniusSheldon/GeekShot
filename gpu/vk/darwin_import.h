// Full host-import backing arithmetic. Guest ownership and pin counts live in the executable, not in this helper.
#pragma once
#include <cstdint>
#include <initializer_list>

namespace mkwvk::darwin_import {
struct Range { uint64_t lo = 0, hi = 0; };

inline bool rounded(uint64_t lo, uint64_t hi, uint64_t alignment, uint64_t end, Range& out) {
    if (!alignment || (alignment & (alignment - 1)) || hi <= lo || hi > end || hi > UINT64_MAX - (alignment - 1)) return false;
    out = {lo & ~(alignment - 1), (hi + alignment - 1) & ~(alignment - 1)};
    return out.hi <= end;
}
inline bool overlaps(Range a, Range b) { return a.lo < b.hi && b.lo < a.hi; }
/// The import alignment on macOS: the largest of 4 KiB, the driver's minImportedHostPointerAlignment, the process's page and
/// the page the hardware maps (the kernel's, vm_kernel_page_size). Natively all of them are 16 KiB on Apple Silicon. Under
/// Rosetta 2 the process's page is 4 KiB and MoltenVK reports 4 KiB (its sysconf(_SC_PAGESIZE)), but the GPU maps the
/// hardware's 16 KiB pages: an import edge inside one shares that page with guest bytes outside the import. 0: not a power
/// of two (refused by memory_init).
inline uint64_t alignment(uint64_t driver, uint64_t process_page, uint64_t hardware_page) {
    uint64_t a = 4096;
    for (const uint64_t x : {driver, process_page, hardware_page}) a = x > a ? x : a;
    return a & (a - 1) ? 0 : a;
}
} // namespace mkwvk::darwin_import

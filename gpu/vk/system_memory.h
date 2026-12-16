// (longshot) The system's memory as macOS gives it, for the giant compiles behind the game (precompile_handoff.h Giants and
// Board, vk_draw.cpp) and for the lines around a lost device on the Mac (vk_replay.cpp: the slow submit and slow frame lines,
// device_lost):
// - the kernel's memory pressure level, kern.memorystatus_vm_pressure_level: 1 normal, 2 warning, 4 critical (libdispatch's
//   DISPATCH_MEMORYPRESSURE_* values, the ones memory_pressure(1) and run 21's sampler read);
// - the memory available without compressing or swapping anyone's pages: free, pageable file-backed and purgeable pages
//   (vm.page_free_count + vm.page_pageable_external_count + vm.page_purgeable_count), nx2/darwin_memory.py's estimate for the
//   builder's gate (reports/2026-11-13-pr-mem-gate.md: inactive anonymous pages are not free, they must be compressed or swapped;
//   speculative pages are counted once, with the file-backed ones). Not memory_pressure's "free percentage"
//   (kern.memorystatus_level), which counts active and inactive anonymous pages as free too;
// - the kernel's page size, vm.pagesize: those counts are in its pages. hw.pagesize is the process's, 4096 under Rosetta on an
//   Apple silicon Mac whose kernel pages are 16384 (measured);
// - physical memory (hw.memsize), swap (vm.swapusage) and this process's footprint (TASK_VM_INFO phys_footprint: the renderer's
//   "private" in its vk: memory line, host/posix/psapi.h).
// Read on macOS only; elsewhere nothing is read and known stays false. No Vulkan here: tests/giant_memory_test.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif

struct SystemMemory {
    bool known = false;   // (every count below read; false elsewhere than macOS, or when a read failed)
    int level = 0;        // (1 normal, 2 warning, 4 critical)
    uint64_t available_mb = 0, physical_mb = 0, footprint_mb = 0, swap_used_mb = 0, swap_total_mb = 0;
};

/// A sysctl's unsigned value as the kernel gave it: 4 or 8 bytes, little-endian; any other length is not read
inline bool system_memory_decode(const void* p, size_t n, uint64_t* out) {
    if (n == 4) {
        uint32_t v;
        std::memcpy(&v, p, 4);
        *out = v;
        return true;
    }
    if (n == 8) {
        std::memcpy(out, p, 8);
        return true;
    }
    return false;
}

inline const char* system_memory_level_name(int level) {
    return level >= 4 ? "critical" : level >= 2 ? "warning" : level == 1 ? "normal" : "unread";
}

/// The system's memory now (macOS); known false elsewhere, or when a count could not be read
inline SystemMemory system_memory_read() {
    SystemMemory m;
#if defined(__APPLE__)
    const auto get = [](const char* name, uint64_t* out) {
        unsigned char buf[8];
        size_t n = sizeof buf;
        return sysctlbyname(name, buf, &n, nullptr, 0) == 0 && system_memory_decode(buf, n, out);
    };
    uint64_t level = 0, page = 0, free_pages = 0, file_pages = 0, purgeable = 0, physical = 0;
    if (!get("kern.memorystatus_vm_pressure_level", &level) || !get("vm.pagesize", &page) || !get("vm.page_free_count", &free_pages) ||
        !get("vm.page_pageable_external_count", &file_pages) || !get("vm.page_purgeable_count", &purgeable) ||
        !get("hw.memsize", &physical))
        return m;
    m.level = (int)level;
    m.available_mb = (free_pages + file_pages + purgeable) * page >> 20;
    m.physical_mb = physical >> 20;
    xsw_usage swap{};
    size_t n = sizeof swap;
    if (sysctlbyname("vm.swapusage", &swap, &n, nullptr, 0) == 0 && n == sizeof swap)
        m.swap_used_mb = swap.xsu_used >> 20, m.swap_total_mb = swap.xsu_total >> 20;
    task_vm_info_data_t vm{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vm, &count) == KERN_SUCCESS) m.footprint_mb = vm.phys_footprint >> 20;
    m.known = true;
#endif
    return m;
}

/// The memory in one line's words: "pressure normal, 24512 MB available, swap 21737 of 22528 MB, this process 36121 MB", or
/// nothing (out empty, 0) when unread
inline int system_memory_text(const SystemMemory& m, char* out, size_t cap) {
    if (!cap) return 0;
    out[0] = 0;
    if (!m.known) return 0;
    const int n = std::snprintf(out, cap, "pressure %s, %llu MB available, swap %llu of %llu MB, this process %llu MB",
                                system_memory_level_name(m.level), (unsigned long long)m.available_mb,
                                (unsigned long long)m.swap_used_mb, (unsigned long long)m.swap_total_mb,
                                (unsigned long long)m.footprint_mb);
    return n < 0 ? 0 : n;
}

/// For the end of a renderer line on the Mac: " [system memory: <system_memory_text>]" read now, or nothing when unread
inline int system_memory_suffix(char* out, size_t cap) {
    if (!cap) return 0;
    out[0] = 0;
    char text[200];
    if (!system_memory_text(system_memory_read(), text, sizeof text)) return 0;
    const int n = std::snprintf(out, cap, " [system memory: %s]", text);
    return n < 0 ? 0 : n;
}

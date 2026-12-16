/* macOS host-page operations. Guest addresses and dirty marks still use 4 KiB pages. */
#ifndef LONGSHOT_DARWIN_MEM_H
#define LONGSHOT_DARWIN_MEM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* mmap-style result and errno. A non-NULL address must be host-page aligned;
   an occupied range is refused, never replaced (EEXIST). */
void *darwin_mem_map(void *addr, size_t size, int protect);

/* The page the hardware maps: the kernel's (vm_kernel_page_size), at least the process's. Natively both are 16 KiB on
   Apple Silicon. Under Rosetta 2 the process's pages are 4 KiB inside 16 KiB hardware pages, and a 16 KiB page whose
   4 KiB parts belong to different memory objects cannot be given to the GPU: IOGPU refuses it as a client buffer
   (memoryDescriptorWithClientBuffer), and every host-memory import over it fails (run #29, reports/2026-11-14-rosetta-import.md). */
size_t darwin_mem_hardware_page(void);

/* [start, end)'s whole pages of `page` bytes (a power of two): [*lo, *hi), empty (*lo == *hi) when it holds none. */
static inline void darwin_mem_whole_pages(uintptr_t start, uintptr_t end, uintptr_t page, uintptr_t *lo, uintptr_t *hi) {
    const uintptr_t mask = page - 1, first = start + (-start & mask), last = end & ~mask;
    if (end <= start || first < start || first >= last) *lo = *hi = start;
    else *lo = first, *hi = last;
}

/* Zero exactly [addr, addr + size), returning its whole hardware pages (darwin_mem_hardware_page) to the OS; the rest
   is zeroed in place. Never a part of a hardware page: that would leave the page's 4 KiB parts in two memory objects
   under Rosetta (above). The caller owns writable anonymous memory and serializes its lifetime. Imported,
   shared or file-backed memory must instead be zeroed in place by its owner.
   Partial hardware pages keep their backing and every byte outside the range.
   Returns 0 on success, -1 with errno on failure. No unmap/remap gap is opened. */
int darwin_mem_discard(void *addr, size_t size);

/* Change protection at the real host granule (16 KiB on native Apple Silicon,
   4 KiB in an x86-64 process). Not independent guest-subpage protection. */
int darwin_mem_protect(void *addr, size_t size, int protect);

/* The kernel's real mapping (or hole up to the next mapping), not a guessed
   guest-window permission. base/end and protect use the host page granule. */
typedef struct {
    uintptr_t base, end;
    int mapped, protect, max_protect, shared;
} DarwinMemInfo;
int darwin_mem_query(const void *addr, DarwinMemInfo *info);

/* Executable-owned guest services, implemented ONLY in darwin_guest_mem.c.
   The shared Win32 shim resolves these from RTLD_MAIN_ONLY. No private ledger
   or fallback is allowed in a renderer/helper image. The reservation is RW and
   demand-paged; commit validates coverage without replacing/clearing backing. */
void *hos_posix_guest_reserve(void *addr, size_t size);
int hos_posix_guest_commit(void *addr, size_t size);
int hos_posix_guest_discard(void *addr, size_t size);
int hos_posix_guest_protect(void *addr, size_t size, int protect, int *old);

/* Guest offsets [lo, hi), covering the FULL outward-rounded imported backing.
   Pin returns 1 only after remapping/discard is excluded, 0 on failure. Every
   successful pin (duplicates included) needs one matching unpin after the last
   active/retired Vulkan memory owner is destroyed following GPU completion.
   Pin preserves backing identity, not bytes: ordinary frees may zero in place. */
int hos_posix_guest_import_pin(uint64_t lo, uint64_t hi);
void hos_posix_guest_import_unpin(uint64_t lo, uint64_t hi);
/* A number for guest offsets [lo, hi) that changes whenever the host replaces pages there (a discard's remap) or
   changes their protection: what a refused host-memory import is asked again on (gpu/vk/import_hold.h ImportRefusals).
   Conservative (2 MiB cells: a change near the range counts); UINT64_MAX for a range outside the window. */
uint64_t hos_posix_guest_backing_generation(uint64_t lo, uint64_t hi);

/* Optional diagnostic watches cover WHOLE native pages. The fault path takes
   no ownership mutex, calls no renderer, allocates nothing, and marks every
   affected 4 KiB dirty index. 1 = handled, 0 = not a watch, -1 = recovery failed.
   Writable cancellation still acknowledges pending diagnostic faults; explicit
   RO/NOACCESS never becomes writable through that acknowledgement. Failed
   whole-range protection preserves prior watch states. Watched ranges remain
   conservatively dirty even while disarmed/after an error. */
int hos_posix_guest_watch(const void *addr, size_t size);
int hos_posix_guest_watch_fault(const void *addr);
int hos_posix_guest_watch_rearm(void);
void hos_posix_guest_watch_mark(void);

#ifdef __cplusplus
}
#endif
#endif

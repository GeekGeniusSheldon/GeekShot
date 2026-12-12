// A texture or sampler registration kept from before the renderer started is copied from the host's copy of it
// (vk_bank.cpp descriptor_ok), not from guest memory at the same address: with the native NVN layer every address from
// 16 MB to 512 GB is a GPU address (issue 1117). Against nvn_gpu_guest and a VirtualQuery table.
#include "check.h"
#include "source_text.h"
#include <cstring>
#include "builder/rt/a64_config.h"
#include "cut/rhc_hos_defs.inc"
#include "cut/rhc_native_defs.inc"

struct nvn_vmap { uint64_t gpu, size; const uint64_t* page; };
static nvn_vmap pool;
static const nvn_vmap* vmap_find(uint64_t gpu) { return pool.size && gpu >= pool.gpu && gpu < pool.gpu + pool.size ? &pool : nullptr; }
#include "cut/rhc_gpu_guest.inc"
static uint8_t* guest_base() { return (uint8_t*)(uintptr_t)A64_HOST_BASE; }
static uint64_t guest_size() { return HOS_GUEST_SPACE; }
static uint8_t* gpu_ptr(uint64_t va, uint64_t* avail) {   // (hos_gpu_ptr, the native NVN layer's branch)
    const uint64_t g = nvn_gpu_guest(va);
    if (!g || g >= guest_size()) return nullptr;
    *avail = va < guest_size() ? guest_size() - g : VPAGE - g % VPAGE;
    return guest_base() + g;
}
static const struct Host { uint8_t* (*guest_base)(); uint64_t (*guest_size)(); uint8_t* (*gpu_ptr)(uint64_t, uint64_t*); }
    host_table{guest_base, guest_size, gpu_ptr}, *host = &host_table;
enum : uint32_t { MEM_COMMIT = 0x1000, MEM_FREE = 0x10000, PAGE_NOACCESS = 0x1, PAGE_READONLY = 0x2, PAGE_READWRITE = 0x4,
                  PAGE_WRITECOPY = 0x8, PAGE_GUARD = 0x100 };
struct MEMORY_BASIC_INFORMATION { void* BaseAddress; size_t RegionSize; uint32_t State, Protect; };
static struct Region { uintptr_t lo, hi; uint32_t protect; } region;   // (one committed region, or none)
static size_t VirtualQuery(const void* p, MEMORY_BASIC_INFORMATION* mi, size_t size) {
    if (size < sizeof *mi) return 0;
    const uintptr_t page = (uintptr_t)p & ~(uintptr_t)4095;
    const bool in = (uintptr_t)p >= region.lo && (uintptr_t)p < region.hi;
    *mi = {(void*)page, in ? region.hi - page : 4096, in ? MEM_COMMIT : MEM_FREE, in ? region.protect : PAGE_NOACCESS};
    return sizeof *mi;
}
static unsigned refusals;
static void logf(const char* f, ...) { refusals += std::strstr(f, "refused") != nullptr; }
#include "cut/rhc_descriptor_ok.inc"

static const size_t n = 24;
static const uint64_t heap_low = 0x9873eec;   // (a Windows heap address: issue 1117's log)
static const void* at(uint64_t a) { return (const void*)(uintptr_t)a; }
static void commit(uint64_t lo, uint64_t size, uint32_t protect) { region = {(uintptr_t)lo, (uintptr_t)(lo + size), protect}, refusals = 0; }

TEST_CASE("the NVN layer's pointers: a guest object's, up to the window's last bytes") {
    commit(0, 0, 0);
    CHECK(descriptor_ok(guest_base() + 0x1040000000ull, n) == guest_base() + 0x1040000000ull);
    CHECK(descriptor_ok(guest_base() + guest_size() - n, n) == guest_base() + guest_size() - n);
    CHECK(descriptor_ok(guest_base() + guest_size() - n + 1, n) == nullptr);
}

TEST_CASE("a host copy at an address the host would take for a guest one is read, not guest memory") {
    CHECK(nvn_gpu_guest(heap_low) == heap_low);
    commit(0x9870000, 0x20000, PAGE_READWRITE);
    CHECK(descriptor_ok(at(heap_low), n) == at(heap_low));
    CHECK(refusals == 0);
    static const uint64_t pages[1] = {0x1040000000ull};   // (above 1 TB: a mapped virtual pool's GPU address)
    pool = {0x1e200000000ull, VPAGE, pages};
    CHECK(nvn_gpu_guest(0x1e200000040ull) == 0x1040000040ull);
    commit(0x1e200000000ull, 0x10000, PAGE_READWRITE);
    CHECK(descriptor_ok(at(0x1e200000040ull), n) == at(0x1e200000040ull));
    pool = {};
    CHECK(nvn_gpu_guest(0x7f1234567000ull) == 0);   // (above the window: glibc's and a high-entropy Windows heap)
    for (const uint32_t protect : {PAGE_READWRITE, PAGE_READONLY}) {
        commit(0x7f1234560000ull, 0x10000, protect);
        CHECK(descriptor_ok(at(0x7f1234567000ull), n) == at(0x7f1234567000ull));
    }
}

TEST_CASE("an address with no readable memory, or a region ending inside the registration, is refused") {
    commit(0, 0, 0);
    CHECK(descriptor_ok(at(heap_low), n) == nullptr);
    CHECK(descriptor_ok(at(0x7f1234567000ull), n) == nullptr);
    CHECK(descriptor_ok(nullptr, n) == nullptr);
    CHECK(refusals == 2);
    for (const uint32_t protect : {PAGE_READWRITE | PAGE_GUARD, (uint32_t)PAGE_NOACCESS}) {
        commit(0x9870000, 0x20000, protect);
        CHECK(descriptor_ok(at(heap_low), n) == nullptr);
    }
    commit(0x9870000, 0x4000, PAGE_READWRITE);
    CHECK(descriptor_ok(at(0x9874000 - n), n) == at(0x9874000 - n));
    CHECK(descriptor_ok(at(0x9874000 - n + 1), n) == nullptr);
}

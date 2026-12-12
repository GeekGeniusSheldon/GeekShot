// A heap past its own budget no longer gets host-visible buffers (#1879: a Legion Go's 256 MB DEVICE_LOCAL | HOST_VISIBLE
// heap filled by staging arenas, then every submit refused; #947, #668): create_buffer and the page table's buffer cut from
// vk_vma.cpp/vk_memory.cpp on a stand-in VMA that places buffers as VMA does.
#include "check.h"
#include "std_all.h"

typedef int VkResult;
#define VK_SUCCESS 0
#define VK_ERROR_OUT_OF_DEVICE_MEMORY (-2)
#define VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO 12
typedef uint32_t VkBufferUsageFlags;
#define VK_BUFFER_USAGE_TRANSFER_SRC_BIT 0x1u
#define VK_BUFFER_USAGE_TRANSFER_DST_BIT 0x2u
#define VK_BUFFER_USAGE_STORAGE_BUFFER_BIT 0x20u
#define VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT 0x20000u
#define VK_MEMORY_PROPERTY_HOST_COHERENT_BIT 2u
#define VK_MEMORY_PROPERTY_HOST_CACHED_BIT 4u
#define VK_NULL_HANDLE nullptr
struct Obj { int heap = -1; uint64_t size = 0; };
typedef Obj* VkBuffer;
typedef Obj* VmaAllocation;
struct VkBufferCreateInfo { int sType; const void* pNext; uint32_t flags; uint64_t size; VkBufferUsageFlags usage; };
enum VmaMemoryUsage { VMA_MEMORY_USAGE_UNKNOWN = 0, VMA_MEMORY_USAGE_AUTO = 7, VMA_MEMORY_USAGE_AUTO_PREFER_HOST = 9 };
#define VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT 0x1u
#define VMA_ALLOCATION_CREATE_MAPPED_BIT 0x4u
#define VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT 0x100u
#define VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT 0x400u
#define VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT 0x800u
struct VmaAllocationCreateInfo { uint32_t flags; VmaMemoryUsage usage; uint32_t requiredFlags, preferredFlags, memoryTypeBits;
                                 void* pool; void* pUserData; float priority; };
struct VmaAllocationInfo { uint32_t memoryType; void* deviceMemory; uint64_t offset, size; void* pMappedData; void* pUserData; };

constexpr uint64_t kMB = 1ull << 20;
// (the Legion Go's heaps: 0 the carve-out, 1 system memory, 2 the carve-out's 256 MB window the CPU writes. Memory type t is
// in heap t: 0 DEVICE_LOCAL, 1 HOST_VISIBLE, 2 DEVICE_LOCAL | HOST_VISIBLE)
static uint64_t used[3], budget[3];
static const bool host_visible_type[3] = {false, true, true};
static char mapped_bytes[64];
static void* vma = nullptr;
static struct { bool memory_budget = true; struct { bool cached_page_table = false; } policy; } dev;
static uint32_t system_properties = VK_MEMORY_PROPERTY_HOST_CACHED_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
static bool unmap_cached = false;
struct Tiers { float rest = 0.5f; };
static Tiers memory_tiers() { return {}; }
static void buffer_count(VmaAllocation, bool) {}
static bool budget_switch = true;
static bool buffer_budget_on() { return budget_switch; }
static int calls = 0;
static int destroyed = 0;
static bool checking_table = false;
static void expect(bool ok, const char* what);
static void vmaDestroyBuffer(void*, VkBuffer b, VmaAllocation) { used[b->heap] -= b->size; delete b; destroyed++; }

// VMA's choice for VMA_MEMORY_USAGE_AUTO: a host-visible buffer the GPU reads (any usage but transfers) prefers DEVICE_LOCAL |
// HOST_VISIBLE, one only copied from prefers system memory, a device-only one DEVICE_LOCAL. Asked to stay within the budgets
// (VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT), a type whose heap has no room is passed over for the next; not asked, the first
// is taken whatever its heap holds (the driver gives the memory: past the budget)
static VkResult vmaCreateBuffer(void*, const VkBufferCreateInfo* bi, const VmaAllocationCreateInfo* ai, VkBuffer* buffer,
                                VmaAllocation* allocation, VmaAllocationInfo* info) {
    calls++;
    if (checking_table) {
        const auto usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        const bool preferred = dev.policy.cached_page_table && calls == 1;
        const auto access = preferred ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT : VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
        const auto required = access | VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        expect(bi->usage == usage, "every table attempt supports shader addresses, storage and transfer writes");
        expect((ai->flags & required) == required, "every table attempt requests mapped dedicated memory and its host access");
    }
    *buffer = nullptr, *allocation = nullptr;
    int order[3] = {0, 2, 1};
    if (ai->flags & VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT) {
        const bool gpu_reads = (bi->usage & ~(VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT)) != 0;
        order[0] = gpu_reads ? 2 : 1, order[1] = gpu_reads ? 1 : 2, order[2] = -1;
    }
    for (int t : order) {
        if (t < 0) break;
        const uint32_t properties = t == 1 ? system_properties : t == 2 ? VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : 0;
        if ((properties & ai->requiredFlags) != ai->requiredFlags) continue;
        if ((ai->flags & VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT) && used[t] + bi->size > budget[t]) continue;
        used[t] += bi->size;
        Obj* o = new Obj{t, bi->size};
        *buffer = o, *allocation = o;
        info->memoryType = (uint32_t)t;
        info->pMappedData = (ai->flags & VMA_ALLOCATION_CREATE_MAPPED_BIT) && host_visible_type[t] ? mapped_bytes : nullptr;
        if (unmap_cached && ai->usage == VMA_MEMORY_USAGE_AUTO_PREFER_HOST) info->pMappedData = nullptr;
        return VK_SUCCESS;
    }
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}
// (#1477 CS-1) the records' 16-byte alignment request goes through VMA's per-buffer entry point. This model tracks heaps and
// budgets, not where a buffer sits inside a block, and a 16-byte request changes only that, so it places the buffer as
// vmaCreateBuffer does
static VkResult vmaCreateBufferWithAlignment(void* allocator, const VkBufferCreateInfo* bi, const VmaAllocationCreateInfo* ai,
                                             uint64_t, VkBuffer* buffer, VmaAllocation* allocation, VmaAllocationInfo* info) {
    return vmaCreateBuffer(allocator, bi, ai, buffer, allocation, info);
}

// (vk_internal.h's declaration: not dedicated unless asked, and no alignment request from a caller that does not make records)
bool create_buffer(uint64_t size, VkBufferUsageFlags usage, bool host_visible, VkBuffer& buffer, VmaAllocation& allocation,
                   void** mapped, bool dedicated = false, uint64_t min_align = 0);
#include "cut/oom_create_buffer.inc"
#include "cut/oom_create_buffer_cached.inc"
#include "cut/oom_page_table_buffer.inc"

static void expect(bool ok, const char* what) { CHECK_MESSAGE(ok, what); }
static void heaps(uint64_t h0, uint64_t h1, uint64_t h2) {
    used[0] = h0 * kMB, used[1] = h1 * kMB, used[2] = h2 * kMB;
    budget[0] = 7539 * kMB, budget[1] = 3741 * kMB, budget[2] = 243 * kMB;
}
static int arena(bool host_visible = true) {   // (a staging arena: vk_texture.cpp staging(), 16 MB, TRANSFER_SRC | STORAGE)
    VkBuffer b = nullptr;
    VmaAllocation a = nullptr;
    void* m = nullptr;
    if (!create_buffer(16 * kMB, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, host_visible, b, a, &m))
        return -2;
    if (host_visible && !m) return -3;   // (made, but not mapped: of no use to staging())
    return a->heap;
}

TEST_CASE("a staging arena and the page table stay within their heap's budget (#1879)") {
    // (the save load on the Legion Go: the 256 MB heap at 236 of its 243 MB, system memory and the carve-out with room)
    heaps(1625, 2574, 236);
    int heap = arena();
    expect(heap >= 0, "the staging arena is made");
    expect(heap != 2, "the staging arena went in the 256 MB DEVICE_LOCAL | HOST_VISIBLE heap past its budget (#1879)");
    expect(used[2] <= budget[2], "the 256 MB heap stays within its budget");
    expect(heap == 1, "the arena goes to system memory, the next type it can use");

    // (room in that heap: where VMA prefers it, as before)
    heaps(1625, 2574, 100);
    expect(arena() == 2, "with room, the arena still goes in the DEVICE_LOCAL | HOST_VISIBLE heap");

    // (no heap with room: made all the same, as before, where VMA prefers it)
    heaps(1625, 3740, 240);
    expect(arena() == 2, "with no heap that has room, the arena is still made where it was");

    // (RX_VK_BUFFER_BUDGET=0, and a driver without VK_EXT_memory_budget: as before)
    budget_switch = false;
    heaps(1625, 2574, 236);
    expect(arena() == 2, "RX_VK_BUFFER_BUDGET=0: as before");
    budget_switch = true;
    dev.memory_budget = false;
    heaps(1625, 2574, 236);
    calls = 0;
    expect(arena() == 2 && calls == 1, "without VK_EXT_memory_budget: as before, one call");
    dev.memory_budget = true;

    // (a device-only buffer: placed as before, whatever the budgets say)
    heaps(7600, 2574, 236);
    calls = 0;
    expect(arena(false) == 0 && calls == 1, "a device-only buffer: as before, one call");

    checking_table = true;
    auto table = [] {
        VkBuffer b = nullptr;
        VmaAllocation a = nullptr;
        void* mapped = nullptr;
        calls = 0;
        return create_page_table_buffer(56 * kMB, b, a, &mapped) && mapped ? a->heap : -1;
    };
    heaps(0, 0, 0);
    expect(table() == 2 && calls == 1, "unlisted device keeps original page table");
    dev.policy.cached_page_table = true;
    expect(table() == 1 && calls == 1, "cached coherent page table");
    heaps(0, 3740, 0);
    budget_switch = false;
    expect(table() == 1 && calls == 1, "switch off: the preferred table may exceed its heap budget");
    budget_switch = true;
    dev.memory_budget = false;
    expect(table() == 1 && calls == 1, "without the budget extension: the preferred table may exceed its heap budget");
    dev.memory_budget = true;
    expect(table() == 2 && calls == 2, "over-budget cached heap falls back");
    heaps(0, 0, 0);
    system_properties = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    expect(table() == 2 && calls == 2, "non-coherent heap cannot supply the preferred table");
    system_properties |= VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    unmap_cached = true;
    expect(table() == 2 && calls == 2 && destroyed == 1 && used[1] == 0, "unmapped attempt released before fallback");
}

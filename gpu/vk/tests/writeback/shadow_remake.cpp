// Write-back shadows given back under VRAM pressure are made again when room returns (vk_memory.cpp shadows_check_room,
// shadow_make; #2238: 48 of 352 MB never came back): only pools that had one, under the make lines, a few per check; a
// mirror-less pool or one that does not fit spends no try; a retired pool is never remade.
#include "check.h"
#include "src_rules.h"
#include "std_all.h"
#include "gpu/vk/vram_pressure.h"
#include "gpu/vk/compat/longshot_env.h"
constexpr uint64_t kPageShift = 12;
using VkBuffer = uint64_t;
struct VmaAllocationT {};
using VmaAllocation = VmaAllocationT*;
using VkDevice = uint64_t;
using VkBufferUsageFlags = uint32_t;
constexpr VkBuffer VK_NULL_HANDLE = 0;
constexpr uint32_t VK_BUFFER_USAGE_TRANSFER_DST_BIT = 1, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT = 2, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT = 4;
constexpr int VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO = 0, VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU = 1;
struct VkBufferDeviceAddressInfo { int sType; VkBuffer buffer = 0; };
struct VkMemoryRequirements { uint64_t size = 0, alignment = 0; };
struct Pool {
    uint64_t lo = 0, hi = 0, last_value = 0;
    VkBuffer mirror = 0, shadow = 0;
    VmaAllocation shadow_alloc = nullptr;
    uint64_t shadow_address = 0;
    std::vector<uint64_t> shadow_known;
    bool shadow_wanted = false, shadow_sparse = false;
    VkMemoryRequirements shadow_req{};
    std::vector<VmaAllocation> shadow_blocks;
    uint64_t shadow_held = 0;
};
struct DeadShadow { VkBuffer buffer; VmaAllocation alloc; uint64_t value; std::vector<VmaAllocation> blocks; bool sparse = false; };
std::deque<DeadShadow> dead_shadows;
uint64_t shadow_bytes = 0, mem_rec_value = 0, mem_completed = 0;
std::map<uint64_t, Pool> imported;
struct Retired { Pool p; Pool& mapped() { return p; } };
std::deque<Retired> retired_pools;
bool shadow_sparse_on() { return false; }
bool create_sparse_buffer(uint64_t, VkBufferUsageFlags, VkBuffer&, VkMemoryRequirements&) { return false; }
void destroy_sparse_buffer(VkBuffer) {}
struct { VkDevice device = 7; struct { int deviceType = 0; } props; } dev;
bool vram_known = true;
uint64_t vram_used = 0, vram_allowed = 0, vram_block_free = 0;
bool vram_usage(uint64_t* used, uint64_t* budget, uint64_t* block_free = nullptr) {
    if (!vram_known) return false;
    *used = vram_used, *budget = vram_allowed;
    if (block_free) *block_free = vram_block_free;
    return true;
}
int makes = 0;
bool create_device_buffer(uint64_t, VkBufferUsageFlags, VkBuffer& buffer, VmaAllocation& allocation, bool = false) {
    static VmaAllocationT one;
    return buffer = (VkBuffer)++makes, allocation = &one, true;
}
uint64_t vkGetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo* info) { return info->buffer; }
void logf(const char*, ...) {}
namespace mkwvk {
struct FixtureSettings { int32_t writeback_shadow_mb = 0; };
const FixtureSettings& settings_start() { static const FixtureSettings s; return s; }
#include "cut/wb_shadow_remake.inc"
}
using mkwvk::shadow_make;

const uint64_t MB = 1ull << 20;
static void vram(uint64_t used, uint64_t allowed, uint64_t block_free = 0) { vram_used = used, vram_allowed = allowed, vram_block_free = block_free; }
static void tick() { for (int i = 0; i < 120; i++) mkwvk::shadows_check_room(); }   // (120 write-backs: one check)
static void reset(uint64_t used = 6000) {
    imported.clear(), retired_pools.clear(), dead_shadows.clear();
    shadow_bytes = 0, makes = 0, vram_known = true;
    vram(used * MB, 10000 * MB);
}
static Pool& pool(uint64_t lo, uint64_t mb, bool wanted) {
    Pool p;
    p.lo = lo, p.hi = lo + mb * MB, p.mirror = 1, p.shadow_wanted = wanted;
    return imported.emplace(lo, p).first->second;
}
static uint64_t at(int i) { return 0x10000000 + (uint64_t)i * 0x1000000; }

TEST_CASE("made again when room returns, as issue 2238's log went") {
    reset(9600);
    Pool& a = pool(0x10000000, 16, true);
    Pool& b = pool(0x20000000, 8, false);
    tick();
    CHECK((!a.shadow && !b.shadow && makes == 0));
    vram(6000 * MB, 10000 * MB);
    tick();
    CHECK((a.shadow && shadow_bytes == 16 * MB && makes == 1 && !b.shadow));
    tick();
    CHECK((makes == 1 && shadow_bytes == 16 * MB));
    reset();
    Pool& c = pool(0x10000000, 16, true);
    CHECK(shadow_make(c));
    vram(9600 * MB, 10000 * MB);
    tick();
    CHECK((!c.shadow && shadow_bytes == 0 && dead_shadows.size() == 1 && c.shadow_wanted));
    vram(6000 * MB, 10000 * MB);
    tick();
    CHECK((c.shadow && shadow_bytes == 16 * MB && makes == 2));
}

TEST_CASE("a few per check; retired, mirror-less and too-big pools") {
    reset();
    for (int i = 0; i < 10; i++) pool(at(i), 4, true);
    tick();
    CHECK((makes == 8 && shadow_bytes == 32 * MB));
    tick();
    CHECK((makes == 10 && shadow_bytes == 40 * MB));
    reset();
    retired_pools.push_back(Retired{});
    Pool& r = retired_pools.back().p;
    r.lo = 0x30000000, r.hi = r.lo + 8 * MB, r.mirror = 1, r.shadow_wanted = true;
    CHECK(shadow_make(r));
    vram(9600 * MB, 10000 * MB);
    tick();
    CHECK((!r.shadow && shadow_bytes == 0));
    vram(6000 * MB, 10000 * MB);
    tick();
    CHECK((!r.shadow && makes == 1));
    reset();
    for (int i = 0; i < 9; i++) pool(at(i), 4, true).mirror = 0;
    Pool& h = pool(0x20000000, 16, true);
    tick();
    CHECK((makes == 1 && h.shadow && shadow_bytes == 16 * MB));
    reset(8900);   // (100 MB to the make line: 200 MB shadows do not fit)
    for (int i = 0; i < 9; i++) pool(at(i), 200, true);
    Pool& small = pool(0x20000000, 16, true);
    tick();
    CHECK((small.shadow && shadow_bytes == 16 * MB && makes == 1));
}

TEST_CASE("the make lines: 90% really allocated, 97% of the count; VRAM unknown") {
    reset(9100);
    Pool& m = pool(0x10000000, 16, true);
    tick();
    CHECK((!m.shadow && makes == 0));
    vram(8900 * MB, 10000 * MB);
    tick();
    CHECK((m.shadow && makes == 1));
    reset();
    vram(9800 * MB, 10000 * MB, 1000 * MB);
    Pool& k = pool(0x10000000, 16, true);
    tick();
    CHECK((!k.shadow && makes == 0));
    vram(9680 * MB, 10000 * MB, 1000 * MB);
    tick();
    CHECK((k.shadow && makes == 1));
    reset();
    Pool& d = pool(0x10000000, 16, true);
    vram_known = false;
    tick();
    CHECK((!d.shadow && makes == 0));
}

TEST_CASE("a write-back worth a shadow marks its pool, and the check asks for it") {
    const std::string mem = read_repo_file("gpu/vk/vk_memory.cpp");
    CHECK(src_has(mem, "bool shadow_wanted = false;"));
    const size_t a = src_at(mem, "run_bytes >= (256u << 10)");
    CHECK(src_has(mem.substr(a, 400), "p->shadow_wanted = true;"));
    src_has_all(src_block(mem, "void shadows_check_room() {"), {"p.shadow_wanted", "!p.mirror", "shadow_make(p)", "tries++ == 8"});
}

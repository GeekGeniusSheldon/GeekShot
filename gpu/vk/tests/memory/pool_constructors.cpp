// The real pool constructors of vk_vma.cpp (cut), against a stand-in VMA that refuses the calls a case asks it to: the
// blocks made at the start go to the pool the sampled textures are made in (#2690), none on an integrated GPU, the
// RX_VK_IMAGE_PREALLOC override, a refused pool made again empty, and RX_VK_MEMORY_PRIORITY's priorities. The pools are
// made once, into globals: each case runs in a process of its own.
#include "self_run.h"
#include "std_all.h"
#include "gpu/vk/vram_compact.h"
#include "gpu/vk/memory_priority.h"
#include "gpu/vk/vram_size_class.h"
constexpr int VK_SUCCESS = 0, VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO = 1;
constexpr int VK_IMAGE_TYPE_2D = 1, VK_FORMAT_R8G8B8A8_UNORM = 1, VK_SAMPLE_COUNT_1_BIT = 1;
constexpr int VK_IMAGE_USAGE_SAMPLED_BIT = 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT = 2, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT = 4;
constexpr int VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE = 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT = 1, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT = 1;
constexpr int VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU = 1, VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU = 2;
#define VK_NULL_HANDLE nullptr
struct VkImageCreateInfo {
    explicit VkImageCreateInfo(int) {}
    int imageType{}, format{};
    struct { uint32_t width, height, depth; } extent{};
    uint32_t mipLevels{}, arrayLayers{}, samples{}, usage{};
};
struct VmaAllocationCreateInfo { int usage{}, requiredFlags{}; };
struct VmaPoolCreateInfo { uint32_t memoryTypeIndex{}; uint64_t blockSize{}; size_t minBlockCount{}; float priority{}; };
struct Pool { VmaPoolCreateInfo info; };
using VmaPool = Pool*;
struct { struct {
    uint32_t memoryHeapCount = 1;
    struct { uint64_t size = 8ull << 30; int flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT; } memoryHeaps[1];
} memory; struct { int deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU; } props;
  struct { bool gpu_clock_adapt = false; } policy; } dev;
int vma, calls, successes;
bool fail_prealloc, fail_all;
size_t requested[8]{};
uint64_t requested_block[8]{};
Pool pools[8]{};
VmaPool image_pool{}, texture_pool{}, texture_small_pool{};
std::atomic<bool> image_pool_tried{};
std::once_flag image_pool_once;
bool texture_pool_tried{}, image_pool_small{};
uint64_t texture_pool_kept{};
uint64_t image_block() { return 128ull << 20; }
const char* compact_env;
const char* prealloc_env;   // (RX_VK_IMAGE_PREALLOC's text: the image_prealloc_blocks setting is it plus one)
const char* block_env;   // (RX_VK_IMAGE_BLOCK_MB's text: the image_block_mb setting; image_block() above stands for it at 128)
struct { int image_prealloc_blocks, image_block_mb; } settings;
const auto& settings_start() {
    settings.image_prealloc_blocks = prealloc_env ? std::atoi(prealloc_env) + 1 : 0;
    settings.image_block_mb = block_env ? std::atoi(block_env) : 0;
    return settings;
}
const char* priority_env;
const char* test_getenv(const char* name) {
    if (!std::strcmp(name, "RX_VK_COMPACT")) return compact_env;
    if (!std::strcmp(name, "RX_VK_MEMORY_PRIORITY")) return priority_env;
    return nullptr;
}
#define getenv test_getenv
void logf(const char*, ...) {}
uint64_t test_vram_bytes(uint64_t heap) { return heap; }   // (RX_VK_TEST_VRAM_MB unset)
int vmaFindMemoryTypeIndexForImageInfo(int, const VkImageCreateInfo*, const VmaAllocationCreateInfo*, uint32_t* type) {
    *type = 7; return VK_SUCCESS;
}
int vmaCreatePool(int, const VmaPoolCreateInfo* info, VmaPool* pool) {
    requested_block[calls] = info->blockSize;
    requested[calls++] = info->minBlockCount;
    if (fail_all || (fail_prealloc && info->minBlockCount)) return -2;
    pools[successes].info = *info;
    *pool = &pools[successes++];
    return VK_SUCCESS;
}
#include "cut/mem_pools.inc"
#define PCHECK(x) do { if (!(x)) { std::printf("FAIL %s: %s\n", name, #x); return 1; } } while (0)
static int run_case(const char* name) {
    const bool compact = std::strcmp(name, "compaction-off") != 0 && std::strcmp(name, "priority-compaction-off") != 0 &&
                         std::strcmp(name, "block-set-compaction-off") != 0;
    const bool block_set = !std::strncmp(name, "block-set", 9);
    if (block_set) block_env = "128";
    const bool priority = !std::strncmp(name, "priority", 8);
    compact_env = compact ? nullptr : "0";
    if (priority) priority_env = "1";
    if (!std::strcmp(name, "override")) prealloc_env = "3";
    if (!std::strcmp(name, "prealloc-off")) prealloc_env = "0";
    const bool integrated = !std::strcmp(name, "integrated");
    if (integrated) dev.props.deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    fail_prealloc = !std::strcmp(name, "fallback");
    fail_all = !std::strcmp(name, "failed-pool");
    VmaPool utility = images_pool();
    VmaPool sampled = compact ? textures_pool() : utility;
    if (fail_all) {
        PCHECK(!utility && !sampled && !texture_pool_kept);
        // (the images' pool, the textures' with blocks and without, then the small textures', which keeps none)
        PCHECK(calls == 4 && requested[0] == 0 && requested[1] == 5 && requested[2] == 0 && requested[3] == 0);
        PCHECK(!texture_small_pool && requested_block[3] == vram_size_class::kSmallBlockBytes);
    } else {
        const size_t wanted = prealloc_env ? size_t(std::atoi(prealloc_env)) : integrated ? 0 : 5;   // (8% of an 8 GB heap in 128 MB blocks)
        PCHECK(utility && sampled);
        PCHECK(utility->info.minBlockCount == (compact || fail_prealloc ? 0 : wanted));
        PCHECK(sampled->info.minBlockCount == (fail_prealloc ? 0 : wanted));
        PCHECK(sampled->info.memoryTypeIndex == 7 && sampled->info.blockSize == image_block());
        // (the images' pool, compacted: the scratch images and DLSS's in blocks of 8 MB, unless image_block_mb is set (#3259))
        PCHECK(utility->info.blockSize == (compact && !block_set ? 8ull << 20 : image_block()));
        // (and only beside those 8 MB blocks does create_image give a bigger image a memory object of its own)
        PCHECK(image_pool_small == (compact && !block_set));
        // (RX_VK_MEMORY_PRIORITY: no pool is left at VMA's zero, the lowest. The textures' own pool is under the rest with
        // the switch on; the images' pool, the textures' too with RX_VK_COMPACT=0, stays where the driver puts memory)
        PCHECK(utility->info.priority == 0.5f);
        PCHECK(sampled->info.priority == (priority && compact ? 0.25f : 0.5f));
        if (compact) PCHECK(texture_pool_kept == sampled->info.minBlockCount * image_block());
        if (fail_prealloc) PCHECK(calls == 4 && requested[1] == 5 && requested[2] == 0 && requested[3] == 0);
        // (the small textures': blocks of its own size, none kept at the start, the textures' priority)
        PCHECK(!compact == !texture_small_pool);
        if (compact) PCHECK(texture_small_pool->info.memoryTypeIndex == 7 && texture_small_pool->info.minBlockCount == 0 &&
                           texture_small_pool->info.blockSize == vram_size_class::kSmallBlockBytes &&
                           texture_small_pool->info.priority == sampled->info.priority);
    }
    const int before = calls;
    PCHECK(images_pool() == utility);
    if (compact) PCHECK(textures_pool() == sampled);
    PCHECK(calls == before);
    return 0;
}
LS_SELF_MAIN(run_case)

TEST_CASE("the pool constructors, case by case") {
    for (const char* name : {"default", "compaction-off", "override", "prealloc-off", "fallback", "failed-pool", "integrated",
                             "priority", "priority-compaction-off", "block-set", "block-set-compaction-off"}) {
        const SelfRun r = run_self(name);
        CAPTURE(r.out);
        CHECK_MESSAGE(r.status == 0, name);
    }
}

#include "source_text.h"

// (an image bigger than the images' pool's 8 MB blocks gets a memory object of its own only beside them; each try timed, the
// pool's and the memory object's, and the pool made once, published with its policy)
TEST_CASE("create_image and the images' pool: the setting, the memory object of its own, the once-made pool") {
    const std::string vma = read_repo_file("gpu/vk/vk_vma.cpp");
    const auto need = [](const std::string& body, std::initializer_list<const char*> needles) {
        for (const char* n : needles) CHECK_MESSAGE(src_has(body, n), "no longer has: ", n);
    };
    need(src_block(vma, "static void make_images_pool() {"),
         {"settings_start().image_block_mb <= 0", "pi.blockSize = image_pool_small ? 8ull << 20 : image_block();",
          "image_pool_tried.store(true, std::memory_order_release)"});
    need(src_block(vma, "VmaPool images_pool() {"), {"std::call_once(image_pool_once, make_images_pool)"});
    need(src_block(vma, "bool create_image(const VkImageCreateInfo& ci"),
         {"pool == image_pool_if_made() && image_pool_small && !dedicated", "a memory object of its own %s in %.1f ms (%d so far)",
          "the pool %s in %.1f ms",
          // (the pool tried first, with the pool's own flags; the retry a copy of the create info with the dedicated bit set, and
          // only beside the 8 MB blocks: an override pool's refusal goes straight on to VMA's own blocks; a refused retry too)
          "pai.pool = pool;", "dai.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;",
          "vmaCreateImage(vma, &ci, &dai, &image, &allocation, nullptr) == VK_SUCCESS;", "if (own_ok) return made();",
          "if (small) {",
          "if (vmaCreateImage(vma, &ci, &ai, &image, &allocation, nullptr) == VK_SUCCESS) return made();",
          "mb < 0 ? \"size unknown, \"", "const auto t0 = small ?"});
    need(src_block(vma, "uint64_t reusable_block_free(uint64_t block_free) {"),   // (the utility pool's free space, when the textures have a pool)
         {"texture_pool ? image_pool_if_made() : VK_NULL_HANDLE"});
}

// (vk_vma.cpp and vk_texture.cpp use the rule: the textures' pool takes the blocks, the budget and compaction count them)
TEST_CASE("the pools, the budget and compaction use the rule") {
    const std::string vma = read_repo_file("gpu/vk/vk_vma.cpp"), tex = read_repo_file("gpu/vk/vk_texture.cpp");
    REQUIRE_MESSAGE(src_has(vma, "static size_t blocks_at_start(bool holds_textures)"),
                    "vk_vma.cpp: the blocks made at the start are not chosen by the pool that holds the textures (#2690)");
    const auto need = [](const std::string& body, std::initializer_list<const char*> needles) {
        for (const char* n : needles) CHECK_MESSAGE(src_has(body, n), "no longer has: ", n);
    };
    need(src_block(vma, "static size_t blocks_at_start(bool holds_textures)"),
         {"if (!holds_textures) return 0;", "settings_start().image_prealloc_blocks",
          "vram_compact::blocks_at_start(device_local_heap_bytes(), image_block(), holds_textures,\n"
          "                                                 dev.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)"});
    need(src_block(vma, "static void make_images_pool() {"),
         {"make_pool(pi, blocks_at_start(!vram_compact::enabled(getenv(\"RX_VK_COMPACT\"))), image_pool)", "made at the start"});
    need(src_block(vma, "VmaPool textures_pool() {"),
         {"texture_pool_kept = make_pool(pi, blocks_at_start(true), texture_pool) * image_block();", "(%llu at start)"});
    need(src_block(vma, "static size_t make_pool("), {"pi.minBlockCount = n;", "pi.minBlockCount = 0;"});
    need(src_block(vma, "bool textures_pool_usage("),   // (pool by pool: textures_pool_returnable.cpp)
         {"uint64_t kept = texture_pool_kept;", "*kept_bytes = kept;", "*reserved_bytes = texture_pool_kept;"});
    need(src_block(tex, "void compact_step(uint64_t completed)"),
         {"textures_pool_usage(&block_bytes, &free_bytes, &kept)",
          "vram_compact::returnable(block_bytes, free_bytes, kept) < vram_compact::run_from(min_free, compact.pressed)"});
    need(src_block(tex, "void texture_frame(uint64_t completed)"),
         {"textures_pool_usage(&pool_blocks, &pool_free, nullptr, &pool_reserved)",
          "reclaim = vram_compact::reclaimable(block_free, pool_free);",
          "kept_only = vram_compact::kept_only(pool_blocks, pool_reserved);",
          "if (known && !kept_only && used > count_line && !room_in_blocks)"});
}

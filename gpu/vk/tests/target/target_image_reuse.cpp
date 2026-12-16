// destroy_later and texture_frame's dead list (vk_texture.cpp, cut): a render target's image the GPU is done with goes to
// the pool as it is evicted, not at the next present (Hookshot-old 7bba12ad); one the GPU may still read waits in the
// dead list until it is done; other textures, and targets with the pool off, are destroyed from the dead list.
#include "check.h"
#include "std_all.h"
#define VK_NULL_HANDLE nullptr
struct Obj { int id; };
typedef Obj *VkDevice, *VkImage, *VkImageView, *VkDeviceMemory, *VkBuffer, *VmaAllocation;
static Obj the_image{2}, the_alloc{3}, the_view{4};
static void memory_sparse_done(uint64_t) {}
struct Texture {
  VkImage image = &the_image;
  VmaAllocation allocation = &the_alloc;
  uint64_t bytes = 1 << 20, pad = 0, last_value = 0, pool_key = 0, sparse_tl = 0, live_key = 0;
  uint32_t id = 7;
  std::vector<VkDeviceMemory> sparse_chunks;
  std::unordered_map<uint64_t, VkImageView> views;
  struct BlockAttachment { VkImage image; VmaAllocation allocation; int format; uint32_t level; };
  std::vector<BlockAttachment> block_attachments;
};
static uint64_t destroy_gen = 1, total_bytes = 0, cap = 256ull << 20;
static uint64_t pool_cap() { return cap; }
static std::set<VkImage> freed, pooled;
namespace rec { inline uint64_t ring_mark() { return UINT64_MAX; } }
static void destroy_image_later(VkImage i, VmaAllocation, std::vector<VkImageView>, VkBuffer, VmaAllocation, std::vector<VkDeviceMemory>, uint64_t = UINT64_MAX) {
  freed.insert(i);
}
struct { bool in_pass = false; } compact;
namespace {
#include "cut/target_dead_struct.inc"
;
std::deque<Dead> dead;
std::atomic<uint64_t> dead_pooled_n{0};
void pool_put(Dead& d) { pooled.insert(d.image); }
std::mutex pool_mu;
void pool_live_add(uint64_t, int) {}
#include "cut/target_destroy_later.inc"
void dead_list(uint64_t completed) {
#include "cut/target_dead_loop.inc"
}
}  // namespace

static Texture evict(bool target, uint64_t last_value, uint64_t completed) {   // (at a present the GPU finished `completed` by)
  dead.clear(), freed.clear(), pooled.clear();
  Texture t;
  if (target) t.pool_key = 0x1235;
  t.views[7] = &the_view;
  t.last_value = last_value;
  total_bytes = t.bytes + t.pad;
  destroy_later(t, completed);
  return t;
}

TEST_CASE("a render target's image goes to the pool as it is evicted, once the GPU is done with it") {
  const Texture t = evict(true, 5, 9);
  CHECK(pooled.count(&the_image));
  CHECK(dead.empty());
  CHECK(dead_pooled_n == 0);
  CHECK(t.views.empty());   // (its views go with the image)
  CHECK(total_bytes == 0);
  CHECK(destroy_gen > 1);
  dead_list(9);
  CHECK_FALSE(freed.count(&the_image));
  evict(true, 11, 9);   // (the GPU may still read it)
  CHECK_FALSE(pooled.count(&the_image));
  CHECK_FALSE(freed.count(&the_image));
  CHECK((dead.size() == 1 && dead.front().pool_key));
  CHECK(dead_pooled_n == 1);
  dead_list(10);
  CHECK_FALSE(pooled.count(&the_image));
  dead_list(11);
  CHECK((pooled.count(&the_image) && dead.empty()));
  CHECK(dead_pooled_n == 0);
  evict(false, 5, 9);   // (a sampled texture)
  CHECK((!pooled.count(&the_image) && dead.size() == 1));
  cap = 0;   // (the pool off)
  evict(true, 5, 9);
  cap = 256ull << 20;
  CHECK((!pooled.count(&the_image) && dead.size() == 1));
  dead_list(9);
  CHECK(freed.count(&the_image));
}

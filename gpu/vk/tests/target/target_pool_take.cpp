// vk_texture.cpp's render target pool (cut) with Vulkan and VMA stubbed: pool_take_memory takes the smallest pooled
// allocation that fits and waited a present, from the pool alone (never the dead queue), its size class first; pool_put,
// pool_trim's waits (64 presents on an integrated GPU) and the dynamic hold (RX_VK_DYNAMIC_TARGET_POOL_HOLD).
#include <vulkan/vulkan.h>
#include "check.h"
#include "std_all.h"
#include <list>
#include "gpu/vk/target_pool.h"
#include "gpu/vk/setting_text.h"
struct VmaAllocation_T { int id; };
typedef VmaAllocation_T* VmaAllocation;
namespace mkwvk {
struct FixtureSettings { int32_t target_pool_idle_presents = 0; };
const FixtureSettings& settings_start() { static const FixtureSettings s; return s; }
namespace rec {
inline uint64_t ring_mark() { return UINT64_MAX; }
struct Retired { explicit Retired(uint64_t) {} };
}  // namespace rec
namespace {
struct {
  VkDevice device = (VkDevice)0x1;
  VkPhysicalDeviceProperties props{.deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU};
} dev;
uint64_t frame_no = 100;
struct OffLimits {} dead;   // (the dead queue: pool_take_memory must not read it, or this does not compile)
bool reuse_on = true, requirements_ok = true, alias_ok = true;
int requirement_asks, aliases;
VkMemoryRequirements need{};
std::vector<uint64_t> destroyed_images, destroyed_views;
VmaAllocation aliased_on = nullptr;
bool reuse_memory_on() { return reuse_on; }
int reuse_memory_level() { return 2; }
bool image_requirements(const VkImageCreateInfo&, VkMemoryRequirements* mr) { requirement_asks++, *mr = need; return requirements_ok; }
#include "cut/target_image_need.inc"
;
VkImageCreateInfo the_ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
uint32_t device_local_types() { return 1u << 2; }
bool create_aliasing_image(const VkImageCreateInfo&, VmaAllocation allocation, VkImage& image) {
  if (!alias_ok) return false;
  aliases++, aliased_on = allocation, image = (VkImage)(uintptr_t)0x900;
  return true;
}
void vkDestroyImageView(VkDevice, VkImageView v, const void*) { destroyed_views.push_back((uint64_t)(uintptr_t)v); }
void vkDestroyImage(VkDevice, VkImage i, const void*) { destroyed_images.push_back((uint64_t)(uintptr_t)i); }
#include "cut/target_pooled_struct.inc"
;
#include "cut/target_dead_struct.inc"
;
uint8_t pool_pressure;
bool pool_linux_cap = false;
bool pool_emergency = false;
uint64_t cap_bytes = 1ull << 30, floor_bytes_cfg = mkwvk::target_pool::kPressureFloorMB << 20;
uint64_t st_pool_destroyed, st_pool_trim_cap, st_pool_trim_idle;
uint64_t pool_cap() { return cap_bytes; }
uint64_t pool_floor_bytes() { return floor_bytes_cfg; }
void destroy_image_later(VkImage i, VmaAllocation, std::vector<VkImageView> views, VkBuffer = VK_NULL_HANDLE,
                         VmaAllocation = nullptr, std::vector<VkDeviceMemory> = {}, uint64_t = UINT64_MAX) {
  destroyed_images.push_back((uint64_t)(uintptr_t)i);
  for (const VkImageView v : views) destroyed_views.push_back((uint64_t)(uintptr_t)v);
}
struct FitInfo { uint64_t bytes, offset; uint32_t type; bool dedicated; };
std::map<VmaAllocation, FitInfo> fit_info;
bool allocation_fit_info(VmaAllocation a, uint64_t* bytes, uint64_t* offset, uint32_t* type, bool* dedicated) {
  const FitInfo f = fit_info.at(a);
  *bytes = f.bytes, *offset = f.offset, *type = f.type, *dedicated = f.dedicated;
  return true;
}
std::mutex pool_mu;
std::list<Pooled> pool_by_age;
std::unordered_map<uint64_t, std::deque<std::list<Pooled>::iterator>> target_pool, by_class;
std::unordered_map<uint64_t, uint64_t> taken_by_size;
uint64_t pool_bytes, pool_n, st_pool_reused, st_pool_resized, st_pool_stolen, st_pool_put, st_pool_idle_out;
uint64_t st_miss[(int)target_pool::Miss::count], st_small_gap_pct, st_pool_scale_resets;
std::atomic<uint64_t> dead_pooled_n{0};
uint64_t target_block_bytes() { return 16ull << 20; }
bool use_on = false;   // (RX_VK_DYNAMIC_TARGET_POOL_HOLD)
int scale_now = 10000;
int effective_resolution_scale() { return scale_now; }
bool pool_dynamic_hold() { return use_on; }
std::unordered_map<uint64_t, target_pool::Use> pool_use;
std::unordered_map<uint64_t, uint32_t> pool_live;
uint64_t pool_idle_base = target_pool::kIdlePresents;
#include "cut/target_pool_fns.inc"
bool take_memory(VkImage& image, VmaAllocation& allocation) {   // (a new ImageNeed each, as create makes one a texture)
  ImageNeed n{&the_ci};
  return pool_take_memory(n, image, allocation);
}
VmaAllocation_T allocs[8];
void put(int i, uint64_t key, uint64_t bytes, uint64_t since, uint32_t type, bool own_memory) {
  Pooled p{(VkImage)(uintptr_t)(0x100 + i), &allocs[i], {{1, (VkImageView)(uintptr_t)(0x200 + i)}}, bytes, since, key};
  p.alloc_bytes = bytes, p.alloc_offset = 0, p.memory_type = type, p.dedicated = own_memory;
  pool_by_age.push_back(std::move(p));
  target_pool[key].push_back(std::prev(pool_by_age.end()));
  pool_bytes += bytes, pool_n++;
}
void dead_one(int i, uint64_t key, uint64_t bytes) {   // (a dead target into the pool, as texture_frame puts it)
  fit_info[&allocs[i]] = {bytes, 0, 2, false};
  Dead d{};
  d.image = (VkImage)(uintptr_t)(0x300 + i), d.allocation = &allocs[i], d.pool_key = key, d.bytes = bytes;
  pool_put(d);
}
void run_to(uint64_t from, uint64_t to) {
  for (frame_no = from; frame_no <= to; frame_no++) pool_trim();
  frame_no = to;
}
uint64_t miss(mkwvk::target_pool::Miss m) { return st_miss[(int)m]; }
using M = mkwvk::target_pool::Miss;
constexpr uint64_t MB = 1ull << 20;

TEST_CASE("pool_take_memory takes the smallest fit that waited a present, from the pool alone") {
  VkImage image = VK_NULL_HANDLE;
  VmaAllocation allocation = nullptr;
  CHECK_FALSE(take_memory(image, allocation));
  CHECK(requirement_asks == 0);   // (an empty pool asks the driver nothing)
  CHECK(miss(M::empty) == 1);
  dead_pooled_n = 2;
  CHECK_FALSE(take_memory(image, allocation));
  CHECK(miss(M::empty_dead_waiting) == 1);
  dead_pooled_n = 0;
  need.size = 4 * MB, need.alignment = 65536, need.memoryTypeBits = (1u << 2) | (1u << 3);
  put(0, 11, 5 * MB, 90, 2, false);
  put(1, 12, 4 * MB + 4096, 95, 2, false);   // (the one taken)
  put(2, 13, 4 * MB, 99, 2, true);           // (memory of its own)
  put(3, 14, 4 * MB, 99, 3, false);          // (not in VRAM)
  put(4, 15, 4 * MB, 100, 2, false);         // (came in this present)
  put(5, 16, 7 * MB, 90, 2, false);          // (over 1.5 times)
  const uint64_t before = pool_bytes;
  reuse_on = false;
  CHECK_FALSE(take_memory(image, allocation));
  reuse_on = true, alias_ok = false;
  CHECK_FALSE(take_memory(image, allocation));
  CHECK((pool_n == 6 && destroyed_images.empty() && destroyed_views.empty()));
  alias_ok = true;
  REQUIRE(take_memory(image, allocation));
  CHECK((allocation == &allocs[1] && aliased_on == &allocs[1] && image == (VkImage)(uintptr_t)0x900));
  CHECK(destroyed_images == std::vector<uint64_t>{0x101});
  CHECK(destroyed_views == std::vector<uint64_t>{0x201});
  CHECK((pool_n == 5 && pool_bytes == before - (4 * MB + 4096) && !target_pool.count(12) && st_pool_resized == 1));
  for (uint64_t k : {11, 13, 14, 15, 16}) CHECK(target_pool.count(k));
  std::unordered_map<uint64_t, VkImageView> views;
  CHECK_FALSE(pool_take(12, image, allocation, views));
  CHECK(st_pool_stolen == 1);   // (a miss its shape's take by size caused, counted once)
  CHECK_FALSE(pool_take(12, image, allocation, views));
  CHECK(st_pool_stolen == 1);
  CHECK(pool_take(15, image, allocation, views));
  CHECK((st_pool_stolen == 1 && allocation == &allocs[4] && st_pool_reused == 1));
  requirements_ok = false;
  CHECK_FALSE(take_memory(image, allocation));
  CHECK((pool_n == 4 && miss(M::requirements) == 1 && miss(M::not_bound) == 1));
  requirements_ok = true;
  need.size = 8 * MB;
  CHECK_FALSE(take_memory(image, allocation));
  CHECK((miss(M::too_small) == 1 && st_small_gap_pct == 12));
  need.size = 2 * MB;
  CHECK_FALSE(take_memory(image, allocation));
  CHECK(miss(M::too_big) == 1);
  need.size = 20 * MB;
  CHECK_FALSE(take_memory(image, allocation));
  CHECK(miss(M::over_block) == 1);
  reuse_on = false;
  uint64_t all = 0;
  for (uint64_t n : st_miss) all += n;
  CHECK_FALSE(take_memory(image, allocation));
  CHECK(all == 7);
  reuse_on = true;
  const int asks = requirement_asks;
  ImageNeed n{&the_ci};
  n.get(), n.get();
  CHECK(requirement_asks == asks + 1);
}

TEST_CASE("pool_put, the record of takes by size, the 64-present wait and the size classes") {
  VkImage image = VK_NULL_HANDLE;
  VmaAllocation allocation = nullptr;
  std::unordered_map<uint64_t, VkImageView> v2;
  pool_by_age.clear(), target_pool.clear(), pool_bytes = pool_n = 0;
  need.size = 4 * MB, need.alignment = 4096, need.memoryTypeBits = 1u << 2;
  frame_no = 400;
  dead_one(6, 81, 4 * MB);
  frame_no = 401;
  CHECK((take_memory(image, allocation) && taken_by_size.count(81)));
  dead_one(6, 81, 4 * MB);
  CHECK_FALSE(taken_by_size.count(81));   // (its shape back: forgotten)
  frame_no = 1400;
  pool_trim();
  const uint64_t stolen = st_pool_stolen;
  CHECK_FALSE(pool_take(81, image, allocation, v2));
  CHECK(st_pool_stolen == stolen);
  frame_no = 1500;
  dead_one(6, 82, 4 * MB), dead_one(7, 82, 4 * MB);
  frame_no = 1501;
  CHECK((take_memory(image, allocation) && taken_by_size.count(82)));
  CHECK((pool_take(82, image, allocation, v2) && !taken_by_size.count(82)));
  CHECK_FALSE(pool_take(82, image, allocation, v2));
  CHECK((st_pool_stolen == stolen && pool_n == 0));
  frame_no = 3000;
  dead_one(6, 91, 4 * MB);
  frame_no = 3000 + mkwvk::target_pool::kIdlePresentsReuse;
  pool_trim();
  CHECK(pool_n == 1);
  frame_no++;
  pool_trim();
  CHECK(pool_n == 0);
  by_class.clear();
  const uint64_t cls = mkwvk::target_pool::class_bytes(401ull * 401 * 4, target_block_bytes());
  frame_no = 5200;
  dead_one(6, 61, cls), dead_one(7, 62, 5 * MB);
  CHECK((by_class.size() == 1 && by_class.begin()->second.size() == 1));
  frame_no = 5201;
  need.size = 410ull * 410 * 4;
  CHECK((take_memory(image, allocation) && allocation == &allocs[6] && by_class.empty()));
  dead_one(6, 63, cls);
  frame_no = 5201 + mkwvk::target_pool::kIdlePresentsReuse + 1;
  pool_trim();
  CHECK((by_class.empty() && pool_n == 0));
  dead_one(6, 64, cls);
  CHECK((pool_take(64, image, allocation, v2) && allocation == &allocs[6] && by_class.empty()));
  frame_no = 5400;
  dead_one(6, 71, cls);
  pool_by_age.back().alloc_offset = 64 * 1024;
  const uint64_t too_new = miss(M::too_new), unusable = miss(M::unusable);
  CHECK_FALSE(take_memory(image, allocation));
  CHECK((by_class.size() == 1 && miss(M::too_new) == too_new + 1));
  frame_no = 5401;
  need.alignment = 1u << 20;
  CHECK_FALSE(take_memory(image, allocation));
  CHECK((by_class.size() == 1 && miss(M::unusable) == unusable + 1));
  need.alignment = 4096;
  CHECK((take_memory(image, allocation) && allocation == &allocs[6]));
  CHECK((!target_pool.count(71) && by_class.empty() && pool_n == 0));
}

TEST_CASE("the dynamic hold keeps a shape's images by its use and their size") {
  VkImage image = VK_NULL_HANDLE;
  VmaAllocation allocation = nullptr;
  by_class.clear(), taken_by_size.clear(), pool_use.clear(), pool_live.clear();
  need.size = 4 * MB, need.alignment = 4096;
  const uint64_t W = mkwvk::target_pool::kHoldWindow;
  use_on = false;
  frame_no = 8000;
  dead_one(6, 95, 4 * MB), dead_one(7, 95, 4 * MB);
  frame_no = 8002;
  CHECK((take_memory(image, allocation) && pool_n == 1));
  frame_no = 8000 + mkwvk::target_pool::kIdlePresentsReuse + 1;
  pool_trim();
  CHECK((pool_n == 0 && pool_use.empty()));
  use_on = true;
  pool_live_add(96, +1), pool_live_add(96, +1);
  CHECK(pool_live[96] == 2);
  run_to(9000, 9000 + W - 1);
  CHECK((pool_use.count(96) && pool_use[96].in_use == W && pool_use[96].most() == 2));
  const uint64_t at = 9000 + W;
  frame_no = at;
  dead_one(6, 96, 4 * MB), dead_one(7, 96, 4 * MB);
  frame_no = at + 2;
  const uint64_t held = miss(M::held);
  CHECK_FALSE(take_memory(image, allocation));
  CHECK((pool_n == 2 && miss(M::held) == held + 1));
  run_to(at + 1, at + 400);
  CHECK(pool_n == 2);   // (past the base, to its wait: 16 MB / 4 MB times kHoldWait)
  run_to(at + 401, at + 401);
  CHECK(pool_n == 0);
  const uint64_t more = at + 500;   // (more pooled than were ever alive: the ones beyond wait the base)
  frame_no = more;
  dead_one(5, 96, 4 * MB), dead_one(6, 96, 4 * MB), dead_one(7, 96, 4 * MB);
  run_to(more + 1, more + 65);
  CHECK(pool_n == 2);
  run_to(more + 66, more + 401);
  CHECK(pool_n == 0);
  const uint64_t sizes = more + 500;   // (each by its own size: 8 MB 200 presents, 4 MB 400)
  frame_no = sizes;
  dead_one(6, 96, 4 * MB), dead_one(7, 96, 8 * MB);
  run_to(sizes + 1, sizes + 201);
  CHECK((pool_n == 1 && pool_bytes == 4 * MB));
  run_to(sizes + 202, sizes + 401);
  CHECK(pool_n == 0);
  const uint64_t left = sizes + 500;   // (its wait over, the trim not come to it: a take by size gets it)
  frame_no = left;
  dead_one(6, 96, 4 * MB);
  frame_no = left + 401;
  CHECK((take_memory(image, allocation) && allocation == &allocs[6] && pool_n == 0));
  const uint64_t moved = left + 500;   // (a render scale change: a shape with none alive forgets its use)
  pool_live_add(97, +1);
  run_to(moved - W, moved);
  frame_no = moved;
  dead_one(6, 96, 4 * MB), dead_one(7, 97, 4 * MB);
  pool_live_add(96, -1), pool_live_add(96, -1);
  scale_now = 7500;
  run_to(moved + 1, moved + 3);
  CHECK((pool_use[96].in_use == 0 && pool_use[96].most() == 0 && st_pool_scale_resets == 1));
  CHECK(pool_use[97].in_use > 0);
  run_to(moved + 4, moved + 65);
  CHECK((pool_n == 1 && target_pool.count(97)));
  run_to(moved + 66, moved + 500);
  pool_live_add(97, -1), pool_live_add(96, +1), pool_live_add(96, +1);
  pool_by_age.clear(), target_pool.clear(), pool_bytes = pool_n = 0;
  run_to(moved + 501, moved + 501 + W);
  const uint64_t late = moved + 502 + W, settle = mkwvk::target_pool::kHoldScaleSettle;
  pool_live_add(98, +1), pool_live_add(99, +1);
  run_to(late, late + 20);
  scale_now = 10000;
  run_to(late + 21, late + 23);
  const uint64_t looked = st_pool_scale_resets;
  CHECK((pool_use[98].in_use > 0 && pool_use[99].in_use > 0));
  pool_live_add(98, -1);
  run_to(late + 24, late + 30);
  CHECK((pool_use[98].in_use == 0 && st_pool_scale_resets == looked + 1));
  run_to(late + 31, late + 23 + settle + 5);
  pool_live_add(99, -1);
  run_to(late + 24 + settle + 5, late + 30 + settle + 5);
  CHECK((pool_use[99].in_use > 0 && st_pool_scale_resets == looked + 1));
  const uint64_t bound = moved + 1100 + W;   // (over the bound, high VRAM floor, and memory emergency: held images go over cap/emergency)
  frame_no = bound;
  dead_one(6, 96, 4 * MB), dead_one(7, 96, 4 * MB);
  frame_no = bound + 1;
  cap_bytes = 4 * MB;
  pool_trim();
  CHECK((pool_n == 1 && pool_bytes == 4 * MB));
  cap_bytes = 1ull << 30, pool_pressure = 2, pool_emergency = false;
  pool_trim();
  CHECK((pool_n == 1 && pool_bytes == 4 * MB));   // (high VRAM pressure keeps held shape inside the 48 MB floor)
  pool_emergency = true;
  pool_trim();
  CHECK(pool_n == 0);   // (memory emergency flushes to 0 MB even for held shapes)
  pool_pressure = 0, pool_emergency = false;
  pool_live_add(96, -1), pool_live_add(96, -1);
  CHECK_FALSE(pool_live.count(96));
  run_to(bound + 2, bound + 2 + W + 64);
  CHECK_FALSE(pool_use.count(96));
}

TEST_CASE("dynamic hold runs unrestricted inside the 48 MB cap under Linux UMA and 97-100% VRAM pressure while emergency drains completely") {
  pool_by_age.clear(), target_pool.clear(), by_class.clear(), taken_by_size.clear();
  pool_use.clear(), pool_live.clear();
  pool_bytes = pool_n = 0;
  use_on = true;
  cap_bytes = 512 * MB;
  floor_bytes_cfg = mkwvk::target_pool::kPressureFloorMB << 20;
  pool_pressure = 0, pool_linux_cap = false, pool_emergency = false;
  const uint64_t W = mkwvk::target_pool::kHoldWindow;
  const uint64_t base = 50000;
  // Build up a hot shape (96) that dynamically holds for 100 presents at 16 MB; shapes 97/98 are unheld one-offs
  pool_live_add(96, +1), pool_live_add(96, +1);
  run_to(base, base + W);
  // Put 4 x 16 MB targets (64 MB) before entering moderate Linux UMA pressure
  frame_no = base + W + 1;
  dead_one(0, 96, 16 * MB);
  dead_one(1, 96, 16 * MB);
  dead_one(2, 97, 16 * MB);
  dead_one(3, 98, 16 * MB);
  CHECK((pool_n == 4 && pool_bytes == 64 * MB));
  // Enter moderate Linux UMA pressure: pool_trim caps to 48 MB (oldest trimmed even though held)
  pool_pressure = 1, pool_linux_cap = true;
  pool_trim();
  CHECK((pool_n == 3 && pool_bytes == 48 * MB));
  // Post-trim admission while pressed enforces <= 48 MB immediately and drops an oversized (>48 MB) target without evicting warm ones
  dead_one(4, 99, 64 * MB);
  CHECK((pool_n == 3 && pool_bytes == 48 * MB && !target_pool.count(99)));
  // All 3 targets (1 held 96 + 2 unheld 97/98) stay warm for 8 presents
  run_to(base + W + 2, base + W + 9);
  CHECK((pool_n == 3 && pool_bytes == 48 * MB));
  // After 8 presents unused, unheld shapes 97/98 trim cleanly while hot shape 96 stays dynamically held inside the 48 MB cap
  frame_no = base + W + 10;
  pool_trim();
  CHECK((pool_n == 1 && pool_bytes == 16 * MB && target_pool.count(96)));
  // Held shape 96 is also protected from pool_take_memory() under Linux UMA pressure
  {
    need = {16 * MB, 64 << 10, 1u << 2};
    ImageNeed ask{&the_ci};
    VkImage got_img = VK_NULL_HANDLE;
    VmaAllocation got_alloc = nullptr;
    CHECK_FALSE(pool_take_memory(ask, got_img, got_alloc));
    CHECK(pool_n == 1);
  }
  // Discrete 97-100% VRAM pressure (pool_pressure = 2, pool_linux_cap = false, !pool_emergency): keeps up to 48 MB cap,
  // enforces cap immediately on post-trim admission, trims unheld shapes after 8 presents (not 64), and keeps hot shape 96 held
  pool_linux_cap = false, pool_pressure = 2;
  frame_no = base + W + 11;
  dead_one(5, 96, 16 * MB);
  dead_one(6, 97, 16 * MB);
  dead_one(7, 98, 16 * MB);   // (4th 16 MB target: pool_put immediately trims oldest to stay at 48 MB)
  CHECK((pool_n == 3 && pool_bytes == 48 * MB));
  run_to(base + W + 12, base + W + 19);
  CHECK((pool_n == 3 && pool_bytes == 48 * MB));
  frame_no = base + W + 20;
  pool_trim();
  CHECK((pool_n == 1 && pool_bytes == 16 * MB && target_pool.count(96)));
  // Disabling the cap (RX_VK_TARGET_POOL_FLOOR_MB=0) restores 0 MB flush at pool_pressure = 2
  floor_bytes_cfg = 0;
  pool_trim();
  CHECK((pool_n == 0 && pool_bytes == 0));
  // F1: emergency drains MORE than 64 pooled images in a single pool_trim() and rejects post-drain returns via pool_put()
  floor_bytes_cfg = mkwvk::target_pool::kPressureFloorMB << 20;
  pool_pressure = 0, pool_linux_cap = false, pool_emergency = false;
  frame_no = base + W + 21;
  std::vector<VmaAllocation_T> many_allocs(70);
  for (int i = 0; i < 70; i++) {
    many_allocs[i].id = 200 + i;
    fit_info[&many_allocs[i]] = {1 * MB, 0, 2, false};
    Dead d{};
    d.image = (VkImage)(uintptr_t)(0x5000 + i);
    d.allocation = &many_allocs[i];
    d.bytes = 1 * MB;
    d.pool_key = 96;
    pool_put(d);
  }
  CHECK((pool_n == 70 && pool_bytes == 70 * MB));
  pool_emergency = true;
  pool_trim();
  CHECK_MESSAGE((pool_n == 0 && pool_bytes == 0), "emergency trim left images pooled past the 64-item step cap");
  // Post-drain return while pool_emergency is active must destroy immediately and never re-enter the pool
  const size_t destroyed_before = destroyed_images.size();
  dead_one(8, 96, 16 * MB);
  CHECK((pool_n == 0 && pool_bytes == 0));
  CHECK(destroyed_images.size() == destroyed_before + 1);
  pool_pressure = 0, pool_linux_cap = false, pool_emergency = false, use_on = false;
  pool_live_add(96, -1), pool_live_add(96, -1);
}
}  // namespace
}  // namespace mkwvk

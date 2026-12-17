// target_pool.h's rules: the pool's default bound (a twelfth of the allowance, 256 to 768 MB), which pooled memory a new
// target may take by size (fits, verdict, miss_reason), size classes, the take's switch, the idle wait and the dynamic hold.
#include "check.h"
#include "gpu/vk/target_pool.h"
using namespace mkwvk::target_pool;
constexpr unsigned long long MB = 1ull << 20;

TEST_CASE("the pool's default bound") {
  CHECK(default_mb(0) == 256);
  const unsigned long long table[][2] = {{2048, 256}, {3300, 275}, {7000, 583}, {9500, 768}, {11229, 768}, {23000, 768}};
  for (const auto& r : table) CHECK_MESSAGE(default_mb(r[0] << 20) == r[1], r[0], " MB allowed");
}

TEST_CASE("a pooled allocation fits a need of its memory type, aligned, up to 1.5 times its size, never dedicated") {
  // fits(pooled bytes, offset, memory type, dedicated, need bytes, alignment, memory type bits)
  CHECK(fits(4 * MB, 0, 2, false, 4 * MB, 65536, 1u << 2));
  CHECK(fits(6 * MB, 0, 2, false, 4 * MB, 65536, 1u << 2));
  CHECK_FALSE(fits(6 * MB + 1, 0, 2, false, 4 * MB, 65536, 1u << 2));
  CHECK_FALSE(fits(4 * MB - 1, 0, 2, false, 4 * MB, 65536, 1u << 2));
  CHECK_FALSE(fits(4 * MB, 0, 2, false, 4 * MB, 65536, (1u << 1) | (1u << 3)));
  CHECK(fits(4 * MB, 0, 3, false, 4 * MB, 65536, (1u << 1) | (1u << 3)));
  CHECK_FALSE(fits(4 * MB, 4096, 2, false, 4 * MB, 65536, 1u << 2));
  CHECK(fits(4 * MB, 3 * 65536, 2, false, 4 * MB, 65536, 1u << 2));
  CHECK_FALSE(fits(4 * MB, 0, 2, true, 4 * MB, 65536, 1u << 2));
  CHECK_FALSE(fits(4 * MB, 0, 2, false, 0, 65536, 1u << 2));
  CHECK_FALSE(fits(4 * MB, 0, 40, false, 4 * MB, 65536, ~0u));
  CHECK(fits(4 * MB, 12, 2, false, 4 * MB, 0, 1u << 2));   // (alignment 0 counts as 1)
  CHECK(fits(439ull * 439 * 4, 0, 0, false, 397ull * 397 * 4, 1024, 1));   // (the next frame's shadow map)
  CHECK_FALSE(fits(439ull * 439 * 4, 0, 0, false, 300ull * 300 * 4, 1024, 1));
  CHECK_FALSE(takeable_by_size(100, 100, 1));
  CHECK(takeable_by_size(101, 100, 1));
  CHECK(takeable_by_size(108, 100, 1));
  CHECK(kSizeTakeIdle >= 1);
  CHECK(verdict(4 * MB, 0, 2, false, 4 * MB, 65536, 1u << 2) == Fit::fits);
  CHECK(verdict(4 * MB, 0, 2, true, 4 * MB, 65536, 1u << 2) == Fit::own_memory);
  CHECK(verdict(4 * MB, 0, 2, false, 4 * MB, 65536, 1u << 3) == Fit::type);
  CHECK(verdict(4 * MB, 4096, 2, false, 4 * MB, 65536, 1u << 2) == Fit::alignment);
  CHECK(verdict(4 * MB - 1, 0, 2, false, 4 * MB, 65536, 1u << 2) == Fit::too_small);
  CHECK(verdict(6 * MB + 1, 0, 2, false, 4 * MB, 65536, 1u << 2) == Fit::too_big);
  Tally t, big;
  add(t, false, Fit::fits, 4 * MB);
  CHECK(miss_reason(t) == Miss::too_new);
  add(t, true, Fit::type, 4 * MB);
  CHECK(miss_reason(t) == Miss::unusable);
  add(t, true, Fit::too_small, 3 * MB);
  add(t, true, Fit::too_small, 3 * MB + 512 * 1024);
  CHECK(miss_reason(t) == Miss::too_small);
  CHECK(t.largest_small == 3 * MB + 512 * 1024);
  add(t, true, Fit::too_big, 9 * MB);
  CHECK(miss_reason(t) == Miss::between);
  add(big, true, Fit::too_big, 9 * MB);
  CHECK(miss_reason(big) == Miss::too_big);
}

TEST_CASE("size classes, the take's switch and the pool's idle wait") {
  const unsigned long long block = 16 * MB, K64 = 64 * 1024;
  CHECK(class_bytes(4096, block) == K64);
  CHECK(class_bytes(K64, block) == K64);
  CHECK(class_bytes(block + 1, block) == 0);
  CHECK(class_bytes(0, block) == 0);
  CHECK(class_bytes(15 * MB, block) == block);
  auto r64 = [&](unsigned long long x) { return (x + K64 - 1) / K64 * K64; };
  for (unsigned long long need = 1; need <= block; need += need / 97 + 4093) {
    const unsigned long long c = class_bytes(need, block);
    INFO(need);
    REQUIRE((c >= need && c <= block && c % K64 == 0 && c <= r64(need * 5 / 4) && fits(c, 0, 0, false, need, 1, 1)));
    if (block / r64(need) < 8) REQUIRE(block / c == block / r64(need));   // (as many to a block, up to 7)
    REQUIRE(class_bytes(c, block) == c);
  }
  CHECK(block / class_bytes(1280ull * 800 * 8, block) == 2);
  CHECK(class_bytes(401ull * 401 * 4, block) == class_bytes(410ull * 410 * 4, block));
  CHECK(class_key(2, K64) != class_key(3, K64));
  // RX_VK_TARGET_REUSE_MEMORY: 0 off, 1 the take by size (unset on a discrete GPU), 2 classes too (unset on an integrated one)
  CHECK(reuse_level("2", false) == 2);
  CHECK(reuse_level("7", false) == 2);
  CHECK(reuse_level(nullptr, true) == 2);
  CHECK(reuse_level(nullptr, false) == 1);
  CHECK(reuse_level("", false) == 1);
  CHECK(reuse_level("0", true) == 0);
  CHECK(reuse_level("-3", false) == 0);
  CHECK(reuse_level("1", true) == 1);
  // the pool's wait: 64 presents on an integrated GPU taking by size, else 8; RX_VK_POOL_IDLE as set, at least 1
  CHECK(idle_presents(nullptr, 1, true) == 64);
  CHECK(idle_presents(nullptr, 2, true) == 64);
  CHECK(kIdlePresentsReuse == 64);
  CHECK(idle_presents(nullptr, 1, false) == 8);
  CHECK(idle_presents(nullptr, 2, false) == 8);
  CHECK(idle_presents(nullptr, 0, true) == 8);
  CHECK(kIdlePresents == 8);
  CHECK(idle_presents("120", 0, false) == 120);
  CHECK(idle_presents("16", 2, true) == 16);
  CHECK(idle_presents("0", 2, true) == 1);
  CHECK(idle_presents("-5", 0, false) == 1);
}

TEST_CASE("the dynamic hold: a shape's use over the last kHoldWindow presents sets its images' wait") {
  static_assert(kHoldWindow == 500);
  Use u;
  u.tick(1, 2);
  for (unsigned long long p = 2; p <= kHoldWindow; p++) u.tick(p, 1);
  CHECK(u.most() == 2);
  CHECK(u.in_use == kHoldWindow);
  u.tick(kHoldWindow + 1, 1);
  CHECK(u.most() == 1);
  CHECK(u.wait(8, 16ull << 20) == 100);
  CHECK(u.wait(8, 64ull << 20) == 100);
  CHECK(u.wait(8, 4ull << 20) == 400);
  CHECK(u.wait(8, 64 * 1024) == 1000);
  CHECK(u.wait(2000, 16ull << 20) == 2000);
  Use half;
  for (unsigned long long p = 1; p <= kHoldWindow; p++) half.tick(p, p % 2);
  CHECK(half.in_use == kHoldWindow / 2);
  CHECK(half.wait(8, 16ull << 20) == 25);
  CHECK_FALSE(half.stale(2 * kHoldWindow - 1));
  CHECK(half.stale(2 * kHoldWindow));
}

TEST_CASE("universal target pool cap keeps working set warm under 97-100% VRAM and moderate Linux UMA pressure, flushing to 0 on emergency") {
  static_assert(kPressureFloorMB == 48);
  const uint64_t full = 450 * MB;
  // RX_VK_TARGET_POOL_FLOOR_MB parsing: unset -> 48 MB, <=0 / non-numeric -> 0 (off), clamped to kMaxMB without overflow
  CHECK(floor_bytes(nullptr) == 48 * MB);
  CHECK(floor_bytes("") == 48 * MB);
  CHECK(floor_bytes("0") == 0);
  CHECK(floor_bytes("-16") == 0);
  CHECK(floor_bytes("abc") == 0);
  CHECK(floor_bytes("64") == 64 * MB);
  CHECK(floor_bytes("9999") == kMaxMB * MB);
  CHECK(floor_bytes("99999999999") == kMaxMB * MB);
  // VRAM emergency boundary (matches vram_compact::floor_within: cap holds through 100% allowance, drops past it)
  CHECK_FALSE(emergency_vram(false, 9000 * MB, 8000 * MB));
  CHECK_FALSE(emergency_vram(true, 9000 * MB, 0));
  CHECK_FALSE(emergency_vram(true, 7900 * MB, 8000 * MB));
  CHECK_FALSE(emergency_vram(true, 8000 * MB, 8000 * MB));
  CHECK(emergency_vram(true, 8000 * MB + 1, 8000 * MB));
  // Normal: full cap, base idle, size classes on (unless effective cap is 0)
  CHECK(pressure_cap(full, 0, false) == full);
  CHECK(pressure_idle(64, false) == 64);
  CHECK(size_classes_allowed(0, false, full));
  CHECK_FALSE(size_classes_allowed(0, false, 0));   // (F4: emergency or disabled cap turns off size-class rounding even at pressure 0)
  // VRAM pressed (level 1, not Linux cap): halved cap, base idle, size classes off
  CHECK(pressure_cap(full, 1, false) == full / 2);
  CHECK(pressure_idle(64, false) == 64);
  CHECK_FALSE(size_classes_allowed(1, false, full / 2));
  // Moderate Linux UMA pressure (level 1 + linux_cap, VRAM healthy): capped at up to 48 MB, idle <= 8, size classes on if cap > 0
  CHECK(pressure_cap(full, 1, true) == 48 * MB);
  CHECK(pressure_cap(32 * MB, 1, true) == 16 * MB);   // (respects smaller user RX_VK_TARGET_POOL_MB, stays monotonic)
  CHECK(pressure_idle(64, true) == 8);
  CHECK(pressure_idle(4, true) == 4);
  CHECK(size_classes_allowed(1, true, 48 * MB));
  CHECK_FALSE(size_classes_allowed(1, true, 0));      // (F4: zero floor disables size classes under Linux pressure too)
  // High VRAM pressure (level 2, 97-100% allowance, no emergency): keeps up to 48 MB cap (or custom cap; 0 disables)
  CHECK(pressure_cap(full, 2, false) == 48 * MB);
  CHECK(pressure_cap(full, 2, true) == 48 * MB);
  CHECK(pressure_cap(32 * MB, 2, false) == 16 * MB);   // (monotonic with level 1 when full_cap < 2 * cap)
  CHECK(pressure_cap(full, 2, false, 64 * MB, false) == 64 * MB);
  CHECK(pressure_cap(full, 2, false, 0, false) == 0);
  CHECK(pressure_cap(full, 1, true, 0, false) == 0);
  CHECK_FALSE(size_classes_allowed(2, true, 48 * MB));
  CHECK_FALSE(size_classes_allowed(2, false, 48 * MB));
  // Memory emergency (used > allowed, driver OOM / submit refusal, or critical Linux RAM) or cap 0: always 0
  CHECK(pressure_cap(full, 0, false, 48 * MB, true) == 0);
  CHECK(pressure_cap(full, 1, true, 48 * MB, true) == 0);
  CHECK(pressure_cap(full, 2, false, 48 * MB, true) == 0);
  CHECK(pressure_cap(full, 2, true, 48 * MB, true) == 0);
  CHECK(pressure_cap(0, 0, false, 48 * MB, false) == 0);
}

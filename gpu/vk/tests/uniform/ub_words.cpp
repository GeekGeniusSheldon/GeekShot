// vk_replay.cpp's uniform reads (cut): ub_gap remembers the gap no update covers around a miss, and ub_read's word
// cache keeps aligned handles 512 bytes or a page apart in separate slots, never returning another address's word,
// and reads again on a new recording, a changed page stamp or an update.
#include "check.h"
#include "std_all.h"
#include <array>
#include "cut/ub_update_struct.inc"
};
#include "cut/ub_gap_fn.inc"

uint64_t rec_value_now = 1, reads = 0;
uint32_t stamp = 1;
size_t ub_limit = SIZE_MAX;
bool fail_read = false;
std::deque<UbUpdate> ub_updates;
uint32_t memory_page_stamp(uint64_t) { return stamp; }
bool ub_gap_holds(uint64_t addr, uint64_t n, size_t first, size_t lim) {
  for (size_t i = first; i < lim; i++)
    if (ub_updates[i].dst < addr + n && addr < ub_updates[i].dst + ub_updates[i].bytes.size()) return false;
  return true;
}
bool ub_try_gap(size_t first, size_t lim, uint64_t addr, uint64_t n) { return ub_gap_holds(addr, n, first, lim); }
bool memory_read_as_submitted(uint64_t addr, void* dst, uint64_t n) {
  reads++;
  for (uint64_t i = 0; i < n; i++) static_cast<uint8_t*>(dst)[i] = (uint8_t)((addr + i) >> 9);
  return !fail_read;
}
#include "cut/ub_word_cache.inc"

TEST_CASE("a miss remembers the gap around it until the next update") {
  const std::deque<UbUpdate> updates = {{0, 100, std::vector<uint8_t>(10)}, {0, 200, std::vector<uint8_t>(10)}};
  const auto first = updates.cbegin(), last = updates.cend();
  const uint64_t M = ~uint64_t{0};
  uint64_t lo = 1, hi = 1;
  CHECK(ub_gap(first, last, 150, 4, &lo, &hi));
  CHECK((lo == 110 && hi == 200));
  CHECK(ub_gap(first, last, 110, 90, &lo, &hi));
  CHECK((lo == 110 && hi == 200));
  CHECK_FALSE(ub_gap(first, last, 108, 4, &lo, &hi));
  CHECK_FALSE(ub_gap(first, last, 190, 20, &lo, &hi));
  CHECK(ub_gap(first, first, 5, 5, &lo, &hi));
  CHECK((lo == 0 && hi == M));
  CHECK(ub_gap({}, {}, 5, 5, &lo, &hi));
  CHECK((lo == 0 && hi == M));
  CHECK_FALSE(ub_gap(first, last, M - 2, 8, &lo, &hi));
  CHECK(ub_gap(first + 1, last, 105, 4, &lo, &hi));
  CHECK((lo == 0 && hi == 200));
  CHECK(ub_gap(first, last - 1, 205, 4, &lo, &hi));
  CHECK((lo == 110 && hi == M));
  CHECK(ub_gap(first, last, 250, 4, &lo, &hi));
  CHECK((lo == 210 && hi == M));
}

// 1000 reads alternating between two addresses: each read from memory once
static void alternate(uint64_t a, uint64_t b, uint32_t va, uint32_t vb) {
  rec_value_now++, reads = 0;
  uint32_t v = 0;
  for (int i = 0; i < 1000; i++) {
    REQUIRE(ub_read(i % 2 ? b : a, &v, 4));
    REQUIRE(v == (i % 2 ? vb : va));
  }
  CHECK(reads == 2);
}

TEST_CASE("aligned uniform words stay cached; collisions, recordings, stamps and updates stay correct") {
  const uint64_t a = 0x100000040ull;
  alternate(a, a + 512, 0, 0x01010101u);
  alternate(a, a + 4096, 0, 0x08080808u);
  alternate(0x7ffc, 0x8000, 0x3f3f3f3fu, 0x40404040u);   // (collided under an XOR mix)
  // the index's whole period (word bits 0..20) and its wrap: no slot repeats within 64 words; the closest repeat is 126
  std::array<int64_t, 128> last;
  last.fill(-1);
  uint64_t closest = UINT64_MAX;
  for (uint64_t word = 0; word < (1ull << 21) + 128; word++) {
    const uint32_t slot = ub_word_index(word * 4);
    REQUIRE(slot < last.size());
    if (last[slot] >= 0) closest = std::min(closest, word - (uint64_t)last[slot]);
    last[slot] = (int64_t)word;
  }
  CHECK(closest == 126);
  rec_value_now++, reads = 0;
  uint32_t v = 0;
  for (int pass = 0; pass < 2; pass++)
    for (uint64_t addr = 0x7f80; addr < 0x7f80 + 256; addr += 4) {
      REQUIRE(ub_read(addr, &v, 4));
      CHECK(v == (uint32_t)((addr >> 9) & 255) * 0x01010101u);
    }
  CHECK(reads == 64);
  uint64_t collision = a + 4;
  while (ub_word_index(collision) != ub_word_index(a)) collision += 4;
  CHECK(ub_read(collision, &v, 4));
  CHECK(ub_read(a, &v, 4));
  CHECK(v == 0);
  auto before = reads;
  rec_value_now++;
  CHECK(ub_read(a, &v, 4));
  CHECK(reads == before + 1);
  before = reads, stamp++;
  CHECK(ub_read(a, &v, 4));
  CHECK(reads == before + 1);
  ub_updates.push_back({0, a, {0x12, 0x34, 0x56, 0x78}});
  CHECK(ub_read(a, &v, 4));
  CHECK(v == 0x78563412u);
  fail_read = true;
  CHECK_FALSE(ub_read(a, &v, 4));
}

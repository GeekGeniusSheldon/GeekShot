// Textures prepared ahead of their first draw (RX_VK_TEX_AHEAD, gpu/vk/texture_ahead.h): the signature, its place, the
// allowance after light frames, the room, the queue, what is learnt and the list's file; and where the renderer uses them.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/texture_ahead.h"
#include "std_all.h"
using namespace mkwvk::texture_ahead;

TEST_CASE("the signature: a texture's shape and a sample of its storage, at its place") {
  std::vector<uint8_t> a(4096), b;
  for (size_t i = 0; i < a.size(); i++) a[i] = (uint8_t)(i * 7 + 3);
  b = a;
  const uint64_t sa = signature(0x4b, 256, 256, 1, 9, a.size(), a.data());
  CHECK(sa != 0);
  CHECK(sa == signature(0x4b, 256, 256, 1, 9, b.size(), b.data()));
  CHECK(sa != signature(0x4c, 256, 256, 1, 9, a.size(), a.data()));
  CHECK(sa != signature(0x4b, 128, 256, 1, 9, a.size(), a.data()));
  CHECK(sa != signature(0x4b, 256, 256, 1, 8, a.size(), a.data()));
  CHECK(sa != signature(0x4b, 256, 256, 1, 9, a.size() - 64, a.data()));
  b[0] ^= 1;
  CHECK(sa != signature(0x4b, 256, 256, 1, 9, b.size(), b.data()));
  b = a, b[b.size() - 1] ^= 1;
  CHECK(sa != signature(0x4b, 256, 256, 1, 9, b.size(), b.data()));
  CHECK(signature(0x4b, 256, 256, 1, 9, a.size(), nullptr) == 0);
  CHECK(signature(0x25, 4, 4, 1, 1, 16, a.data()) == signature(0x25, 4, 4, 1, 1, 16, a.data() + 100));   // (under 64 bytes: shape alone)
  CHECK(signature(0x25, 4, 4, 1, 1, 16, a.data()) != 0);
  CHECK(signature(0x25, 4, 4, 1, 1, 64, a.data()) != signature(0x25, 4, 4, 1, 1, 64, a.data() + 1));
  const uint64_t at_a = place(sa, 0x10a9cca400ull), at_b = place(sa, 0x10aa5e0e00ull);
  CHECK((at_a != 0 && at_a != at_b && at_a != sa));
  CHECK(at_a == place(sa, 0x10a9cca400ull));
  CHECK(place(sa + 1, 0x10a9cca400ull) != at_a);
  CHECK(place(0, 0x10a9cca400ull) == 0);
}

TEST_CASE("the allowance after light frames, the cache's room, what is learnt, the bounded list") {
  const int64_t ms = 1000000;
  for (int64_t draws : {5, 81, (int)kLightDraws - 1}) CHECK(allowance_ns(draws, 12 * ms) == 12 * ms);
  CHECK(allowance_ns(kLightDraws, 12 * ms) == 0);
  CHECK(allowance_ns(1188, 12 * ms) == 0);
  CHECK((kLightDraws >= 100 && kLightDraws <= 500));
  const uint64_t MB = 1ull << 20;
  CHECK(kReserveBytes == 256 * MB);
  CHECK(room(1000 * MB, 2400 * MB));
  CHECK(room(2144 * MB, 2400 * MB));
  CHECK_FALSE(room(2145 * MB, 2400 * MB));
  CHECK_FALSE(room(3000 * MB, 2400 * MB));
  CHECK_FALSE(room(0, 0));
  CHECK(learnable(1000, 1000));
  CHECK(learnable(1000, 1000 + kLearnMs));
  CHECK_FALSE(learnable(1000, 1000 + kLearnMs + 1));
  CHECK(kLearnMs >= 60000);
  DrawnList list;
  CHECK((list.add(5) && list.size() == 1));
  CHECK((!list.add(5) && list.size() == 1));
  for (uint64_t i = 1; list.size() < kDrawnMax; i++) REQUIRE(list.add(i << 8));
  CHECK((!list.add(5) && list.size() == kDrawnMax));
  CHECK((list.add(7) && list.size() == kDrawnMax && list.count(7) == 1));   // (full and a new one: one goes)
  CHECK(kDrawnMax >= 8192);
}

// A load of a save draws the same textures each time; the play after it draws thousands the list has not. The load's are the
// ones worth keeping: the next load of that save looks for them.
TEST_CASE("the full list keeps a load's textures through a long session") {
  const uint64_t kOld = 1ull << 40, kLoad = 2ull << 40, kPlay = 3ull << 40;
  DrawnList list;
  for (uint64_t i = 0; i < 1500; i++) REQUIRE(list.add(kLoad + i));      // (the first load of the save)
  for (uint64_t i = 0; i < 20000; i++) REQUIRE(list.add(kOld + i));      // (other sessions' since)
  for (uint64_t i = 0; i < 1500; i++) REQUIRE_FALSE(list.add(kLoad + i));   // (the save loaded again: all known)
  for (uint64_t i = 0; i < 30000; i++) REQUIRE(list.add(kPlay + i));     // (a long session in the areas after it)
  size_t load = 0, play = 0;
  for (uint64_t i = 0; i < 1500; i++) load += list.count(kLoad + i);
  for (uint64_t i = 0; i < 30000; i++) play += list.count(kPlay + i);
  CHECK(load == 1500);
  CHECK(play == 30000);
  CHECK(list.size() == kDrawnMax);
  for (uint64_t i = 0; i < 1500; i++) REQUIRE(list.use(kLoad + i));   // (prepared by the next load: used, not drawn)
  for (uint64_t i = 0; i < 31000; i++) REQUIRE(list.add((4ull << 40) + i));
  load = 0;
  for (uint64_t i = 0; i < 1500; i++) load += list.count(kLoad + i);
  CHECK(load == 1500);
  CHECK((!list.use(5) && list.count(5) == 0));   // (looked for and not there: not put in)
}

TEST_CASE("the queue: oldest first, a second after it was made; released, made again, stale") {
  Queue<int> q;
  int got = 0;
  q.made(0x1000, 0, 1), q.made(0x2000, 500, 2);
  CHECK(q.waiting() == 2);
  CHECK_FALSE(q.take(999, &got));
  CHECK((q.take(1000, &got) && got == 1));
  CHECK_FALSE(q.take(1000, &got));
  CHECK((q.take(1500, &got) && got == 2));
  CHECK((q.waiting() == 0 && !q.take(99999, &got)));
  q.made(0x1000, 2000, 3), q.made(0x2000, 2000, 4), q.gone(0x1000);
  CHECK((q.take(3000, &got) && got == 4));
  CHECK_FALSE(q.take(3000, &got));
  q.made(0x3000, 4000, 5), q.made(0x3000, 4600, 6);
  CHECK(q.waiting() == 1);
  CHECK_FALSE(q.take(5000, &got));
  CHECK((q.take(5600, &got) && got == 6));
  CHECK_FALSE(q.take(9000, &got));
  q.made(0x4000, 10000, 7), q.gone(0x4000), q.made(0x4000, 10100, 8);
  CHECK((q.take(11100, &got) && got == 8));
  q.made(0x5000, 20000, 9), q.made(0x6000, 139000, 10);
  CHECK((q.trim(140000) == 0 && q.waiting() == 2));
  CHECK((q.trim(140001) == 1 && q.waiting() == 1));
  CHECK((q.take(140001, &got) && got == 10));
  q.made(0x7000, 200000, 11);
  CHECK((!q.take(200000 + kStaleMs + 1, &got) && q.waiting() == 0));
  Queue<int> m;   // (when a texture was made, kept until released)
  int64_t at = -1;
  CHECK_FALSE(m.made_at(0x1000, &at));
  m.made(0x1000, 100, 1);
  CHECK((m.made_at(0x1000, &at) && at == 100));
  CHECK((m.take(1100, &got) && got == 1));
  CHECK((m.made_at(0x1000, &at) && at == 100));
  m.made(0x1000, 5000, 2);
  CHECK((m.made_at(0x1000, &at) && at == 5000));
  m.gone(0x1000);
  CHECK_FALSE(m.made_at(0x1000, &at));
  m.made(0x2000, 10000, 3);
  CHECK((m.trim(10000 + kStaleMs + 1) == 1 && m.made_at(0x2000, &at) && at == 10000));
}

TEST_CASE("the drawn list's file: saved, loaded, cut short, old versions and oversized ones refused") {
  TempDir dir;
  const std::string path = dir / "drawn.bin";
  DrawnList set{1, 2, 0xfeedfacecafebeefull}, back;
  CHECK((!load_drawn(path.c_str(), &back) && back.empty()));
  CHECK(save_drawn(path.c_str(), set));
  CHECK((load_drawn(path.c_str(), &back) && back == set));
  set.add(77), back.clear();
  CHECK(save_drawn(path.c_str(), set));
  CHECK((load_drawn(path.c_str(), &back) && back == set));
  CHECK(set.use(1));   // (the order of use is kept from run to run)
  back.clear();
  CHECK((save_drawn(path.c_str(), set) && load_drawn(path.c_str(), &back)));
  CHECK((!back.empty() && *back.begin() == 2 && back == set));
  auto write = [&](const void* head, size_t head_n, const void* rest, size_t rest_n) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    std::fwrite(head, 1, head_n, f), std::fwrite(rest, 1, rest_n, f), std::fclose(f);
    back.clear();
    return load_drawn(path.c_str(), &back) || !back.empty();
  };
  const std::string junk(8 + 8 + 4 * 8 - 3, 'x');
  CHECK_FALSE(write(junk.data(), junk.size(), nullptr, 0));
  const uint32_t old_head[2] = {kDrawnMagic, 2};
  const uint64_t none = 0;
  CHECK(kDrawnVersion == 3);
  CHECK_FALSE(write(old_head, sizeof old_head, &none, sizeof none));
  const uint32_t head[2] = {kDrawnMagic, kDrawnVersion};
  std::vector<uint64_t> many(kDrawnMax + 2, 9);
  many[0] = kDrawnMax + 1;   // (the count, then the entries)
  CHECK_FALSE(write(head, sizeof head, many.data(), many.size() * sizeof(uint64_t)));
}

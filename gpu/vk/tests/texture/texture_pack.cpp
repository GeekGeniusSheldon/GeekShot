// Texture packs replaced at upload (gpu/vk/texture_pack.h): the numbers match texture_ahead's signature and
// reuse_upload's blocks hash (to past one 64 MB piece), the two-stage lookup (signature, then the full hash; an ASTC
// upload's own hash; S5's slack), the override's lifetime rules and the cache of the pack's images.
#include "check.h"
#include "gpu/vk/texture_pack.h"
#include "gpu/vk/texture_ahead.h"
#include "std_all.h"
using namespace mkwvk;
struct Storage {   // (a texture's storage as the upload reads it, each read counted)
  std::vector<uint8_t> b;
  int runs = 0;
  uint64_t hashed = 0;
  auto reader() {
    return [this](uint64_t off, uint8_t* out) { return off + 64 <= b.size() && (runs++, memcpy(out, b.data() + off, 64), true); };
  }
  auto bytes() {
    return [this](uint64_t off, uint64_t n) -> const uint8_t* { return off + n > b.size() ? nullptr : (hashed += n, b.data() + off); };
  }
};
static std::vector<uint8_t> pattern(size_t n, uint32_t seed) {
  std::vector<uint8_t> v(n);
  uint32_t x = seed * 2654435761u + 1;
  for (auto& c : v) x = x * 1664525u + 1013904223u, c = (uint8_t)(x >> 24);
  return v;
}
struct Img {
  int users = 0;
  uint64_t bytes = 0, last_frame = 0;
  bool decoding = false;
  bool busy() const { return decoding; }
};

TEST_CASE("the full hash is reuse_upload's blocks hash, the signature texture_ahead's") {
  for (size_t n : {0, 1, 31, 32, 33, 63, 64, 65, 100, 1000, 4096, 177152, 1 << 20, (64 << 20) + 33}) {
    CAPTURE(n);
    Storage s{pattern(n, (uint32_t)n)};
    static const uint8_t none[1] = {0};   // (an empty vector's data() may be null: texture_ahead's "cannot be read")
    CHECK(texture_pack::sample_signature(n, s.reader()) == texture_ahead::signature(0, 0, 0, 0, 0, n, n ? s.b.data() : none));
    CHECK(s.runs == (n >= 64 ? 8 : 0));
    astc_reuse::Hasher h;   // (as reuse_upload adds a storage: 64 MB pieces)
    for (uint64_t at = 0; at < n; at += 64ull << 20) h.add(s.b.data() + at, std::min<uint64_t>(64ull << 20, n - at));
    CHECK(texture_pack::full_hash(n, s.bytes()) == (h.h | 1));
  }
}

TEST_CASE("the table and the two-stage lookup") {
  Storage a{pattern(177152, 1)}, b{pattern(177152, 2)}, c{pattern(486400, 3)};
  texture_pack::Table t;
  CHECK(t.empty());
  auto wanted = [](Storage& s, int index) {
    Storage view{s.b};
    return texture_pack::Wanted{texture_pack::full_hash(s.b.size(), view.bytes()), texture_pack::sample_signature(s.b.size(), view.reader()),
                                s.b.size(), index};
  };
  t.add(wanted(a, 0)), t.add(wanted(c, 1)), t.add({0, 5, 100, 9});   // (no hash: not added)
  CHECK(t.size() == 2);
  {
    Storage s{a.b};
    texture_pack::Counts n;
    const texture_pack::Wanted* w = texture_pack::lookup(t, s.b.size(), 0, s.reader(), s.bytes(), &n);
    CHECK((w && w->index == 0));
    CHECK((n.signatures == 1 && n.candidates == 1 && n.hashed == 1 && s.hashed == s.b.size()));
  }
  {
    Storage s{b.b};   // (other bytes of the same size: never hashed in full)
    texture_pack::Counts n;
    CHECK_FALSE(texture_pack::lookup(t, s.b.size(), 0, s.reader(), s.bytes(), &n));
    CHECK((n.signatures == 1 && n.candidates == 0 && s.hashed == 0));
  }
  {
    Storage s{pattern(4096, 9)};   // (a size nothing replaces: no read)
    texture_pack::Counts n;
    CHECK_FALSE(texture_pack::lookup(t, s.b.size(), 0, s.reader(), s.bytes(), &n));
    CHECK((n.signatures == 0 && s.runs == 0));
  }
  {
    Storage s{a.b};   // (an ASTC upload's own hash: not hashed again)
    texture_pack::Counts n;
    const uint64_t known = texture_pack::full_hash(s.b.size(), Storage{a.b}.bytes());
    CHECK(texture_pack::lookup(t, s.b.size(), known, s.reader(), s.bytes(), &n) != nullptr);
    CHECK((n.hashed == 0 && s.hashed == 0));
  }
  {
    Storage s{a.b};   // (the same sampled runs, other bytes between them)
    s.b[1000] ^= 0x40;
    texture_pack::Counts n;
    CHECK_FALSE(texture_pack::lookup(t, s.b.size(), 0, s.reader(), s.bytes(), &n));
    CHECK((n.candidates == 1 && n.hashed == 1 && n.hits == 0));
  }
  {
    Storage s{a.b};   // (S5's slack: padding past the data)
    s.b.resize(a.b.size() + 65536, 0xCD);
    const texture_pack::Wanted* w = texture_pack::lookup(t, s.b.size(), 0, s.reader(), s.bytes());
    CHECK((w && w->index == 0 && s.hashed == a.b.size()));
    Storage far{a.b};
    far.b.resize(a.b.size() + texture_pack::kSlack + 1, 0);
    CHECK_FALSE(texture_pack::lookup(t, far.b.size(), 0, far.reader(), far.bytes()));
    Storage shorter{std::vector<uint8_t>(a.b.begin(), a.b.end() - 512)};
    CHECK_FALSE(texture_pack::lookup(t, shorter.b.size(), 0, shorter.reader(), shorter.bytes()));
  }
  texture_pack::Table u;   // (the later pack wins)
  u.add(wanted(a, 3)), u.add(wanted(a, 7));
  Storage s{a.b};
  const texture_pack::Wanted* w = texture_pack::lookup(u, s.b.size(), 0, s.reader(), s.bytes());
  CHECK((u.size() == 1 && w && w->index == 7));
  texture_pack::Table v;   // (sizes: nearest first, at most kMaxSizes)
  for (int i = 0; i < 10; i++) v.add({(uint64_t)i + 10, 1, 100000 - (uint64_t)i * 1000, i});
  uint64_t out[texture_pack::kMaxSizes];
  CHECK(v.sizes_for(100000, out) == texture_pack::kMaxSizes);
  CHECK((out[0] == 100000 && out[1] == 99000));
  CHECK(v.sizes_for(50, out) == 0);
}

TEST_CASE("the override's lifetime, and the cache of the pack's images") {
  using namespace texture_pack;
  CHECK(keeps(false, false));
  CHECK_FALSE(keeps(true, false));   // (the GPU wrote it)
  CHECK_FALSE(keeps(false, true));   // (uploaded again)
  CHECK(replaceable(true, 1, 1, false, false, true));
  CHECK_FALSE(replaceable(true, 6, 1, true, false, true));   // (cube)
  CHECK_FALSE(replaceable(true, 3, 1, false, false, true));   // (array)
  CHECK_FALSE(replaceable(false, 1, 1, false, false, true));   // (3D)
  CHECK_FALSE(replaceable(true, 1, 4, false, false, true));   // (multisampled)
  CHECK_FALSE(replaceable(true, 1, 1, false, false, false));   // (float, integer or depth sampling)
  CHECK(view_takes(true, true, 0, 10, 10));
  CHECK_FALSE(view_takes(false, true, 0, 10, 10));
  CHECK_FALSE(view_takes(true, true, 2, 8, 10));
  CHECK_FALSE(view_takes(true, true, 0, 1, 10));
  CHECK_FALSE(view_takes(true, false, 0, 10, 10));
  CHECK((chain_levels(1, 1) == 1 && chain_levels(1024, 256) == 11 && chain_levels(1000, 3) == 10));
  Images<Img> imgs;
  Img *x = imgs.add(1, std::make_unique<Img>()), *y = imgs.add(2, std::make_unique<Img>()), *z = imgs.add(3, std::make_unique<Img>());
  x->bytes = y->bytes = z->bytes = 100;
  CHECK((imgs.find(2) == y && !imgs.find(4)));
  Images<Img>::attach(x), Images<Img>::attach(x), Images<Img>::attach(y);
  Images<Img>::detach(y, 50), Images<Img>::detach(x, 60);
  CHECK((x->users == 1 && y->users == 0 && y->last_frame == 50));
  z->last_frame = 40;
  CHECK(imgs.trim(300).empty());
  auto gone = imgs.trim(150);
  CHECK((gone.size() == 2 && gone[0].get() == z && gone[1].get() == y));
  CHECK((imgs.find(1) == x && imgs.count() == 1));
  Img* d = imgs.add(5, std::make_unique<Img>());
  d->bytes = 1000, d->decoding = true;
  CHECK((imgs.trim(0).empty() && imgs.find(5) == d));
  Images<Img>::detach(d, 1), Images<Img>::detach(d, 2);
  CHECK(d->users == 0);
}

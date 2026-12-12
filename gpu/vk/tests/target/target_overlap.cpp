// texture_frame's drawn_over_shifted (vk_texture.cpp, cut): a render target newer targets drew over from another start
// after its last use is a dead transient one; their parts add up; RX_VK_TARGET_LAYERS_OVER lets layered ones go too.
#include "check.h"
#include "gpu/vk/target_overlap.h"
#include "std_all.h"
namespace mkwvk {
struct Texture {
  uint64_t gpu = 0, guest_size = 0, last_frame = 0, last_written = 0, first_render_frame = 1;
  bool gpu_written = true;
  uint32_t depth = 1, levels = 1, layers = 1;
};
struct Span { uint64_t lo, hi, written; };
static bool layers_over = false;
static bool target_layers_over_on() { return layers_over; }
static uint32_t layers_of_first = 1;
// Whether [lo, hi), last used at frame 100, goes as drawn over by the newer targets beside it
static bool dead(uint64_t lo, uint64_t hi, const std::vector<Span>& newer) {
  std::vector<Texture> all(1);
  all[0].gpu = lo, all[0].guest_size = hi - lo, all[0].last_frame = all[0].last_written = 100, all[0].layers = layers_of_first;
  for (const Span& s : newer) {
    Texture t;
    t.gpu = s.lo, t.guest_size = s.hi - s.lo, t.last_frame = t.last_written = s.written;
    all.push_back(t);
  }
  std::vector<const Texture*> by_start;
  for (const Texture& t : all) by_start.push_back(&t);
  std::sort(by_start.begin(), by_start.end(), [](const Texture* a, const Texture* b) { return a->gpu < b->gpu; });
  uint64_t longest = 0;
  for (const Texture* t : by_start) longest = std::max(longest, t->guest_size);
#include "cut/tex_drawn_over_shifted.inc"
  ;
  return drawn_over_shifted(&all[0]);
}
}  // namespace mkwvk

TEST_CASE("a transient target drawn over from a shifted start is dead") {
  using mkwvk::dead;
  const uint64_t size = 768ull * 432 * 8, a = 0x10005db1600, b = a + 0x128200, e = a + size, s16 = size / 16;
  CHECK(dead(a, e, {{b, b + size, 101}}));
  CHECK(dead(b, b + size, {{a, e, 101}}));
  CHECK_FALSE(dead(a, e, {{b, b + size, 100}}));   // (written before the last use)
  CHECK_FALSE(dead(a, e, {{b, b + size, 40}}));
  CHECK_FALSE(dead(a, e, {{a, a + size / 2, 101}}));   // (the same start: drawn_over's case)
  CHECK_FALSE(dead(a, e, {{a + 4096, e - 4096, 101}}));   // (a view inside it)
  CHECK(dead(a + 4096, e, {{a, a + 2 * size, 101}}));
  CHECK(dead(a, a + 8 * 4096, {{a + 7 * 4096, a + 20 * 4096, 101}}));   // (an eighth is enough)
  CHECK_FALSE(dead(a, a + 8 * 4096, {{a + 7 * 4096 + 1, a + 20 * 4096, 101}}));
  CHECK_FALSE(dead(a, e, {{e, e + size, 101}}));
  CHECK_FALSE(dead(a, e, {{b, b, 101}}));
  // several newer targets: their parts add up, overlapping parts once
  CHECK_FALSE(dead(a, e, {{a - s16, a + s16, 101}}));
  CHECK(dead(a, e, {{a - s16, a + s16, 101}, {e - s16, e + s16, 101}}));
  CHECK_FALSE(dead(a, e, {{a - s16, a + s16, 101}, {e - s16, e + s16, 99}}));
  CHECK_FALSE(dead(a, e, {{a - s16, a + s16, 101}, {a + 4096, a + size / 2, 101}}));
  CHECK(dead(a, e, {{a - s16, a + s16, 101}, {a + 4096, a + size / 2, 101}, {e - s16, e + s16, 101}}));
  CHECK_FALSE(dead(a, a + 64 * 1024, {{a - 5 * 1024, a + 5 * 1024, 101}, {a - 2 * 1024, a + 4 * 1024, 101}}));
  // RX_VK_TARGET_LAYERS_OVER: the 3072 x 3072 x 3 D16 shadow cascades made again 0x2600 along
  const uint64_t c = 3072ull * 3072 * 2 * 3, c0 = 0x1000093c200, c1 = c0 - 0x2600;
  mkwvk::layers_of_first = 3;
  CHECK_FALSE(dead(c0, c0 + c, {{c1, c1 + c, 101}}));
  mkwvk::layers_over = true;
  CHECK(dead(c0, c0 + c, {{c1, c1 + c, 101}}));
  CHECK(dead(c0, c0 + 8 * 4096, {{c0 - 4096, c0 + 7 * 4096, 101}}));
  CHECK_FALSE(dead(c0, c0 + 8 * 4096, {{c0 - 4096, c0 + 7 * 4096 - 1, 101}}));
  CHECK_FALSE(dead(c0, c0 + c, {{c0 - 4096, c0 + c / 3, 101}}));
  CHECK_FALSE(dead(c0, c0 + c, {{c1, c1 + c, 100}}));
  mkwvk::layers_of_first = 1;
  CHECK(dead(a, a + 8 * 4096, {{a + 7 * 4096, a + 20 * 4096, 101}}));
}

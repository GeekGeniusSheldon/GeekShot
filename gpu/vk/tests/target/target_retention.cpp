// The eviction pass's choice (vk_texture.cpp texture_frame, cut) with finalized_obsolete over laps of terrain tiles
// (260 x 260 RG8, nine levels) drawn once, finalized, never drawn over (issue 1443): those whose storage the game
// wrote over (three quarters of it or more, not a small texture's) go, within the budget and over it.
#include "check.h"
#include "settings_stand_in.h"
#include "std_all.h"
#include <tuple>
#include "gpu/vk/evict_retire.h"
#include "gpu/vk/keep_rendered.h"
#include "gpu/vk/sieve_evict.h"
#include "gpu/vk/target_overlap.h"
#include "gpu/vk/tex_btree_get_fast.h"
#include "gpu/vk/vram_compact.h"
namespace mkwvk {
struct Texture {
  uint64_t gpu = 0, guest = 0, guest_size = 0, last_frame = 0, last_written = 0, first_written = 0, first_render_frame = 0,
           last_value = 0, bytes = 0, pad = 0;
  uint32_t levels = 1, layers = 1, depth = 1, width = 0, height = 0, id = 0, release_gen = 0;
  int nvn_format = 0;
  bool gpu_written = false, released = false, retiring = false;
  std::atomic<uint8_t> sieve_visited{0};
};
using Ranges = std::vector<std::pair<uint64_t, uint64_t>>;
uint64_t frame_no = 1, total_bytes = 0, retiring_bytes = 0;
std::map<uint64_t, std::unique_ptr<Texture>> textures;
std::unordered_multimap<uint64_t, Texture*> by_gpu;
std::map<uint64_t, std::pair<uint64_t, uint64_t>> gpu_owned;
GpuOwnedBTree gpu_owned_btree;
int fast_mode = 0;   // (RX_VK_TEX_BTREE_GET_FAST: 0 the map, 1 the tree, 2 both, compared)
int tex_btree_fast_cur_mode() { return fast_mode; }
void sync_gpu_owned_mode(int) {}
std::atomic<uint64_t> chk_checks{0}, chk_hits{0}, chk_mismatches{0};
std::unordered_map<uint64_t, uint64_t> written_since_release;   // (guest -> bytes of its storage the CPU wrote)
bool flushable(const Texture&) { return true; }
void memory_written_runs(uint64_t guest, uint64_t, uint32_t, Ranges& out) {
  const auto it = written_since_release.find(guest);
  if (it != written_since_release.end() && it->second) out.push_back({0, it->second});
}
uint64_t dead_min_unused_presents() { return 1; }
bool stale_alias_on() { return true; }
bool target_layers_over_on() { return true; }
void logf(const char*, ...) {}
#include "cut/tex_finalized_obsolete.inc"
vram_compact::AgeClock ages;
std::vector<Texture*> choose(uint64_t completed, bool sweep, uint64_t budget) {
  const bool known = true;
  const uint64_t used = 1ull << 30, allowed = 8ull << 30, evict_to = 0, rule_to = 0, hold_to = 0;
#include "cut/tex_evict_choice.inc"
  std::vector<Texture*> out;
  for (const Evict& e : evict) out.push_back(e.tex);
  return out;
}
}  // namespace mkwvk
using namespace mkwvk;

constexpr int kPerLap = 60, kLapFrames = 300;
static Texture* make_tile(uint64_t gpu, uint64_t bytes, uint64_t pad) {
  static uint32_t ids;
  auto t = std::make_unique<Texture>();
  t->id = ++ids, t->gpu = t->guest = gpu, t->guest_size = t->bytes = bytes, t->pad = pad, t->width = t->height = 260;
  t->levels = 9, t->nvn_format = 0xd, t->gpu_written = true;
  t->first_render_frame = t->first_written = t->last_written = t->last_frame = frame_no;
  Texture* p = t.get();
  textures[t->id] = std::move(t);
  by_gpu.emplace(gpu, p);
  gpu_owned[gpu] = {gpu + bytes, 1}, gpu_owned_btree.insert(gpu, gpu + bytes, 1);
  total_bytes += bytes + pad;
  return p;
}
static void apply(const std::vector<Texture*>& gone) {
  for (Texture* t : gone) {
    total_bytes -= std::min(total_bytes, t->bytes + t->pad);
    auto r = by_gpu.equal_range(t->gpu);
    for (auto it = r.first; it != r.second; ++it)
      if (it->second == t) {
        by_gpu.erase(it);
        break;
      }
    written_since_release.erase(t->guest);
    textures.erase(t->id);
  }
}
// Laps of kPerLap tiles; from lap `reused_after` on the game writes `written` of each tile's storage of that many laps back
static size_t run(int laps, uint64_t budget, int reused_after, double written = 1.0, uint64_t texels = 176 * 1024,
                  uint64_t pad = 149 * 1024) {
  textures.clear(), by_gpu.clear(), gpu_owned.clear(), gpu_owned_btree = {}, written_since_release.clear();
  frame_no = 1, total_bytes = 0;
  uint64_t next = 0x10000000;
  std::vector<std::vector<uint64_t>> lap_ids;
  for (int lap = 0; lap < laps; lap++) {
    std::vector<uint64_t> mine;
    for (int i = 0; i < kPerLap; i++, next += 0x80000) mine.push_back(make_tile(next, texels, pad)->id);
    lap_ids.push_back(mine);
    for (int f = 0; f < kLapFrames; f++) {
      frame_no++;
      for (uint64_t id : mine) {
        const auto it = textures.find(id);
        if (it != textures.end() && frame_no == it->second->first_written + 3) it->second->released = true, it->second->release_gen = 1;
      }
      if (reused_after && lap >= reused_after && f == 0)
        for (uint64_t id : lap_ids[lap - reused_after]) {
          const auto it = textures.find(id);
          if (it != textures.end()) written_since_release[it->second->guest] = (uint64_t)(written * (double)it->second->guest_size);
        }
      apply(choose(frame_no, total_bytes <= budget, budget));
    }
  }
  size_t alive = 0;
  for (const auto& l : lap_ids)
    for (uint64_t id : l) alive += textures.count(id);
  return alive;
}

TEST_CASE("a finalized render target goes once the game has written over its storage") {
  const uint64_t big = 64ull << 30;
  for (int mode : {0, 1, 2}) {
    CAPTURE(mode);
    fast_mode = mode;
    CHECK(run(30, big, 2) <= 3 * (size_t)kPerLap);
    CHECK(run(30, 1ull << 20, 2) <= 3 * (size_t)kPerLap);
    CHECK(run(10, big, 2, 0.25) == 10 * kPerLap);
    CHECK(run(10, big, 2, 0.5) == 10 * kPerLap);
    CHECK(run(10, big, 2, 0.75) <= 3 * (size_t)kPerLap);
    CHECK(run(10, big, 2, 1.0, 16 * 1024, 48 * 1024) == 10 * kPerLap);   // (a small texture: never by its pages)
  }
  CHECK(chk_mismatches == 0);
}

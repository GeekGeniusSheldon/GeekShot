// gpu_owned_since (vk_texture.cpp, cut) over the check's own gpu_owned: overlapping render-target ranges count their bytes
// once, so memory with a gap the GPU never drew is not taken as the GPU's.
#include "check.h"
#include "std_all.h"
#include <initializer_list>
static std::map<uint64_t, std::pair<uint64_t, uint32_t>> gpu_owned;
#include "cut/tex_gpu_owned_since.inc"
static void set(std::initializer_list<std::pair<uint64_t, uint64_t>> r) {
    gpu_owned.clear();
    for (auto& x : r) gpu_owned[x.first] = {x.second, 5};
}
TEST_CASE("gpu_owned_since counts overlapping render-target ranges once: a gap never drawn is not the GPU's") {
    set({{0x0, 0x3000}, {0x2000, 0x4000}});   /* (overlapping, with [0x4000, 0x5000) never drawn) */
    CHECK((gpu_owned_since(0x1000, 0x4000) == 0));
    set({{0x0, 0x3000}, {0x2000, 0x6000}});   /* (overlapping, covering it) */
    CHECK((gpu_owned_since(0x1000, 0x4000) == 5));
    set({{0x1000, 0x5000}});
    CHECK((gpu_owned_since(0x1000, 0x4000) == 5));
    set({{0x1000, 0x2000}, {0x3000, 0x5000}});   /* (a gap) */
    CHECK((gpu_owned_since(0x1000, 0x4000) == 0));
    set({});
    CHECK((gpu_owned_since(0x1000, 0x4000) == 0));
}

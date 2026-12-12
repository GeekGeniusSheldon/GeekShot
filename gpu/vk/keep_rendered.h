// How long a texture the GPU drew, unused, stays before the eviction pass lets it go (vk_texture.cpp).
// gpu/vk/tests/texture/keep_rendered.cpp
#pragma once
#include <algorithm>
#include <cstdint>

namespace keep_rendered {

// Presents unused: 3600 (a minute; a course left behind goes, the game draws it again when it comes back), 600 near what
// the driver allows the process. "Near" is the budget's own line, 97% of it: AMD's driver reports the process's use of the
// device heap at most at what it allows (7244 of 7244 MB while VMA held 7861 MB of blocks), so "past what it allows" never
// held on AMD and the rendered textures stayed 3600 presents with the VRAM full and the driver paging
inline uint64_t presents(bool known, uint64_t used, uint64_t allowed) {
    if (!known) return 3600;
    const bool near_limit = used >= allowed / 100 * 97;
    return near_limit ? 600 : 3600;
}

// Whether it stays: unused for `unused` presents, `age` old (vram_compact::AgeClock: under 60 fps its time, so that `keep` is as
// many seconds as at 60 fps; counted as presents a minute was 17 at 3.5 fps, on a UHD Graphics laptop whose 1,776 MB of textures
// were 1,011 MB rendered, 47 MB of it used in the last 8 presents). And never one unused for fewer than kFloor presents, whatever
// its age: the game samples some textures the GPU drew every so many of its own frames (a 260 x 260 terrain normal map every 40),
// and one let go between two samples came back empty
inline constexpr uint64_t kFloor = 120;
inline bool keeps(uint64_t unused, uint64_t age, uint64_t keep) { return age < keep || unused < std::min(keep, kFloor); }

} // namespace keep_rendered

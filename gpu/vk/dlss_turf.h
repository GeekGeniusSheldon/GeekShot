// (longshot, #1449) The simulated turf's motion: what the draw recording (vk_draw.cpp) and the temporal chain
// (vk_temporal.cpp turf_motion) share, with no Vulkan in it, so the checks run it (gpu/vk/tests/dlss/turf.cpp).
//
// The turf (the grass around Link) is drawn by mesh programs of the game's from a pool of records, one a blade, which a
// compute program of the game's writes anew each frame: in another order than the frame before, and with the wind and
// what pushes the blade already in the record. Actor motion reads no mesh draw, and transform feedback records no mesh
// stage, so until this the turf had the camera's motion alone and smeared under a temporal upscaler and in a made frame.
// Here a blade is found again by its root, which stays, and drawn into the motion image with its corners of this frame
// and of the frame before (shaders/dlss_turf.glsl, dlss_turf_keys.comp, dlss_turf.vert).
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dlss_turf {

/// The two kinds of blade the game draws from a pool (shaders/dlss_turf_shape.glsl)
enum Type : uint32_t {
    kBlade = 0,    // (three corners: one triangle, cut to the blade's outline by the fragment stage)
    kRibbon = 1,   // (six corners, four triangles)
};
/// The vertices a blade of each kind is drawn with (triangle lists)
constexpr uint32_t kVertices[2] = {3, 12};

/// A pool as the game lays it out: a header whose word at kCountAt counts the records, then 48-byte records from
/// kRecordsAt. Of a record's 12 words this reads seven: the root (words 4-6), the length (7) and the direction (8-10)
constexpr uint32_t kCountAt = 12, kRecordsAt = 16, kRecordBytes = 48;
/// Where the game's programs that draw a pool have its address: this byte of c0 (its word 476)
constexpr uint32_t kPoolAt = 0x770;

/// The table a frame's directions are kept in, by the blade's root: slots of four words (a tag and the direction),
/// kProbes tried for a blade (shaders/dlss_turf.glsl has the same number). Its slots are a power of two, twice the
/// room of the frame's pools or more: half full at most, so that 16 tries find a free slot (a table of a million
/// slots lost 15 % of Hyrule Field's 830,000 blades). 2^18 to 2^22 slots: 4 MB to 64 MB, and there are two tables
constexpr uint32_t kProbes = 16, kSlotsLeast = 18, kSlotsMost = 22;
/// The power of two of the slots for pools with room for `blades` records in all
constexpr uint32_t slots_for(uint64_t blades) {
    uint32_t n = kSlotsLeast;
    while (n < kSlotsMost && (1ull << n) < blades * 2) n++;
    return n;
}
constexpr uint64_t table_bytes(uint32_t slots_log2) { return (16ull << slots_log2); }
/// The work buffer of a frame (shaders/dlss_turf_keys.comp): 16 words of counts, then four words of draw arguments
/// for each of the frame's pools
constexpr uint32_t kCountWords = 16, kPoolsMost = 4;
constexpr uint64_t kWorkBytes = (kCountWords + kPoolsMost * 4) * 4;

/// The game's programs whose draws are noted, by key: each kind's depth pre-pass, which draws into the scene's depth
/// target (its fragment stage cuts the blade's outline by a word of its own block, kCutWord of c5). They read the
/// camera's place from c3 and the turf block from c4 (kEyeWords, kOriginWord and the rest). Each kind's lit pass
/// (d2836c686e8b1c3c, 3b072f1a3452b908) draws the same blades on that depth and is not noted: it has the pool's
/// address at another place of c0, and nothing it could add. A program has two keys: the game's own, which draws the
/// game's pool (Grass renderer Original, which the menu's default Auto shows), and, with the Longshot renderer, the same
/// program reading the renderer's own pool, keyed again (actor_key)
struct Known {
    uint64_t key;
    Type type;
    bool cut;
};
/// The key of a program of the game's when it reads the Longshot renderer's pool: vk_shader.cpp turf_program_key's,
/// FNV-1a of "sim-turf-actor" from the game's own key
constexpr uint64_t actor_key(uint64_t own) {
    constexpr char kSalt[] = "sim-turf-actor";
    for (size_t i = 0; i + 1 < sizeof kSalt; i++) own = (own ^ (uint8_t)kSalt[i]) * 0x100000001b3ull;
    return own;
}
constexpr uint64_t kBladeKey = 0xa6a688bae3c9b80cull, kRibbonKey = 0x6afe3fda3f4b1752ull;
constexpr Known kPrograms[] = {
    {kBladeKey, kBlade, true},
    {kRibbonKey, kRibbon, true},
    {actor_key(kBladeKey), kBlade, true},
    {actor_key(kRibbonKey), kRibbon, true},
};
constexpr const Known* program(uint64_t key) {
    for (const Known& k : kPrograms)
        if (k.key == key) return &k;
    return nullptr;
}
/// Where those programs read what a blade's corners go by: the camera's place (three words of c3, not in a row), the
/// turf block's origin (three words of c4 from kOriginWord), its flag word and the bit that turns the fade off, its
/// width a unit of distance, the fade's two terms, and the fragment stage's cut
constexpr uint32_t kEyeWords[3] = {47, 51, 55};
constexpr uint32_t kOriginWord = 16, kFlagWord = 24, kUnfadedBit = 1u << 18, kWidthWord = 87, kFadeWord = 96, kCutWord = 108;

/// The reach the blades' motion is drawn within by default, in the game's units from the camera (about a metre each:
/// the turf's patches are 0.25 apart). Past it a blade is a few pixels and its own move under a pixel: at PM's place in
/// Hyrule Field (2026-12-14, 5120x2160, running in circles) made frames were as sharp with 20 as with every blade in
/// each band of the picture, near to far, and the pass drew 150,000 of 1.7 million blades: about 0.3 ms of GPU time a
/// frame in place of about 2 ms. (The turf itself reaches 100 at its highest preset and fades from 43)
constexpr float kDefaultReach = 20.0f;

/// RX_VK_DLSS_TURF: unset or 1, the blades within kDefaultReach; 0, off; a larger number, the reach from the camera in
/// the game's units past which blades keep the camera's motion; "all", every blade; "show", the blades within the reach
/// and each pixel drawn gets one fixed motion (with RX_VK_DLSS_DEBUG=motion that is a picture of what the pass draws)
struct Switch {
    bool on = true, show = false;
    float reach = kDefaultReach;   // (0: no limit)
};
constexpr Switch parse_switch(const char* text) {
    Switch s;
    if (!text || !*text) return s;
    if (text[0] == 's' && text[1] == 'h' && text[2] == 'o' && text[3] == 'w' && !text[4]) return s.show = true, s;
    if (text[0] == 'a' && text[1] == 'l' && text[2] == 'l' && !text[3]) return s.reach = 0, s;
    float v = 0, scale = 1;
    bool point = false, digits = false;
    for (const char* p = text; *p; p++) {
        if (*p == '.' && !point) {
            point = true;
            continue;
        }
        if (*p < '0' || *p > '9') return s;   // (not a number: as unset)
        digits = true;
        if (point) scale /= 10, v += (float)(*p - '0') * scale;
        else v = v * 10 + (float)(*p - '0');
    }
    if (!digits) return s;
    if (v == 0) s.on = false;
    else if (v > 1) s.reach = v;
    return s;
}

/// What a pool's blades go by in a frame: the camera's place and the turf block's origin, its width a unit of distance
/// with the fade's two terms, and its flag that turns the fade off, as the game's turf stage read them at the draw
struct Frame {
    float eye[3]{}, origin[3]{}, shape[3]{};
    uint32_t unfaded = 0;
};

/// The push constants of the three stages (shaders/dlss_turf.glsl has the same block)
struct Push {
    float eye_now[3]{};
    uint32_t records_at = 0;   // (the first record's byte in the records' binding)
    float eye_then[3]{};
    uint32_t count_at = 0;     // (the word of the header's binding that counts the pool's records)
    float origin_now[3]{};
    uint32_t capacity = 0;     // (the records the pool has room for)
    float origin_then[3]{};
    uint32_t type = 0;         // (Type)
    float shape_now[3]{};
    uint32_t flat_now = 0;
    float shape_then[3]{};
    uint32_t flat_then = 0;
    float cut = 0;             // (the pre-pass's alpha cut on the blade's outline; 0: none)
    uint32_t tolerance = 0;    // (the steps a blade may be off the scene's depth and still be drawn)
    float reach = 0;           // (Switch::reach)
    uint32_t mode = 0;         // (kShow, kPaired, the pool's number in the frame from bit 8, the table's slots from bit 16)
};
static_assert(sizeof(Push) == 112, "dlss_turf.glsl's push constants");
constexpr uint32_t kShow = 1, kPaired = 2;

/// A pool's push constants: what its blades go by now, and what the same kind of blade went by the frame before
/// (then: null when that frame's table cannot be paired with, or had no draw of the kind; this frame's then stand
/// in, the table is not read, and the pool is not drawn). number: the pool's place among the frame's, which its draw
/// arguments are kept by. slots_log2: the tables' slots (slots_for)
inline Push push(const Frame& now, const Frame* then, uint32_t number, uint32_t slots_log2, const Switch& sw) {
    const Frame& b = then ? *then : now;
    Push p;
    for (int i = 0; i < 3; i++) {
        p.eye_now[i] = now.eye[i], p.eye_then[i] = b.eye[i];
        p.origin_now[i] = now.origin[i], p.origin_then[i] = b.origin[i];
        p.shape_now[i] = now.shape[i], p.shape_then[i] = b.shape[i];
    }
    p.flat_now = now.unfaded, p.flat_then = b.unfaded;
    p.reach = sw.reach;
    p.mode = (sw.show ? kShow : 0u) | (then ? kPaired : 0u) | (number & 0xffu) << 8 | (slots_log2 & 31u) << 16;
    return p;
}

/// Which of a frame's noted draws the motion is made from: one a pool (the game draws each pool more than once a
/// frame), the first into the scene's depth target if there is one (its camera and cut are the depth's), else the
/// first; kPoolsMost pools at most, in the order they were first drawn. pools[i]: the pool of noted draw i;
/// scene[i]: whether its depth target is the scene's
inline std::vector<size_t> pick(const std::vector<uint64_t>& pools, const std::vector<bool>& scene) {
    std::vector<size_t> out;
    for (size_t i = 0; i < pools.size(); i++) {
        size_t at = out.size();
        for (size_t k = 0; k < out.size(); k++)
            if (pools[out[k]] == pools[i]) at = k;
        if (at == out.size()) {
            if (out.size() < kPoolsMost) out.push_back(i);
        } else if (scene[i] && !scene[out[at]]) {
            out[at] = i;
        }
    }
    return out;
}

/// Whether the frame before's table can be paired with: the engine has that frame (history), the table was made in it
/// (made == last), and it is a frame
constexpr bool paired(bool history, uint64_t made, uint64_t last) { return history && last != 0 && made == last; }

} // namespace dlss_turf

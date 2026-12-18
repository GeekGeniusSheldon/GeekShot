/* Shared Game's own gameplay upscaling path policy (vk_shader.cpp, vk_draw.cpp, settings/caps.cpp). */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace mkwvk::game_upscale_policy {

inline constexpr uint64_t kGameplay75Key = 0xfd029a317a9a4b94ull;
inline constexpr uint64_t kGameplay100Key = 0x9dc98871eb7fc101ull;
inline constexpr uint64_t kFixedShare67Key = 0x6676619641320ba7ull;
inline constexpr uint64_t kFixedShare58Key = 0xf10782f9e58b6a7cull;
inline constexpr uint64_t kFixedShare50Key = 0x72ba090c70fe2614ull;
inline constexpr uint64_t kFixedShare42Key = 0x19346f9c9299279eull;
inline constexpr uint64_t kFixedShare33Key = 0x0775215f8da720e6ull;

inline constexpr const char* kDefaultKeepKeys = "fd029a317a9a4b94,9dc98871eb7fc101";

/// The gameplay network the renderer runs at Render resolution twelfth `twelfth` (0 = Auto, 4..=12 = 33%..=100%): the effective one
/// (options.h effective_resolution_id), not the saved row, so Auto under host DRS is its stop and Game's own snapped steps count.
inline uint64_t gameplay_key_for_resolution(int twelfth) {
    switch (twelfth) {
    case 12:
    case 11:
    case 10: return kGameplay100Key;    // 100% (and 92%/83% snapped to 100% under Game's own)
    case 8: return kFixedShare67Key;    // 67%
    case 7: return kFixedShare58Key;    // 58%
    case 6: return kFixedShare50Key;    // 50%
    case 5: return kFixedShare42Key;    // 42%
    case 4: return kFixedShare33Key;    // 33%
    default: return kGameplay75Key;     // Auto / 75%
    }
}

inline bool key_matches_list(const char* list, const char* hex_key) {
    if (!list || !hex_key) return false;
    for (const char* q = list; *q;) {
        const char* e = q;
        while (*e && *e != ',') e++;
        const size_t n = (size_t)(e - q);
        if (n > 0 && *q != '-' && std::strncmp(hex_key, q, n) == 0) return true;
        q = *e ? e + 1 : e;
    }
    return false;
}

inline bool key_matches_uint64(const char* list, uint64_t key) {
    char hex[24];
    std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)key);
    return key_matches_list(list, hex);
}

inline bool key_kept(uint64_t key, const char* env_network_keep) {
    const char* keep = env_network_keep ? env_network_keep : kDefaultKeepKeys;
    if (std::strcmp(keep, "all") == 0) return true;
    return key_matches_uint64(keep, key);
}

inline const char* taau_keys_effective(const char* env_taau_keys, bool mma_software, bool no_f16) {
    return env_taau_keys ? env_taau_keys : (mma_software || no_f16) ? "fd029a317a9a4b94" : "-";
}

/// Gameplay upscaling path for `Game's own` at the active resolution key.
enum class Path : uint8_t {
    Native = 0,     // native cooperative-matrix / WMMA16 network
    Software = 1,   // game's network running on software matrix multiplies
    Fallback = 2,   // network left out (upscale_stub) or replaced at dispatch (taau_stand_in)
};

struct Inputs {
    bool native_mma = false;
    bool mma_software = false;
    bool networks_left_out = false;
    bool mma_wmma16 = false;
    bool wmma16_fits = true;   // (false: this program failed the fit check when it was translated, in this run or an earlier one)
    bool cached_left_out = false;
    bool no_f16 = false;
    bool shader_f16 = false;
    bool push_descriptor = true;
    const char* env_network_keep = nullptr;
    const char* env_taau_keys = nullptr;
};

/// vk_shader.cpp's gate: whether a cooperative-matrix network is left out (causing upscale_stub fallback)
inline bool network_left_out(bool kept, const Inputs& in) {
    return (!kept && (in.mma_software || (in.networks_left_out && !(in.mma_wmma16 && in.wmma16_fits)))) ||
           in.no_f16 || !in.shader_f16;
}

/// Whether vk_shader.cpp leaves the cooperative-matrix network `key` out (causing upscale_stub fallback).
inline bool shader_leaves_out(uint64_t key, const Inputs& in) {
    return !in.native_mma || in.cached_left_out || network_left_out(key_kept(key, in.env_network_keep), in);
}

/// Whether vk_draw.cpp taau_stand_in replaces `key` at dispatch time.
inline bool taau_replaces(uint64_t key, const Inputs& in) {
    return in.push_descriptor &&
           key_matches_uint64(taau_keys_effective(in.env_taau_keys, in.mma_software, in.no_f16), key);
}

/// Exact renderer path classification for gameplay network `key`.
inline Path classify(uint64_t key, const Inputs& in) {
    if (shader_leaves_out(key, in) || taau_replaces(key, in)) return Path::Fallback;
    if (in.mma_software || (in.mma_wmma16 && !in.wmma16_fits)) return Path::Software;
    return Path::Native;
}

/// Exact renderer decision for whether gameplay network `key` falls back instead of running the game's own network.
inline bool uses_fallback(uint64_t key, const Inputs& in) {
    return classify(key, in) == Path::Fallback;
}

} // namespace mkwvk::game_upscale_policy

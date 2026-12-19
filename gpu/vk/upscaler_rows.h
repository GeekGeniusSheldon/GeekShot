/* The Insert menu's scaling rows (gpu/vk/settings/), as plain functions: what the Render resolution row steps through for each
   Upscaler, and the names it shows for DLSS's (and FSR 3.1's, FSR 4's and XeSS's) modes. No Vulkan, no menu: gpu/vk/tests/upscale/upscaler_rows.cpp checks them. */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "scale_twelfth.h"
#include "upscaler_spec.h"

namespace mkwvk::upscaler_rows {

/// The Upscaler row (opts.dlss, RX_VK_DLSS): dense 8-engine runtime enum matching `game/upscalers.toml` order.
/// Native AA at 100% is `{engine, twelfth = 12}` rather than a separate upscaler enum value.
enum {
    GAME = static_cast<int>(upscaler_spec::Upscaler::Game),
    DLSS = static_cast<int>(upscaler_spec::Upscaler::Dlss),
    FSR3 = static_cast<int>(upscaler_spec::Upscaler::Fsr3),
    FSR4 = static_cast<int>(upscaler_spec::Upscaler::Fsr4),
    XESS = static_cast<int>(upscaler_spec::Upscaler::Xess),
    SGSR2 = static_cast<int>(upscaler_spec::Upscaler::Sgsr2),
    MAKO = static_cast<int>(upscaler_spec::Upscaler::Mako),
    OFF = static_cast<int>(upscaler_spec::Upscaler::Off),
    kUpscalers = static_cast<int>(upscaler_spec::kUpscalerCount),
};
/// One bit per upscaler that can run here (1 << GAME and 1 << OFF always: the menu's upscalers_available())
inline unsigned bit(int upscaler) { return 1u << upscaler; }
inline const upscaler_spec::UpscalerSpec& spec_for(int upscaler) {
    return upscaler >= 0 && upscaler < kUpscalers
               ? upscaler_spec::spec_of(static_cast<upscaler_spec::Upscaler>(upscaler))
               : upscaler_spec::kSpecs[0];
}
// NR's inputs are validated for DLSS and the shared FSR paths. XeSS is excluded until validated.
inline bool supports_nr(int upscaler) { return spec_for(upscaler).supports_neural_rendering; }
/// The engines that take the RGBA16F scene (vk_temporal.cpp temporal_scene_format):
/// temporal engines on the shared chain.
inline bool takes_rgba16f_scene(int upscaler) { return spec_for(upscaler).temporal; }

/// opts.resolution: canonical twelfth of output resolution (0 = Auto/Dynamic, 4..=12 = 33%..=100%).
inline int percent(int twelfth) { return scale_twelfth::percent_of_twelfth(twelfth); }

/// DLSS's name for a Render resolution twelfth: nullptr for Auto, or a share that is not one of its modes
inline const char* dlss_mode_name(int twelfth) {
    switch (twelfth) {
    case 8: return "Quality";
    case 7: return "Balanced";
    case 6: return "Performance";
    case 4: return "Ultra Performance";
    default: return nullptr;
    }
}

/// Intel XeSS's mode for a Render resolution twelfth: the preset whose range of render sizes holds it (gpu/vk/xess_rules.h
/// preset_for, which gpu/vk/tests/upscale/xess_rules.cpp checks this against). nullptr for Auto, or a share no stop has
inline const char* xess_mode_name(int twelfth) {
    switch (twelfth) {
    case 11: case 10: return "Ultra Quality Plus";
    case 9: case 8: return "Ultra Quality";
    case 7: case 6: return "Balanced";
    case 5: case 4: return "Ultra Performance";
    default: return nullptr;
    }
}

/// The Render resolution row's next twelfth from twelfth (dir +1 Right, -1 Left), wrapping. A value that is not one of the
/// upscaler's steps (one saved with another upscaler) moves to its neighbour by size.
inline int step(int upscaler, int twelfth, int dir) {
    return upscaler_spec::step_twelfth(spec_for(upscaler).manual_twelfths, twelfth, dir);
}

/// Auto (this PC)'s in-play tuning step from twelfth (dir +1 lighter, -1 heavier): walks auto_tune_twelfths rather than
/// the manual slider stops so Game's own still reaches 67% in two steps from 100% (skipping manual 83%) and
/// DLSS/FSR 4/XeSS still step directly into Quality/Balanced/Performance/Ultra Performance.
inline int tune_step(int upscaler, int twelfth, int dir) {
    return upscaler_spec::step_twelfth(spec_for(upscaler).auto_tune_twelfths, twelfth, dir);
}
/// The vendor's upscaler an Upscaler value runs, for what names it (the About page's trademark line: LsRendererStatus.upscaler,
/// vk_api.h's HOS_UPSCALER_*, the same numbers): NVIDIA DLSS, AMD FSR (3.1 and 4), Intel XeSS,
/// or none (the game's own network, Off, a value out of range)
enum { FAMILY_NONE = 0, FAMILY_DLSS = 1, FAMILY_FSR = 2, FAMILY_XESS = 3 };
inline int family(int upscaler) { return static_cast<int>(spec_for(upscaler).family); }

/// The active Render resolution (also used when choosing a quality preset): the nearest supported step. Changing engines
/// must not save this over the player's choice, so a scale missing on another engine comes back on return.
inline int snap_render(int upscaler, int twelfth) {
    return upscaler_spec::snap_twelfth(spec_for(upscaler).manual_twelfths, twelfth);
}

/// The twelfth of the output a share is given to the game as (every twelfth asked came out exact at the three outputs:
/// 2048x1152 at 0.58 drew 1195x672, so 0.67 draws 8/12, 2560x1440 at 3840x2160), 1 to 12
inline int twelfths(float scale) { return std::min(std::max((int)(scale * 12.0f + 0.5f), 1), 12); }
/// The size the game draws the 3D at for a share of an output of ow x oh: its twelfth, both sides rounded up (a third of
/// 4416x1864 drew 1472x622, gpu/vk/tests/dlss/dlss_checks.cpp)
inline void share_size(uint32_t ow, uint32_t oh, float scale, uint32_t& w, uint32_t& h) {
    const uint32_t k = (uint32_t)twelfths(scale);
    w = (ow * k + 11) / 12, h = (oh * k + 11) / 12;
}
/// The size the 3D is drawn at for Render resolution value v under upscaler, at an output of ow x oh: the value snapped to
/// the upscaler's steps (snap_render). False and 0x0 at Auto, whose size dynamic resolution picks as it runs.
inline bool render_size(int upscaler, int twelfth, uint32_t ow, uint32_t oh, uint32_t& w, uint32_t& h) {
    const int k = snap_render(upscaler, twelfth);
    if (!scale_twelfth::is_fixed_twelfth(k)) return w = h = 0, false;
    scale_twelfth::size_of_twelfth(ow, oh, k, w, h);
    return true;
}

/// The texture LOD bias the upscalers add to the game's world materials (the samplers it biases below 0: -0.5 everywhere, for
/// its network's 3/4 share, about log2(0.75)). share: the Render resolution's in 1/10000 of the output, 0 at Auto (the
/// game's dynamic size, 3/4 of the output in play). offset: the extra step below (-1 by default, RX_VK_DLSS_LOD_OFFSET).
///  - Snapdragon GSR 2: as FSR 3.1 (Qualcomm names no bias of its own)
///  - DLSS, FSR 3.1 and FSR 4: NVIDIA's guide (DLSS Programming Guide 3.5) and AMD's FSR 3.1 / FSR 4
///    specification both ask for the game's bias at native size + log2(render / output) - 1.0, so the temporal upscaler gets
///    the texture detail of the output's size and a little more, which it resolves over its frames. The game's materials are
///    tuned to -0.5 at 3/4, about 0 at native size, so on top of its -0.5 that is log2(share / 0.75) + offset, offset -1 by
///    default (RX_VK_DLSS_LOD_OFFSET): Quality (67 %) -1.17, Performance -1.58, Native AA / 100 % -0.58, Auto -1. Without the
///    -1 the upscaler was given the render size's own texture detail (Quality -0.17, Native AA and Auto nothing)
///  - XeSS: log2(share / 0.75) below 75 % (the mips the output's size wants), 0 at Auto and above. XeSS's guide asks for
///    log2(render / output) on top of the game's bias at native size, the same here: the game's -0.5 at 3/4
///  - the game's own, Off, MAKO Scaler and XeSS at 100%: 0
inline float upscale_lod_bias_for(int upscaler, int share, float offset) {
    const auto& sp = spec_for(upscaler);
    switch (sp.lod_bias_policy) {
    case upscaler_spec::LodBiasPolicy::TemporalOffset: {
        const float r = share > 0 ? (float)share / 10000.0f : 0.75f;
        return std::min(0.0f, std::log2(r / 0.75f) + offset);
    }
    case upscaler_spec::LodBiasPolicy::TemporalZero:
        if (share <= 0 || share >= 10000) return 0.0f;
        return std::min(0.0f, std::log2((float)share / 7500.0f));
    case upscaler_spec::LodBiasPolicy::SpatialZero:
    default:
        return 0.0f;
    }
}

/// The FSR 4 model row (opts.fsr4_model, saved as fsr4_model): 0 Auto (AMD's own pick for this GPU), 1 Lite (the faster
/// INT8 network, ffxProvider_FSR4Lite_Int8); it has nothing to choose while the Upscaler is not FSR 4
enum { FSR4_MODEL_AUTO = 0, FSR4_MODEL_LITE = 1, kFsr4Models = 2 };
inline bool fsr4_model_fixed(int upscaler) { return upscaler != FSR4; }

/// The DLSS model row (opts.dlss_model, saved as dlss_model): which of NVIDIA's networks DLSS draws with, by its
/// preset (NVSDK_NGX_DLSS_Hint_Render_Preset_*). 0 the transformer, preset K (the default here, the one tested), or on a
/// card with a small VRAM heap the CNN, preset E (cnn_for_vram); 1 the second generation transformer, preset
/// M (NVIDIA's own pick for Performance); 2 the same generation as tuned for Ultra Performance, preset L; 3 NVIDIA's
/// default, preset 0 (the runtime picks per mode, and a runtime update can change it)
enum { MODEL_K = 0, MODEL_M = 1, MODEL_L = 2, MODEL_DEFAULT = 3, MODEL_E = 4, MODEL_F = 5, kModels = 6 };
/// Preset E, NVIDIA's last CNN model (vk_dlss.cpp checks the number against the SDK's)
constexpr unsigned kPresetE = 5;
/// Below 7 GiB, the K row uses E in every mode (#1096). Extend this to heaps below 9 GiB only for the measured NGX
/// MaxQuality mode (mode 2), including when Auto uses that feature. A heap of zero means its size is unknown.
inline bool cnn_for_vram(int model, uint64_t vram, bool quality = false) {
    return model == MODEL_K && vram && vram < ((quality ? 9ull : 7ull) << 30);
}
inline unsigned model_preset(int model, uint64_t vram = 0, bool quality = false) {
    if (cnn_for_vram(model, vram, quality)) return kPresetE;
    switch (model) {
    case MODEL_M: return 13;
    case MODEL_L: return 12;
    case MODEL_DEFAULT: return 0;
    case MODEL_E: return 5;
    case MODEL_F: return 6;
    default: return 11;   // (K, also for a value past the row)
    }
}
/// The preset DLSS is asked for: RX_VK_DLSS_PRESET over the row (env: its value, or nullptr), a letter (A = 1 ... Z = 26,
/// either case) or 0 for NVIDIA's default; anything else leaves the row's (vram: as model_preset's)
inline bool preset_env(const char* env) {
    return env && ((*env >= 'A' && *env <= 'Z') || (*env >= 'a' && *env <= 'z') || (env[0] == '0' && !env[1]));
}
inline unsigned dlss_preset(int model, const char* env, uint64_t vram = 0, bool quality = false) {
    if (!preset_env(env)) return model_preset(model, vram, quality);
    if (*env == '0') return 0;
    return (unsigned)(*env >= 'a' ? *env - 'a' + 1 : *env - 'A' + 1);
}
/// A preset's letter for the log ('A' + preset - 1), or '0' for NVIDIA's default
inline char preset_letter(unsigned preset) { return preset ? (char)('A' + preset - 1) : '0'; }

/// Rows with nothing else to choose here (their value locked): the Upscaler where only the game's own runs (available:
/// one bit per upscaler that runs, the menu's upscalers_available(); the mask always has Off too, so it is never fixed
/// there), the DLSS model while DLSS is not drawing
inline bool upscaler_fixed(unsigned available) { return (available & ~bit(GAME)) == 0; }
/// The DLSS model row: nothing to choose while DLSS is not drawing (env_set: RX_VK_DLSS_PRESET names a preset, which wins over the row for this run)
inline bool model_fixed(int upscaler, bool env_set) { return upscaler != DLSS || env_set; }
/// (longshot) The DLAA before the bloom row (opts.dlss_pre_bloom): changeable only with fixed 100% DLSS (DLAA);
/// in scaled modes the scene, bloom and tone map are drawn smaller than the output DLSS draws (vk_temporal.cpp temporal_pre_bloom)
inline bool pre_bloom_fixed(int upscaler, bool fixed_native_aa) { return !(upscaler == DLSS && fixed_native_aa); }
/// The Window scaling filter does something only when the window's size is not the game's picture's (the Output resolution);
/// a size not known yet (0) counts as different
inline bool filter_needed(unsigned picture_w, unsigned picture_h, unsigned window_w, unsigned window_h) {
    return !picture_w || !window_w || picture_w != window_w || picture_h != window_h;
}

} // namespace mkwvk::upscaler_rows

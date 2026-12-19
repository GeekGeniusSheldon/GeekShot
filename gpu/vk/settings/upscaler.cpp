// What the renderer does when an upscaler setting moves, what holds one (a reason code), and why DLSS, FSR 4 and XeSS
// are not offered. The rows and their texts are the game's.
#include "settings/module.h"

#include "upscaler_rows.h"

#include "settings/upscaler.h"
#include "vk_dlss.h"       // (dlss_why, dlss_built)
#include "vk_fsr4.h"       // (fsr4_why, fsr4_built)
#include "vk_internal.h"   // (device_vram_bytes)
#include "vk_xess.h"       // (xess_why, xess_built)
#include "vk_state.h"      // (samplers_changed)
#include "vk_temporal.h"   // (temporal_reset_failure)
#include "settings/settings_apply.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace mkwvk {

namespace ur = upscaler_rows;

/// RX_VK_DLSS_PRESET overrides the DLSS model row, including its automatic preset for the heap and quality mode.
const char* dlss_preset_env() {
    static const char* const e = getenv("RX_VK_DLSS_PRESET");
    return ur::preset_env(e) ? e : nullptr;
}

/// Why a setting cannot change here now (a reason code, the game's text: api services/renderer_reasons.rs), nullptr when
/// it can: what holds it, and the capabilities' locked list
static const char* lock_dlss_model() {
    if (!ur::model_fixed(upscaler(), dlss_preset_env() != nullptr)) return nullptr;
    if (dlss_preset_env()) return "dlss_preset_env";   // (reason code)
    return "not_dlss";   // (reason code)
}
static const char* lock_fsr4_model() {
    if (!ur::fsr4_model_fixed(upscaler())) return nullptr;
    return "not_fsr4";   // (reason code)
}
static const char* lock_dlss_pre_bloom() {
    if (!ur::pre_bloom_fixed(upscaler(), effective_fixed_native_aa())) return nullptr;
    return "not_dlaa";   // (reason code)
}

// (#2434: from the game's snapshot, each held while its lock says why it cannot change. The FSR 4 network chosen again;
// for the Upscaler and the Render resolution the samplers' LOD bias made again and the temporal upscaler's failure
// forgotten)
ON_SETTINGS(upscaler, "dlss", "dlss_model", "fsr4_model", "resolution") {
    bool upscaler_or_res = false;
    if (take_setting(opts.dlss, now.dlss)) {
        upscaler_or_res = true;
        drs_reset();
        samplers_changed();
        temporal_reset_failure();
    }
    if (take_setting(opts.dlss_model, now.dlss_model, lock_dlss_model)) temporal_reset_failure();
    if (take_setting(opts.fsr4_model, now.fsr4_model, lock_fsr4_model))
        fsr4_set_model(opts.fsr4_model ? FSR4_MODEL_LITE : FSR4_MODEL_AUTO);
    if (take_setting(opts.resolution, now.resolution)) {
        upscaler_or_res = true;
        drs_reset();
        samplers_changed();
        temporal_reset_failure();
    }
    if (upscaler_or_res) {
        take_setting(opts.dlss_pre_bloom, now.dlss_pre_bloom, lock_dlss_pre_bloom);
    }
}

// (#2434: DLAA before the bloom, held while its lock says why it cannot change, and Dynamic resolution minimum floor;
// Sharpness is read from the snapshot where it is used)
ON_SETTINGS(upscaler_rows, "dlss_pre_bloom", "drs_min_scale", "drs_target_fps", "skip_upscaler_wait") {
    take_setting(opts.skip_upscaler_wait, now.skip_upscaler_wait);
    skip_tail_want.store(opts.skip_upscaler_wait, std::memory_order_relaxed);   // (the replay's and the limiter's copy)
    take_setting(opts.dlss_pre_bloom, now.dlss_pre_bloom, lock_dlss_pre_bloom);
    take_setting(opts.drs_target_fps, now.drs_target_fps);   // (drs_tick reads it; update starts its hysteresis again on a new budget, keeping the stop)
    if (take_setting(opts.drs_min_scale, now.drs_min_scale)) {
        drs_reset();
        samplers_changed();
    }
}

/// Why DLSS, FSR 4 and XeSS are not offered here, each a reason code ("" when it runs, or is not in the build, where
/// the menu says nothing of it)
void caps_upscaler(LsCapabilities* out) {
    const int why[3] = {(int)dlss_why(), (int)fsr4_why(), (int)xess_why()};
    const bool built[3] = {dlss_built(), fsr4_built(), xess_built()};
    static const char* const engine[3] = {"dlss", "fsr4", "xess"};
    for (int i = 0; i < 3; i++) {
        out->upscaler_why[i][0] = 0;
        if (built[i] && why[i]) snprintf(out->upscaler_why[i], sizeof out->upscaler_why[i], "%s:%d", engine[i], why[i]);
    }
}

// (#2434: the locks above, by their keys, for the capabilities' locked list apart from the rows)
RENDERER_LOCK(lock_dlss_model, "dlss_model")
RENDERER_LOCK(lock_fsr4_model, "fsr4_model")
RENDERER_LOCK(lock_dlss_pre_bloom, "dlss_pre_bloom")

} // namespace mkwvk

// DLSS 5: NVIDIA's neural rendering model over the upscaler's picture, before the HUD (vk_dlss.cpp dlss_nr_chain). Its
// settings are the graphics system mod's (game/mods/graphics/mod.toml, "dlss5" and "dlss5_*", on the Graphics tab under
// Sharpness, and the DLSS 5 settings page it opens: the menu mod's layout.ts), offered only where it can run (LS_CAP_DLSS5: NVIDIA's nvngx_dlssnr.dll found in one of the folders NGX
// searches, the game's ngx folder, LOCALAPPDATA's Longshot/ngx or RX_VK_DLSS_DIR; on Windows the community FP16
// conversion of that file counts too, in such a folder's fp16 folder, dlss_nr_model.h; an NVIDIA GPU and a build with
// DLSS). It runs behind a temporal Upscaler (DLSS, DLAA or FSR). On an RTX 50 with both files the DLSS 5 model setting
// chooses which one runs, after a restart (LS_CAP_DLSS5_MODEL). The defaults are the Default preset's (menu/dlss5.h);
// the preset row and the player's Custom set are the game's (game/crates/api/src/settings/dlss5.rs).
// The renderer takes the game's settings here (MENU_SETTINGS) and hands them to vk_dlss.cpp (dlss5_publish).
#include "menu_module.h"

#include "menu/dlss5.h"

#ifndef MENU_LAYOUT_ONLY
#include "dlss_nr_settings.h"
#include "menu/settings_apply.h"
#include "vk_dlss.h"   // (dlss_nr_publish)
#endif

#include <algorithm>
#include <cstdlib>

namespace mkwvk {

#ifndef MENU_LAYOUT_ONLY
namespace {
int model_at_start = 0;   // (the DLSS 5 model setting as the run started)
}

void dlss5_publish() {
    // (RX_VK_DLSS_NR_DEBUG: a view of the model's inputs or output for this run, never saved)
    static const int debug = [] {
        const char* e = getenv("RX_VK_DLSS_NR_DEBUG");
        return e && *e ? std::clamp(atoi(e), 0, 5) : 0;
    }();
    DlssNrControls c;
    c.requested = opts.dlss5 != 0;
    c.model.intensity = opts.dlss5_intensity, c.model.structure = opts.dlss5_local_structure;
    c.model.tone = opts.dlss5_local_tone, c.model.skin = opts.dlss5_skin;
    c.model.style = opts.dlss5_style, c.model.mask = opts.dlss5_auto_mask;
    c.model.preset = 2;   // (the model's fastest, as the Bloodborne port always asks for it)
    c.model.ui = 1;
    c.model.strengths = opts.dlss5_strengths == 2;   // (Applied; As in OptiScaler is the model's own, as Model defaults)
    c.detail = opts.dlss5_detail, c.color = opts.dlss5_colour, c.highlight = opts.dlss5_highlight;
    c.debug = debug;
    c.scale = opts.dlss5_resolution;
    // (the DLSS 5 model as the run started: the setting applies after a restart, menu_settings_dlss5)
    c.model_file = model_at_start;
    dlss_nr_publish(c);
}

// (the game's snapshot: each DLSS 5 setting taken, kept in its range, and the controls handed to the renderer; the model
// file only as the run started)
MENU_SETTINGS(dlss5, "dlss5", "dlss5_resolution", "dlss5_detail", "dlss5_colour", "dlss5_style", "dlss5_strengths",
              "dlss5_intensity", "dlss5_local_structure", "dlss5_local_tone", "dlss5_skin", "dlss5_auto_mask",
              "dlss5_highlight", "dlss5_model") {
    const int was_on = opts.dlss5;
    take_setting(opts.dlss5, now.dlss5, 0, 1);
    take_setting(opts.dlss5_resolution, now.dlss5_resolution, 25, 100);
    take_setting(opts.dlss5_detail, now.dlss5_detail, 0, 200);
    take_setting(opts.dlss5_colour, now.dlss5_colour, 0, 200);
    take_setting(opts.dlss5_style, now.dlss5_style, 0, 2);
    take_setting(opts.dlss5_strengths, now.dlss5_strengths, 0, 2);
    take_setting(opts.dlss5_intensity, now.dlss5_intensity, 0, 200);
    take_setting(opts.dlss5_local_structure, now.dlss5_local_structure, 0, 200);
    take_setting(opts.dlss5_local_tone, now.dlss5_local_tone, 0, 200);
    take_setting(opts.dlss5_skin, now.dlss5_skin, -100, 200);   // (below 0: Follows local structure)
    take_setting(opts.dlss5_auto_mask, now.dlss5_auto_mask, 0, 1);
    take_setting(opts.dlss5_highlight, now.dlss5_highlight, 10, 80);
    take_setting(opts.dlss5_model, now.dlss5_model, 0, 2);
    model_at_start = std::clamp(at_start.dlss5_model, 0, 2);
    if (opts.dlss5 && !was_on) dlss_nr_retry();   // (On: NGX is asked again, a failure before forgotten)
    dlss5_publish();
}
#endif

} // namespace mkwvk

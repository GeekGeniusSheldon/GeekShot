// Save my pipeline list's facts: the list written out, and what the renderer alone knows for the issue's template. The
// zip, the clipboard, the folder and the issue are the game's (longshot-game pipeline_share.rs).
#include "settings/module.h"

#include "settings/internal.h"     // (settings_mu; fill_pipeline_list)
#include "settings/output.h"     // (the template's output)
#include "settings/upscaler.h"
#include "vk_draw.h"             // (state_list_flush: the pipelines built)
#include "vk_internal.h"

#include <cstdio>
#include <string>

namespace mkwvk {

int fill_pipeline_list(LsPipelineList* out) {
    if (!out) return 0;
    *out = LsPipelineList{};
    out->size = sizeof(LsPipelineList);
    out->layout = LS_CAPS_LAYOUT;
    const std::string path = state_list_flush();
    if (path.size() >= sizeof out->path) return 0;
    snprintf(out->path, sizeof out->path, "%s", path.c_str());
    snprintf(out->version, sizeof out->version, "%s", renderer_version());   // (builder/crates/build-compile gives the version to vk_version.cpp alone)
    snprintf(out->device, sizeof out->device, "%s, driver %s", dev.props.deviceName, driver_text().c_str());
    std::lock_guard lk(settings_mu);
    out->upscaler = upscaler();
    out->resolution = opts.resolution;
    uint32_t w = 0, h = 0;
    if (render_size_of(opts.resolution, w, h)) out->render[0] = w, out->render[1] = h;
    const Out o = shown_output();
    out->output[0] = o.w, out->output[1] = o.h;
    out->framegen = opts.framegen;
    out->hdr = opts.hdr;
    return 1;
}

} // namespace mkwvk

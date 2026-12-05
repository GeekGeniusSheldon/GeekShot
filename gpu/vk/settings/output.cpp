// The picture the run draws, and the 3D's size at a share of it: what the Render resolution's sizes, FSR 4's
// preparation and the pipeline share's report go by.
#include "settings/module.h"

#include "settings/output.h"
#include "upscaler_rows.h"   // (the 3D's size at a share)

#include "vk_internal.h"   // (host: the picture's size)

namespace mkwvk {

Out shown_output() {
    if (settings_start().handheld_profile) return Out{1536, 864};
    Out o{2048, 1152};   // (a host with no picture size to give: the game's own)
    if (host && host->output_picture) host->output_picture(&o.w, &o.h);
    return o;
}
// The size the game draws the 3D at for a fixed scale of its output, a twelfth of it (upscaler_rows.h share_size)
int twelfths(float scale) { return upscaler_rows::twelfths(scale); }
void game_size(float scale, uint32_t& w, uint32_t& h) {
    const Out o = shown_output();
    upscaler_rows::share_size(o.w, o.h, scale, w, h);
}
/// The 3D's size at Render resolution value v under the Upscaler now, at the picture shown (upscaler_rows.h render_size)
bool render_size_of(int v, uint32_t& w, uint32_t& h) {
    const Out o = shown_output();
    return upscaler_rows::render_size(upscaler(), v, o.w, o.h, w, h);
}

} // namespace mkwvk

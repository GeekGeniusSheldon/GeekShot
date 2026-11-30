// The DLSS 5 module's (gpu/vk/menu/dlss5.cpp) that the rest of the renderer uses: the settings handed to the renderer, and
// the Default preset's values (the graphics system mod's defaults, game/mods/graphics/mod.toml, and vk_menu.h's).
#pragma once

namespace mkwvk {
/// The DLSS 5 settings' values to the renderer (vk_dlss.h dlss_nr_publish), with RX_VK_DLSS_NR_DEBUG's view for this run and
/// the DLSS 5 model setting as the run started (it applies after a restart)
void dlss5_publish();
/// The Default preset: the settings as tuned in the game (Kokiri Forest, an RTX 5090 at 5120x2160 with DLAA), DLSS 5 itself
/// Off
struct Dlss5Preset {
    int resolution = 65, detail = 164, colour = 126, style = 2, strengths = 2, intensity = 162, local_structure = 122,
        local_tone = 114, skin = 74, auto_mask = 1, highlight = 17;
    bool operator==(const Dlss5Preset&) const = default;
};
inline constexpr Dlss5Preset kDlss5Default{};
} // namespace mkwvk

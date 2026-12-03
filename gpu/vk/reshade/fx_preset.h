#pragma once

#include "fx_compile.h"

#include <map>
#include <string_view>

namespace ls::reshade {

struct FxTechnique {
    std::string name, shader;
    bool operator==(const FxTechnique&) const = default;
};

using FxPresetSection = std::map<std::string, std::string, std::less<>>;
struct FxPreset {
    bool linear_hdr = false;
    bool any_space = false;   // (LongshotColorSpace=Any: its shaders grade an SDR picture and a linear HDR one)
    std::vector<FxTechnique> techniques;
    FxDefinitions definitions;
    std::map<std::string, FxPresetSection, std::less<>> shader_options;
};

// Whether the preset draws the scene as it is now
inline bool supports_color_space(bool native_hdr, const FxPreset& preset) {
    return preset.any_space || native_hdr == preset.linear_hdr;
}

std::optional<FxPreset> parse_preset(std::string_view text, std::string& diagnostics);
std::optional<FxPreset> load_preset(const std::filesystem::path& root, const std::filesystem::path& name,
                                    std::string& diagnostics);
FxDefinitions preset_definitions(const FxPreset& preset, std::string_view shader);

}  // namespace ls::reshade

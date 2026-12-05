// The game supplies its active Ground and Sky palette values. The presenting thread owns the live edits.
#include "settings/fog.h"
#include "settings/settings_apply.h"
#include "vk_internal.h"
#include "settings/fog_settings.h"

namespace mkwvk {

void fog_tick(int64_t now) {
    using namespace fog_settings;
    const auto& s = settings_now();
    static const LsSettings* consumed = nullptr;
    if (consumed != &s && s.layout == LS_SETTINGS_LAYOUT) {
        consumed = &s;
        const Profiles custom{{
            {s.fog_ground_enabled, s.fog_ground_near_density, s.fog_ground_far_density, s.fog_ground_noise,
             s.fog_ground_scattering_percent, percent_loaded, s.fog_ground_absorption,
             s.fog_ground_emission_percent, s.fog_ground_scattering, s.fog_ground_emission},
            {s.fog_sky_enabled, s.fog_sky_near_density, s.fog_sky_far_density, s.fog_sky_noise,
             s.fog_sky_scattering_percent, percent_loaded, s.fog_sky_absorption, s.fog_sky_emission_percent,
             s.fog_sky_scattering, s.fog_sky_emission},
        }};
        set_options(s.fog_volumetric_off, s.fog_preset, custom);
    }
    tick(now);
}

} // namespace mkwvk

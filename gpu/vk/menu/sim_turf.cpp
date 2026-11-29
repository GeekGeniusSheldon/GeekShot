// The actor-centered simulated turf settings page.
#include "menu_module.h"
#include "menu/sim_turf.h"
#include "sim_turf_population.h"

#ifndef MENU_LAYOUT_ONLY
#include "vk_internal.h"
#endif

namespace mkwvk {
namespace {
using namespace sim_turf_population;

int turf_density = sim_turf_population::default_density;
int turf_reach = sim_turf_population::default_reach;
int turf_fade_start = sim_turf_population::default_settings.fade_start;
int turf_renderer = 0;
int turf_preset = default_preset;
std::atomic<bool> turf_actor_selected{false};

void select_turf_renderer(int renderer) {
    turf_actor_selected.store(renderer == 1, std::memory_order_relaxed);
}

void sim_turf_sync_options() {
    settings_key.store(pack_settings({turf_density, turf_reach, turf_fade_start}), std::memory_order_relaxed);
}

void apply_turf_preset(int preset) {
    const auto chosen = preset_settings(preset, {turf_density, turf_reach, turf_fade_start});
    turf_density = chosen.density;
    turf_reach = chosen.reach;
    turf_fade_start = chosen.fade_start;
    sim_turf_sync_options();
}

#ifndef MENU_LAYOUT_ONLY
bool turf_controls_shown() {
    return turf_renderer == 1 && sim_turf_pools_available();
}
#endif
}

void sim_turf_init_options() {
    select_turf_renderer(turf_renderer);
    sim_turf_sync_options();
}

bool sim_turf_actor_selected() { return turf_actor_selected.load(std::memory_order_relaxed); }

MENU_MODULE(sim_turf) {
    menu::tab("graphics")
        .row({.key = "@Simulated turf", .label = "Simulated turf",
              .help = "Choose the renderer for simulated turf around Link.",
              .kind = menu::Kind::Page, .opens = "sim_turf_settings",
              .shown = MENU_HOOK(sim_turf_pools_available)}, menu::after("grass_distance"));

    auto page = menu::page("sim_turf_settings");
    page.row({.key = "sim_turf_actor_renderer", .label = "Turf renderer",
              .help = "Game's uses the original simulated turf. Longshot adds adjustable density, reach and fade. "
                      "Changes apply live. The first switch may need to prepare shaders.",
              .kind = menu::Kind::Choice,
              .value = &turf_renderer, .choices = {"Game's", "Longshot"}, .preset_exempt = true,
              .shown = MENU_HOOK(sim_turf_pools_available), .on_change = select_turf_renderer}, menu::order(0));
    page.row({.key = "sim_turf_actor_preset", .label = "Turf preset",
              .help = "Sets Density, Reach and Fade start. Off only sets Density to zero.",
              .kind = menu::Kind::Choice,
              .value = &turf_preset, .lo = 0, .hi = preset_count - 1, .preset_exempt = true,
              .shown = MENU_HOOK(turf_controls_shown),
              .text = [](int v) -> std::string {
                  return v == custom_preset ? "Custom" : presets[v].name;
              },
              .step_fn = step_preset,
              .on_change = apply_turf_preset,
              .unsaved = true,
              .sync = [] { return matching_preset({turf_density, turf_reach, turf_fade_start}); }}, menu::order(1));
    page.row({.key = "sim_turf_actor_blades", .label = "Density",
              .help = "Maximum blades for a full-size patch. Set to 0 to disable simulated turf.",
              .kind = menu::Kind::Slider,
              .value = &turf_density, .lo = 0, .hi = sim_turf_population::max_blades_per_patch,
              .preset_exempt = true,
              .shown = MENU_HOOK(turf_controls_shown),
              .on_change = [](int) { sim_turf_sync_options(); }}, menu::order(2));
    page.row({.key = "sim_turf_actor_reach", .label = "Reach",
              .help = "Maximum distance from Link for simulated turf.",
              .kind = menu::Kind::Slider,
              .value = &turf_reach, .lo = 1, .hi = sim_turf_population::max_reach, .preset_exempt = true,
              .shown = MENU_HOOK(turf_controls_shown),
              .on_change = [](int) { sim_turf_sync_options(); }}, menu::order(3));
    page.row({.key = "sim_turf_actor_fade_start", .label = "Fade start",
              .help = "Percentage of Reach where grass starts thinning. It fades out completely at Reach.",
              .kind = menu::Kind::Slider,
              .value = &turf_fade_start, .lo = 0, .hi = sim_turf_population::max_fade_start, .preset_exempt = true,
              .shown = MENU_HOOK(turf_controls_shown),
              .text = [](int v) { return std::to_string(v) + "%"; },
              .on_change = [](int) { sim_turf_sync_options(); }}, menu::order(4));
}
} // namespace mkwvk

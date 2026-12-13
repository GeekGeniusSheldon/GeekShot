// What the game asks the renderer to do, typed (take_renderer_action: a button by its key, a mod's screen effect's
// switch, the pipeline cache saved), the effects it reports and the host's option notes.
#include "settings/internal.h"
#include "settings/settings_apply.h"

namespace mkwvk {

void renderer_option_set(int id, int value) {
    if (id == HOS_OPT_RESHADE_SPLIT) {   // (a mod's before/after line over the ReShade preset: gfx.setReShadeSplit)
        reshade::set_split(value < 0 || value > 10000 ? -1.0f : float(value) / 10000.0f);
        return;
    }
    if (id == HOS_OPT_BACKGROUND_PAUSED) {   // (longshot: the game held by Pause in background goes on, host/background_pause.c)
        fps_hold_gap();
        return;
    }
    if (id == HOS_OPT_GAME_PAUSED) {   // (longshot, issue 3851: the game's own pause up or gone, host/nn_vi.c)
        memory_game_paused(value != 0);
        return;
    }
    // (the mouse's sensitivity is the game's setting, mouse_sensitivity, which the host reads from its snapshot: nothing here)
}

namespace {
/// The buttons the game pressed, by key (LS_ACTION_PRESS), pressed at the next renderer_tick on the present's
/// thread, as the menu's own presses were
std::vector<std::string> presses_asked;
}  // namespace
void presses_tick() {
    std::vector<std::string> asked;
    asked.swap(presses_asked);
    for (const std::string& k : asked)
        if (const settings_reg::Press* p = settings_reg::find_press(k.c_str())) {
            logf("menu: the button %s pressed", k.c_str());   // (a press is rare: a test's proof that this key's acted)
            p->press();
        }
}

/// (version 74, #2434) The game's actions, typed: a button by its key, the menu's question answered, a mod's effect's
/// player switch, a mod's debug page opened in play
int take_renderer_action(const LsRendererAction* a) {
    if (!a || a->size != sizeof(LsRendererAction) || a->layout != LS_CAPS_LAYOUT) return -2;
    const char* key = a->key ? a->key : "";
    switch (a->kind) {
    case LS_ACTION_PRESS: {
        if (!*key || !settings_reg::find_press(key)) return 0;
        std::lock_guard lk(settings_mu);
        presses_asked.emplace_back(key);
        return 1;
    }
    case LS_ACTION_ANSWER: return 0;   // (#2434: the menu's questions are the game's: none waits here)
    case LS_ACTION_EFFECT: {
        if (!*key) return 0;
        const std::vector<FxSummary> all = fx_effects_of(key);
        if (a->value < 0 || a->value >= (int)all.size()) return -2;
        fx_player_set(all[(size_t)a->value].id, a->on != 0);
        return 1;
    }
    case LS_ACTION_SAVE_CACHE:
        pipeline_cache_save(true);
        return 1;
    default: return -2;
    }
}
/// (version 74) A mod's screen effects, as the renderer runs them
int fill_renderer_effects(const char* mod_id, LsEffectStatus* out, int cap) {
    if (!mod_id || !*mod_id) return 0;
    const std::vector<FxSummary> all = fx_effects_of(mod_id);
    for (int i = 0; out && i < cap && i < (int)all.size(); i++) {
        const FxSummary& f = all[(size_t)i];
        LsEffectStatus& e = out[i];
        e = LsEffectStatus{};
        e.point = (uint8_t)std::clamp(f.point, 0, 255);
        e.on = f.on ? 1 : 0;
        e.player_on = f.player_on ? 1 : 0;
        e.state = (uint8_t)std::clamp(f.state, 0, 255);
        e.gpu_us = (uint32_t)std::clamp<long long>(std::llround(f.gpu_ms * 1000.0), 0, UINT32_MAX);
        size_t n = std::min(f.why.size(), sizeof e.why - 1);   // (cut at a character's end)
        while (n > 0 && (static_cast<unsigned char>(f.why[n]) & 0xC0) == 0x80) n--;
        memcpy(e.why, f.why.data(), n);
    }
    return (int)all.size();
}

} // namespace mkwvk

// The Quality preset Auto (this PC)'s facts (auto_settings.h): the profile this PC's hardware picks, and what play measures.
// The rules that follow are the game's (longshot-game engine_rules).
#include "settings/internal.h"

namespace mkwvk {

/// (longshot) The Quality preset "Auto (this PC)", once the card is chosen (vk_main.cpp pick_device): the profile
/// auto_settings.h picks from the hardware, and the hardware's fingerprint, both facts of the capabilities
/// (fill_capabilities). What follows is the game's (longshot-game engine_rules auto_chooses): a first start (no settings
/// file) starts on it, and with Auto on it is set again when the hardware it was chosen for changes (another card, its
/// memory, the screen's size, a build with or without DLSS or FSR 4). The VRAM budgets are no preset's: one rule by the
/// card (texture_budget.h, mirror_budget.h).
/// RX_VK_AUTO_PRESET=0: a first start keeps the defaults (the capabilities' auto_preset_off).
/// RX_VK_AUTO_PRESET_VRAM_MB=<n>: the card's memory taken as n MB, to try the choice for a smaller or larger card
std::atomic<bool> auto_hw_handheld{false};

void auto_for_gpu(const VkPhysicalDeviceProperties& props, ::auto_settings::Hardware hw) {
    auto_hw_handheld.store(hw.handheld, std::memory_order_relaxed);
    if (const char* e = getenv("RX_VK_AUTO_PRESET_VRAM_MB")) hw.vram_mb = (uint32_t)atoll(e);
    auto_choice = ::auto_settings::choose(hw);
    auto_fp = ::auto_settings::fingerprint(hw, props.vendorID, props.deviceID);
    logf("vk: Auto (this PC) for this PC: %s (%s, %u MB of video memory, %s, screen %dx%d at %d Hz, %u MB of RAM, %d threads)",
         auto_choice.why, props.deviceName, (unsigned)hw.vram_mb, hw.integrated ? "integrated" : "dedicated", hw.screen_w,
         hw.screen_h, hw.refresh_hz, (unsigned)hw.ram_mb, hw.threads);   // (for a bug report: what Auto chooses here)
}

/// (longshot) The Quality preset Auto (this PC) measured in play (auto_settings.h measure): each of the replay's 120-present
/// windows (vk_replay.cpp) of play gathered, and every 8 of them what they say (frames missed with the GPU the cause, the
/// CPU holding the frame rate, room to spare, or held) reported in the status (auto_load, auto_load_serial). The game
/// decides what follows (longshot-game engine_rules auto_tune: a step lighter or heavier, at most two, no seesaw, kept in
/// its auto_steps and auto_tuned settings). Only under Auto, not with Frame generation on (the frames shown are not the
/// game's). RX_VK_AUTO_TUNE=0: nothing measured
std::atomic<uint8_t> auto_load{0};
std::atomic<uint32_t> auto_load_serial{0};
void auto_tune_measure(double gpu_ms, double draws, double fps) {
    static const bool on = env_on_or("RX_VK_AUTO_TUNE", 1);   // (the switch table's bool rule: 0, off, false, no or empty all stop it)
    static int at_resolution = -1, at_upscaler = -1;
    std::lock_guard lk(settings_mu);
    const LsSettings& s = settings_now();
    if (!on || s.quality_preset != kAutoPreset || framegen_running()) return;
    // (a Steam Deck's Render resolution is never stepped in play: said once, so a bug report says why its ladder is quiet.
    // What holds is the row Auto wrote (the menu's 100%, which at the Deck's own screen is its panel); the measurement goes
    // on below, and the effective picture can still follow an upscaler's own stops, as on any PC)
    if (auto_choice.deck != ::gpu_clock::kNotDeck) {
        static bool said = false;
        if (!said) said = true, logf("vk: Auto (this PC): on a Deck the Render resolution is not stepped in play: its row holds where Auto put it");
    }
    // (the windows gathered at another Render resolution or upscaler measure another picture: gathered again)
    if (s.resolution != at_resolution || upscaler() != at_upscaler) auto_tuning = {}, at_resolution = s.resolution, at_upscaler = upscaler();
    // (the frame time the game runs to: the cap it started with, HOS_FPS_MAX over it, or the display's refresh with V-Sync On;
    // as the FPS counter's line. Uncapped without V-Sync: the display's refresh, else 60)
    const double target = fps_target_ms();
    const int refresh = (display_refresh_mhz() + 500) / 1000;
    const float cap = target > 0 ? (float)(1000.0 / target) : refresh > 0 ? (float)refresh : 60.0f;
    // (the smallest picture the tuning can step to: two steps down, engine_rules AUTO_MAX_STEPS; its pixels' share of now's)
    int lightest = s.resolution;
    for (int i = 0; i < 2; i++)
        if (const int v = ur::tune_step(upscaler(), lightest, 1); ur::percent(v) > 0 && ur::percent(v) < ur::percent(lightest)) lightest = v;
    const float share = ur::percent(s.resolution) > 0 ? (float)ur::percent(lightest) / (float)ur::percent(s.resolution) : 1.0f;
    const ::auto_settings::Load load =
        ::auto_settings::measure(auto_tuning, (float)gpu_ms, (float)draws, (float)fps, cap, share * share);
    if (load == ::auto_settings::LOAD_NONE) return;
    static const char* const said[] = {"", "frames missed, the GPU the cause", "the CPU holds the frame rate", "room to spare",
                                       "held"};
    static int last_said = -1;   // (said once each time it changes: the measuring goes on for the run)
    // (a Deck's verdict is measured and said like anyone else's, since the number is what a Deck bug report needs; the
    // publish is what a Deck does without, because publishing is what the game's ladder steps on. auto_settings.h
    // publish_load, and the Deck's frame lever is its clock, which the game already runs adaptive (pull request #3487).
    // A player who wants the smaller picture for the frames sets the Render resolution row themselves, and this leaves it
    // where they put it)
    const bool publish = ::auto_settings::publish_load(auto_choice.deck, load);
    if (last_said != (int)load) last_said = (int)load, logf("vk: Auto (this PC), measured in play: %.0f fps of %.0f, the GPU at %.1f ms a frame of %.1f: %s%s", auto_tuning.fps_mid,
         cap, auto_tuning.gpu_mid, 1000.0 / cap, said[load], publish ? "" : "; measured, not published: a Deck's row is not stepped");
    if (!publish) return;
    // (a fact for the game's tuning, engine_rules auto_tune: it steps the Render resolution, or keeps it)
    auto_load.store((uint8_t)load, std::memory_order_relaxed);
    auto_load_serial.fetch_add(1, std::memory_order_release);
}

/// (longshot) Continuous framegen-aware host DRS (drs.h) for Render resolution = Auto (opts.resolution == 0).
/// Fed ~1 s native-present windows from vk_replay.cpp: never mutates saved opts.resolution or writes the options file.

} // namespace mkwvk

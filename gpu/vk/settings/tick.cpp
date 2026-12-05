// The renderer's own work of each present (renderer_tick: UI first) and what it records over the picture
// (record_overlays: UI's frame).
#include "settings/fog.h"
#include "settings/internal.h"

namespace mkwvk {

std::atomic<bool> drs_probe_dirty{false};

// The Fullscreen row and F11 are one setting: the row asks the window's thread (host/display.c), F11 shows in the row
void fullscreen_tick() {
    static int applied = 0, settle = 0;
    const HWND main_window = app_window();
    if (!main_window) return;
    if (opts.fullscreen != applied) {
        applied = opts.fullscreen;
        settle = 60;
        PostMessageA(main_window, WM_APP + 7, (WPARAM)applied, 0);
        return;
    }
    if (settle > 0) { settle--; return; }
    // (HOS_FULLSCREEN_FRAMED's fullscreen window keeps its caption's style: the host marks it, host/fullscreen_style.h)
#ifdef _WIN32
    const bool framed = GetPropA(main_window, HOS_FS_FRAMED_PROP) != nullptr;
#else
    const bool framed = false;   // (the switch is Windows' window code's: host/display.c)
#endif
    const int now = hos_fullscreen_shown(GetWindowLongA(main_window, GWL_STYLE), WS_CAPTION, framed);
    if (now != applied) {
        opts.fullscreen = applied = now;
        game_setting_store("fullscreen", now);   // (the window's own change, Alt+Enter: the player's, as the row's would be)
    }
}

/// A text into a fixed field of LsFrameStats, cut at a whole UTF-8 character

void renderer_tick() {
    ui_tick();   // ((longshot) UI first: its input handed over, its newest frame taken; nothing with a host that has no UI)
    std::lock_guard lk(settings_mu);   // (the game's presses, presses_asked)
    presses_tick();
    if (host && host->now_ns) fog_tick(host->now_ns());
    if (drs_probe_dirty.exchange(false, std::memory_order_acq_rel)) drs_publish_snapshot();
    fullscreen_tick();
    stats_tick();   // (#2434: the frame statistics a mod reads, longshot/stats; the FPS counter is the fps-counter mod's)
}

/// (longshot) The painter's overlays of one frame, the window's (record_overlays) and a headless shot's (record_overlays_image)
/// alike: UI's (the mods' HUDs, windows and world labels, the start-up screen, the game's settings page) over the game
void record_overlays(VkCommandBuffer cmd, uint32_t index, uint32_t w, uint32_t h, int colour_vision) {
    const bool start = startup_on.load(std::memory_order_acquire);
    const bool ui_has = ui_shown();      // ((longshot) UI's frame: something to draw, or textures to take)
    if (!start && !ui_has) {   // (nothing shows: no painter's frame, no render pass)
        ui::idle();
        return;
    }
    if (!ui::begin(w, h)) return;
    if (ui_has) ui_draw(ui::frame_list());
    ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);   // (the painter records into cmd directly: what this thread recorded through vk_work.h reaches cmd first)
    ui::record(cmd, index, w, h, colour_vision);
}

void record_overlays_image(VkCommandBuffer cmd, VkImage image, VkImageView view, uint32_t w, uint32_t h, int colour_vision) {
    ui_shot_size(w, h);
    if (!ui_shown()) return;   // ((longshot) UI's frame, laid out at this size)
    if (!ui::begin(w, h)) return;
    ui_draw(ui::frame_list());
    ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);
    ui::record_to(cmd, image, view, w, h, colour_vision);
}

} // namespace mkwvk

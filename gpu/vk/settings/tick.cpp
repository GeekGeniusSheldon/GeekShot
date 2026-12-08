// The renderer's own work of each present (renderer_tick: UI first) and what it records over the picture
// (record_overlays: UI's frame).
#include "settings/fog.h"
#include "settings/internal.h"
#include <cfloat>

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

static std::string test_text(const char* value, size_t limit) {
    std::string text;
    if (!value) return text;
    for (; *value && text.size() < limit; ++value) {
        const unsigned char c = *value;
        text += c >= 32 && c < 127 ? (char)c : ' ';
    }
    const auto end = text.find_last_not_of(' ');
    if (end == std::string::npos) return {};
    const auto first = text.find_first_not_of(' ');
    return text.substr(first, end - first + 1);
}

static const std::string& test_agent() {
    static const std::string value = test_text(getenv("RX_VK_TEST_AGENT"), 32);
    return value;
}

bool test_hud_enabled() { return !test_agent().empty(); }

const std::string& test_run_name() {
    static const std::string value = [] {
        const char* name = getenv("LONGSHOT_BUILD_NAME");
        if (name && *name) return std::string(name);
        // Older farm runners supply their description under this name.
        return test_hud_enabled() ? test_text(getenv("RX_VK_TEST_LABEL"), 80) : std::string{};
    }();
    return value;
}

static void draw_test_context(uint32_t w, uint32_t h) {
    auto* const list = ui::frame_list();
    const int size = settings_now().menu_size;
    const float scale = h / 720.0f * (size == 1 ? 0.78f : size == 3 ? 1.2f : 0.9f);
    const float safe = h * (size == 3 ? 0.05f : 0.025f);
    static const std::string title = [] {
        const auto label = test_text(test_run_name().c_str(), 80);
        return version_text(LONGSHOT_VERSION) + "  |  " + test_agent() + "  |  " +
            (label.empty() ? "Gameplay test" : label);
    }();
    static const std::string hardware = hardware_cpu_name(bug_report::cpu_name()) + "  |  " +
        hardware_gpu_name(device_name_text());
    const float pad = 6 * scale;
    const float room = w - 2 * (safe + pad);
    if (room <= 0) return;
    auto* const font = ui::fonts().strong;
    const auto text_width = [&](const std::string& text, float px) {
        return font->CalcTextSizeA(px, FLT_MAX, 0.0f, text.c_str()).x;
    };
    const auto fit = [&](const std::string& text, float px) {
        const float width = text_width(text, px);
        return width > room ? px * room / width : px;
    };
    const float title_px = fit(title, 15 * scale), hardware_px = fit(hardware, 13 * scale);
    const float title_w = text_width(title, title_px), hardware_w = text_width(hardware, hardware_px);
    const float half = pad + 0.5f * std::max(title_w, hardware_w);
    const float cx = w * 0.5f;
    list->AddRectFilled({cx - half, safe}, {cx + half, safe + 3 * pad + title_px + hardware_px},
                       paint::rgba(0, 0, 0, 205), 3 * scale);
    const auto draw_line = [&](const std::string& text, float px, float width, float middle) {
        const float top = middle - font->ascent(px) + 0.35f * px;
        list->AddText(font, px, {cx - width * 0.5f, top}, paint::rgba(240, 232, 214), text.c_str());
    };
    draw_line(title, title_px, title_w, safe + pad + title_px / 2);
    draw_line(hardware, hardware_px, hardware_w, safe + 2 * pad + title_px + hardware_px / 2);
}

/// (longshot) The painter's overlays of one frame, the window's (record_overlays) and a headless shot's (record_overlays_image)
/// alike: UI's (the mods' HUDs, windows and world labels, the start-up screen, the game's settings page) over the game
void record_overlays(VkCommandBuffer cmd, uint32_t index, uint32_t w, uint32_t h, int colour_vision) {
    const bool start = startup_on.load(std::memory_order_acquire);
    const bool ui_has = ui_shown();      // ((longshot) UI's frame: something to draw, or textures to take)
    const bool test = !start && test_hud_enabled();
    if (!start && !ui_has && !test) {   // (nothing shows: no painter's frame, no render pass)
        ui::idle();
        return;
    }
    if (!ui::begin(w, h)) return;
    if (ui_has) ui_draw(ui::frame_list());
    if (test) draw_test_context(w, h);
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

bool record_test_capture(VkCommandBuffer cmd, VkImage image, VkImageView view, uint32_t w, uint32_t h) {
    if (!test_hud_enabled() || startup_on.load(std::memory_order_acquire) || !ui::begin(w, h)) return false;
    if (ui_shown()) ui_draw_capture(ui::frame_list(), w, h);
    draw_test_context(w, h);
    ::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);
    return ui::record_capture(cmd, image, view, w, h, fx_output_ran_of("system/colour-vision") ? colour_vision_mode() : 0);
}

} // namespace mkwvk

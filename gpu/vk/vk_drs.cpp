// Dynamic resolution as the renderer runs it (drs.h): the host controller fed by the replay's windows, and the scale in
// effect, read from any thread.
#include "settings/internal.h"
#include <cstring>

namespace mkwvk {

int resolution_scale() {
    return scale_twelfth::scale_ten_thousandths(ur::snap_render(upscaler(), opts.resolution));
}
namespace {
bool drs_enabled() {
    static const bool on = [] {
        if (!env_on_or("RX_VK_DRS", 1)) return false;
        const char* s = getenv("HOS_RES_SCALE");
        return !(s && *s);
    }();
    return on;
}
bool drs_integrated_gpu() { return dev.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU; }
drs::State drs_state;
// Packed atomic snapshot of (upscaler, effective_twelfth) + valid/active bits for lock-free cross-thread reads:
// bit 31 = valid, bit 30 = host DRS active (res is a validated drs::stops_for twelfth, e.g. 5 for 42%),
// bits 8..15 = upscaler, bits 0..7 = effective twelfth (0 = Auto, else 4..=12).
constexpr uint32_t kDrsSnapValid = 1u << 31;
constexpr uint32_t kDrsSnapActive = 1u << 30;
std::atomic<uint32_t> drs_snapshot{0};
uint32_t drs_pack_snapshot(int u, int res, bool drs_active) {
    return kDrsSnapValid | (drs_active ? kDrsSnapActive : 0u) | (((uint32_t)u & 0xffu) << 8) | ((uint32_t)res & 0xffu);
}
uint32_t drs_load_snapshot() {
    const uint32_t snap = drs_snapshot.load(std::memory_order_acquire);
    if (snap & kDrsSnapValid) return snap;
    drs_publish_snapshot();
    return drs_snapshot.load(std::memory_order_acquire);
}
}   // namespace
void drs_publish_snapshot() {
    std::lock_guard lk(settings_mu);
    drs_probe_dirty.exchange(false, std::memory_order_acq_rel);
    const int u = upscaler();
    const int effective_saved = temporal_force_native_aa() ? (int)scale_twelfth::kMaxTwelfth : opts.resolution;
    // Publish stays read-only on drs_state so settings_init() (before pick_device() fills dev.props) cannot latch
    // a discrete-GPU initial stop onto an iGPU before auto_for_gpu() / drs_tick() observe real props.
    drs::State tmp = drs_state;
    const int res = drs::effective_resolution(tmp, effective_saved, u, drs_integrated_gpu(), drs_enabled());
    const bool drs_active = drs_enabled() && effective_saved == 0 && res != 0;
    drs_snapshot.store(drs_pack_snapshot(u, res, drs_active), std::memory_order_release);
}
void drs_reset() {
    std::lock_guard lk(settings_mu);
    drs_state.reset();
    drs_publish_snapshot();
}
bool drs_allowed() { return drs_enabled(); }
bool drs_active_now() { return (drs_load_snapshot() & kDrsSnapActive) != 0; }
bool render_resolution_auto() {
    std::lock_guard lk(settings_mu);
    return opts.resolution == 0;
}
bool effective_resolution_auto() { return (int)(drs_load_snapshot() & 0xffu) == 0; }
void upscale_input_largest(uint32_t ow, uint32_t oh, bool full, uint32_t& w, uint32_t& h) {
    w = ow, h = oh;
    if (full) return;
    const uint32_t snap = drs_load_snapshot();
    int scale = 0;
    if (snap & kDrsSnapActive) {
        scale = scale_twelfth::scale_ten_thousandths(drs::initial_stop((int)((snap >> 8) & 0xffu)));   // (its first stop is its top)
    } else if ((scale = effective_resolution_scale()) > 0) {
        // (host/nn_vi.c: HOS_RES_SCALE is the fixed path's scale over the row's)
        if (const char* e = getenv("HOS_RES_SCALE"); e && *e) {
            const float v = (float)atof(e);
            if (v > 0.0f && v <= 1.0f) scale = (int)(v * 10000.0f + 0.5f);
        }
    }
    if (scale <= 0) return void(w = h = 0);   // (the game's own dynamic size)
    if (scale < 10000) upscaler_rows::share_size(ow, oh, scale / 10000.0f, w, h);
}
int effective_resolution_id() {
    const uint32_t snap = drs_load_snapshot();
    const int res = (int)(snap & 0xffu);
    const int u = (int)((snap >> 8) & 0xffu);
    return (snap & kDrsSnapActive) ? res : ur::snap_render(u, res);
}
int effective_resolution_scale() {
    return scale_twelfth::scale_ten_thousandths(effective_resolution_id());
}

/// The usable GPUs counted (vk_main.cpp pick_device, gpu_device_cards filled): the row offers them, and a card the options file
/// saved (gpu_device_id=) is found where it is in this run's list, whatever its place was (gpu_choice.h). One not here (taken
/// out, an eGPU unplugged) is Auto for the run, and stays saved (save) until the row is changed. A file from before the card
/// was saved keeps its place (gpu_device=), and saves the card at its next save

void drs_tick(double gpu_ms, double draws, double native_fps) {
    if (!drs_enabled()) return;
    std::lock_guard lk(settings_mu);
    const int u = upscaler();
    drs::Sample s{};
    s.gpu_ms = (float)gpu_ms;
    s.draws = (float)draws;
    s.native_fps = (float)native_fps;
    s.cap_fps = fps_cap_now();
    s.display_hz = (display_refresh_mhz() + 500) / 1000;
    s.framegen_active = framegen_on();
    s.fifo_vsync = (dev.swapchain && (dev.swap_mode == VK_PRESENT_MODE_FIFO_KHR ||
                                      dev.swap_mode == VK_PRESENT_MODE_FIFO_RELAXED_KHR)) ||
                   (!dev.swapchain && vsync_row() == 1);
    const int fg_m = framegen_now();
    s.fg_fixed_mult = fg_m >= 2 ? fg_m : 0;
    const int effective_saved = temporal_force_native_aa() ? (int)scale_twelfth::kMaxTwelfth : opts.resolution;
    s.upscaler = u;
    s.saved_twelfth = effective_saved;
    s.min_twelfth = scale_twelfth::drs_min_twelfth_from_option(opts.drs_min_scale);
    s.target_fps = drs::target_fps_for_option(opts.drs_target_fps);
    s.integrated_gpu = drs_integrated_gpu();
    s.enabled = true;
    const drs::Result r = drs::update(drs_state, s);
    drs_publish_snapshot();
    // (once each time what it says changes: whether Dynamic resolution runs, its range and what it holds to; then
    // every 30 windows a line of what it measured, so a log says why it held)
    static char said[192];
    static int windows = 0;
    char line[192];
    if (r.action == drs::Action::Inactive) {
        std::snprintf(line, sizeof line, "off (Render resolution %d, upscaler %d%s)", effective_saved, u,
                      effective_saved != 0 ? ": a fixed size" : "");
    } else {
        int stops[drs::kMaxStops];
        const int n = drs::stops_for(u, stops, s.min_twelfth);
        std::snprintf(line, sizeof line, "on, %d%% to %d%% for %.1f fps (%s; cap %d, display %d Hz, V-Sync %s)",
                      n > 0 ? ur::percent(stops[0]) : 0, n > 0 ? ur::percent(stops[n - 1]) : 0, 1000.0f / r.budget_ms,
                      s.target_fps > 0 ? "its own target" : "Auto", s.cap_fps, s.display_hz, s.fifo_vsync ? "on" : "off");
    }
    if (std::strcmp(line, said) != 0) {
        std::memcpy(said, line, sizeof said);
        if (r.action == drs::Action::Inactive) logf("vk: drs: %s", line);
        else logf("vk: drs: %s, now %d%%", line, r.new_percent);
    }
    if (r.action != drs::Action::Inactive && ++windows % 30 == 0)
        logf("vk: drs: %d%%, gpu %.1f ms of %.1f, native %.1f fps, %.0f draws a frame", r.new_percent, gpu_ms, r.budget_ms,
             native_fps, draws);
    if (r.action == drs::Action::StepDown || r.action == drs::Action::StepUp) {
        samplers_changed();   // (keep upscaler texture LOD bias matched to the active DRS stop)
        logf("vk: drs: %d%% -> %d%% (gpu %.1f ms / budget %.1f ms, native %.1f fps)",
             r.old_percent, r.new_percent, gpu_ms, r.budget_ms, native_fps);
    }
}

} // namespace mkwvk

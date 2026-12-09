// (longshot) Continuous framegen-aware host Dynamic Resolution Scaling (DRS) for Render resolution = Auto
// (opts.resolution == 0; RX_VK_DRS=0 turns it off and restores the game's own dynamic resolution).
// Pure deterministic controller: no Vulkan, no menu, no file writes. Checked by tests/test_drs.py.
//
// Unlike auto_settings::tune() (one-shot hardware profiler for Auto (this PC)), DRS runs continuously whenever
// Render resolution is Auto (including with Frame Generation and Custom presets) without ever mutating the saved
// opts.resolution == 0 in longshot_options.ini. It measures native game FPS (never FG-multiplied display FPS) and
// total GPU time (including upscaler + FG) against the native target budget:
// - Fast step-down: 3 consecutive ~1 s play windows of GPU overload (>92% budget and native FPS <98.5% target) drop 1
//   stop. Severe overload (>=125% of budget) is sustained for 2 consecutive windows instead (a single spike still
//   holds; not with Auto Frame Generation, whose native FPS is noisier) and, judged on the lowest GPU time of its
//   streak, drops straight to the highest stop whose projected GPU time fits inside the budget, rather than one stop
//   per three windows (100% -> 58% took ~16-19 s at 9 FPS).
// - CPU-bound guard: never steps down when GPU time is <75% of budget, even if native FPS is below target.
// - Slow conservative step-up (zero seesaw): only after post-step-down cooldown elapses AND 10 consecutive ~1 s
//   play windows of clear GPU headroom (<68% budget and projected next-stop GPU time <85% budget). Not gated on
//   native FPS so CPU-bound runs that stepped down earlier recover resolution cleanly when the GPU has ample headroom.
//   Step-down right after a recent step-up doubles the cooldown (up to kMaxCooldownWindows), and the stop it bounced
//   back to needs kBounceHeadroomStep more headroom to climb again (so a borderline pair like 75% <-> 83% settles).
//   That hysteresis belongs to one frame budget (a change of cap or V-Sync starts it again) and both its cooldown
//   backoff and per-stop headroom margin fade after kMaxCooldownWindows * 2 calm windows.
#pragma once

#include <algorithm>
#include <cmath>
#include "upscaler_rows.h"

namespace mkwvk::drs {

constexpr float kMinDraws = 150.0f;
constexpr float kCpuBoundGpuShare = 0.75f;
constexpr float kStepDownGpuShare = 0.92f;
constexpr float kSevereOverloadGpuShare = 1.25f;
constexpr float kProjectedFitShare = 0.96f;
constexpr float kStepDownFpsShare = 0.985f;   // (0.90 left a game at 55-59 fps of 60 where it was; 59 of 60 drops, 59.5 holds)
constexpr float kStepUpGpuShare = 0.68f;
constexpr float kProjectedStepUpCap = 0.85f;
constexpr float kBounceHeadroomStep = 0.06f;
constexpr float kBudgetChangeMs = 0.05f;
constexpr int kStepDownWindows = 3;
constexpr int kSevereStepDownWindows = 2;
constexpr int kStepUpWindows = 10;
constexpr int kStepDownCooldownWindows = 10;
constexpr int kMaxCooldownWindows = 40;
constexpr int kBounceDecayWindows = kMaxCooldownWindows * 2;
constexpr int kMinPercent = 50;
constexpr int kMaxPercent = 100;
constexpr int kMaxStops = upscaler_rows::kValues;

/// Project GPU frame time from `cur_pct` to `next_pct` assuming 35% fixed + 65% pixel-rate-scaled GPU cost.
inline float project_gpu_ms(float gpu_ms, int cur_pct, int next_pct) {
    if (cur_pct <= 0) return gpu_ms;
    const float scale = (float)next_pct / (float)cur_pct;
    return gpu_ms * (0.35f + 0.65f * scale * scale);
}

/// Map the `drs_min_scale` option (0 = 33%, 1 = 42%, 2 = 50% default, 3 = 58%, 4 = 67%, 5 = 75%) to a floor percentage.
inline int min_percent_for_option(int option) {
    switch (option) {
    case 0: return 33;
    case 1: return 42;
    case 2: return 50;
    case 3: return 58;
    case 4: return 67;
    case 5: return 75;
    default: return kMinPercent;
    }
}

/// Map the `drs_target` option to a native frame rate: 0 = Auto (the FPS cap, no higher than the display's refresh with
/// V-Sync; the refresh when uncapped), else a fixed rate.
inline int target_fps_for_option(int option) {
    static const int rates[] = {0, 30, 40, 45, 48, 50, 60, 72, 80, 90, 100, 120, 144, 165, 180, 240};   // (the Game frame rate cap's rates)
    return option > 0 && option < (int)(sizeof rates / sizeof rates[0]) ? rates[option] : 0;
}

enum class Action : int { Inactive = 0, Hold = 1, StepDown = 2, StepUp = 3 };

struct Sample {
    float gpu_ms = 0.0f;
    float draws = 0.0f;
    float native_fps = 0.0f;
    int cap_fps = 60;
    int display_hz = 60;
    bool framegen_active = false;
    bool fifo_vsync = false;
    int fg_fixed_mult = 0;      // 0 for Off/Auto; >=2 for fixed FG multiplier (e.g. 2x..8x)
    int upscaler = upscaler_rows::GAME;
    int saved_resolution = 0;   // opts.resolution (DRS runs ONLY when == 0)
    int min_percent = kMinPercent;   // floor percentage from opts.drs_min_scale (33..75)
    int target_fps = 0;         // opts.drs_target as a rate: 0 = Auto (the cap / the display's refresh)
    bool integrated_gpu = false;
    bool enabled = true;        // RX_VK_DRS != 0
};

struct Result {
    Action action = Action::Inactive;
    int old_id = 0;
    int new_id = 0;
    int old_percent = 0;
    int new_percent = 0;
    float budget_ms = 0.0f;
};

struct State {
    int resolution_id = 0;       // runtime DRS stop id (0 = inactive/uninitialized)
    int upscaler = -1;           // upscaler this state is synced to
    int over_windows = 0;        // consecutive GPU-overloaded play windows
    int under_windows = 0;       // consecutive clear-headroom play windows
    int cooldown_windows = 0;    // remaining play windows after step-down before step-up may accumulate
    int last_step_up_age = -1;   // play windows since last step-up (-1 = none)
    int bounce_level = 0;        // doubles cooldown if a step-up quickly bounces back down
    int bounce_stop_id = 0;      // the stop that bounce landed on: it alone needs the extra step-up headroom
    int calm_windows = 0;        // post-cooldown windows without overload, fading bounce_level
    int severe_windows = 0;      // consecutive windows of severe overload
    float sustained_gpu_ms = 0.0f;   // lowest GPU time across the current overload streak
    float last_budget_ms = 0.0f; // the frame budget the hysteresis above was earned under

    /// Everything earned about stepping, but not which stop is in use (a new frame budget starts it again)
    void reset_hysteresis() {
        over_windows = 0;
        under_windows = 0;
        cooldown_windows = 0;
        last_step_up_age = -1;
        bounce_level = 0;
        bounce_stop_id = 0;
        calm_windows = 0;
        severe_windows = 0;
        sustained_gpu_ms = 0.0f;
    }

    void reset() {
        resolution_id = 0;
        upscaler = -1;
        reset_hysteresis();
        last_budget_ms = 0.0f;
    }
};

/// Ordered ascending render-resolution stop IDs for `upscaler` clamped to [`min_percent`, 100%].
/// Returns 0 for full-scale Native AA modes (DLAA, FSR 4 Native AA, XeSS Native AA) where DRS does not apply.
/// Includes the 42% (5/12, stop ID 7) intermediate stop when `min_percent <= 42` for upscalers that accept arbitrary
/// render scales (FSR 3.1, FSR 4, XeSS, Off); NVIDIA DLSS skips 42% (no NGX mode accepts 5/12) and Game's own stops
/// at 50% or above. Every upscaler takes the slider's stops (92% to 33%), not only its fixed row's steps, so each floor
/// the minimum row offers (58%, 67%, 75% too) is a stop; 100% for those with no Native AA of their own.
inline int stops_for(int upscaler, int out[kMaxStops], int min_percent = kMinPercent) {
    namespace ur = upscaler_rows;
    if (ur::full_scale(upscaler)) return 0;
    // (the game's own size goes no lower than its row's 50%)
    const int floor_pct = std::clamp(min_percent, upscaler == ur::GAME ? 50 : 33, kMaxPercent);
    const int* raw = nullptr;
    int raw_n = 0;
    // (Auto takes any share: every slider stop, not only the fixed row's steps, so a floor of 58% is a stop on every
    // upscaler; the game's own size and Off scale any twelfth the same way)
    raw = ur::kSlider;
    raw_n = ur::kSliderN;
    int n = 0;
    const auto push_stop = [&](int id) {
        if (n >= kMaxStops) return;
        const int pct = ur::percent(id);
        if (pct < floor_pct || pct > kMaxPercent) return;
        for (int j = 0; j < n; j++)
            if (out[j] == id) return;
        out[n++] = id;
    };
    for (int i = 0; i < raw_n; i++) push_stop(raw[i]);
    if (ur::native_of(ur::engine(upscaler)) < 0) push_stop(1);   // 100% (DLSS, FSR 4, XeSS: that is their Native AA)
    if (floor_pct <= 42 &&
        (upscaler == ur::FSR3 || upscaler == ur::SGSR2 || upscaler == ur::FSR4 || upscaler == ur::XESS || upscaler == ur::OFF || upscaler == ur::MAKO)) {
        push_stop(7);   // 42% (5/12)
    }
    // Sort ascending by percent (lowest scale at index 0, highest at index n - 1).
    for (int i = 1; i < n; i++) {
        const int cur = out[i];
        int j = i;
        while (j > 0 && ur::percent(out[j - 1]) > ur::percent(cur)) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = cur;
    }
    return n;
}

/// Starting DRS stop for `upscaler`: highest applicable stop on all GPUs (100% for Game's own / FSR 3.1 / Off,
/// 92% for DLSS / FSR 4 / XeSS; 0 for Native AA). Reduced only after sustained measured GPU overload.
inline int initial_stop(int upscaler, bool = false) {
    int stops[kMaxStops];
    const int n = stops_for(upscaler, stops);
    return n > 0 ? stops[n - 1] : 0;
}

/// Native target frame rate (never FG-multiplied): a fixed Target (`fixed_fps` > 0), no higher than a positive cap; else Auto: positive caps
/// (including > 60 such as 90, 120, 144); when uncapped (0), the display's refresh (60 when unknown). Under FIFO V-Sync (`fifo_vsync == true`), clamps to `display_hz`
/// (or `display_hz / fg_fixed_mult` with a fixed frame-generation multiplier, e.g. 30 FPS on 60 Hz @ 2x)
/// so the native budget follows the physical FIFO ceiling without clamping V-Sync-off / Mailbox runs.
inline float target_fps(int cap_fps, int display_hz, bool framegen_active,
                        bool fifo_vsync = false, int fg_fixed_mult = 0, int fixed_fps = 0) {
    float t = cap_fps > 0 ? (float)cap_fps : display_hz > 0 ? (float)display_hz : 60.0f;
    if (fixed_fps > 0) t = cap_fps > 0 ? std::min((float)fixed_fps, (float)cap_fps) : (float)fixed_fps;   // (a cap it can't pass)
    if (fifo_vsync && display_hz > 0) {
        float hz_cap = (float)display_hz;
        if (framegen_active && fg_fixed_mult >= 2)
            hz_cap = std::max(15.0f, hz_cap / (float)fg_fixed_mult);
        if (hz_cap < t) t = hz_cap;
    }
    return t;
}

inline float target_budget_ms(int cap_fps, int display_hz, bool framegen_active,
                              bool fifo_vsync = false, int fg_fixed_mult = 0) {
    return 1000.0f / target_fps(cap_fps, display_hz, framegen_active, fifo_vsync, fg_fixed_mult);
}

/// Resolve the runtime render-resolution ID without mutating `saved_resolution`.
/// Resets `st` cleanly whenever DRS is disabled, `saved_resolution != 0`, or the upscaler is full-scale Native AA.
inline int effective_resolution(State& st, int saved_resolution, int upscaler, bool integrated_gpu, bool enabled) {
    if (!enabled || saved_resolution != 0 || upscaler_rows::full_scale(upscaler)) {
        st.reset();
        return saved_resolution;
    }
    if (st.upscaler != upscaler || st.resolution_id == 0) {
        st.reset();
        st.upscaler = upscaler;
        st.resolution_id = initial_stop(upscaler, integrated_gpu);
    }
    return st.resolution_id;
}

/// Feed one ~1 s native-present measurement window and return whether DRS held, stepped down, or stepped up.
inline Result update(State& st, const Sample& s) {
    namespace ur = upscaler_rows;
    if (!s.enabled || s.saved_resolution != 0 || ur::full_scale(s.upscaler)) {
        st.reset();
        return {Action::Inactive, s.saved_resolution, s.saved_resolution,
                ur::percent(s.saved_resolution), ur::percent(s.saved_resolution), 0.0f};
    }

    int stops[kMaxStops];
    const int count = stops_for(s.upscaler, stops, s.min_percent);
    if (count <= 0) {
        st.reset();
        return {Action::Inactive, 0, 0, 0, 0, 0.0f};
    }

    if (st.upscaler != s.upscaler || st.resolution_id == 0) {
        st.reset();
        st.upscaler = s.upscaler;
        st.resolution_id = initial_stop(s.upscaler, s.integrated_gpu);
    }

    int idx = -1;
    for (int i = 0; i < count; i++)
        if (stops[i] == st.resolution_id) idx = i;
    if (idx < 0) {
        const int cur_p = ur::percent(st.resolution_id);
        int best = 0, best_d = 1000;
        for (int i = 0; i < count; i++) {
            const int p = ur::percent(stops[i]);
            const int d = p > cur_p ? p - cur_p : cur_p - p;
            if (d < best_d) best = i, best_d = d;
        }
        idx = best;
        st.resolution_id = stops[idx];
    }

    const float target = target_fps(s.cap_fps, s.display_hz, s.framegen_active, s.fifo_vsync, s.fg_fixed_mult, s.target_fps);
    const float budget = 1000.0f / target;
    const int cur_id = stops[idx];
    const int cur_pct = ur::percent(cur_id);

    // The cooldown, bounce backoff and streaks were earned under one frame budget: a new cap or V-Sync mode starts again.
    if (st.last_budget_ms > 0.0f && std::fabs(budget - st.last_budget_ms) > kBudgetChangeMs) st.reset_hysteresis();
    st.last_budget_ms = budget;

    // Pause during menus, loading screens, or invalid timing windows (never consume cooldown or step).
    if (s.draws < kMinDraws || !(s.gpu_ms > 0.0f) || !(s.native_fps > 0.0f) || !std::isfinite(s.gpu_ms) ||
        !std::isfinite(s.native_fps)) {
        st.over_windows = 0;
        st.under_windows = 0;
        st.severe_windows = 0;
        st.sustained_gpu_ms = 0.0f;
        return {Action::Hold, cur_id, cur_id, cur_pct, cur_pct, budget};
    }

    if (st.last_step_up_age >= 0 && ++st.last_step_up_age > kStepUpWindows + kStepDownWindows + 2) {
        st.bounce_level = 0;
        st.bounce_stop_id = 0;
        st.last_step_up_age = -1;
    }
    const bool cooling = st.cooldown_windows > 0;
    if (cooling) st.cooldown_windows--;

    // CPU-bound guard: if GPU time is below 75% of native budget, never lower resolution even if FPS is below target.
    const bool gpu_low = s.gpu_ms < kCpuBoundGpuShare * budget;
    const bool overloaded = !gpu_low && s.gpu_ms > kStepDownGpuShare * budget && s.native_fps < kStepDownFpsShare * target;

    if (overloaded) {
        st.under_windows = 0;
        st.calm_windows = 0;
        if (idx > 0) {
            // (a severe window counts only with others: the streak's lowest GPU time, not a spike, sizes the jump. Auto
            // Frame Generation's native FPS is the display's own average, too noisy to act on in two windows)
            const bool severe = s.gpu_ms >= kSevereOverloadGpuShare * budget;
            st.severe_windows = severe ? st.severe_windows + 1 : 0;
            st.sustained_gpu_ms = st.over_windows == 0 ? s.gpu_ms : std::min(st.sustained_gpu_ms, s.gpu_ms);
            const bool fast = !(s.framegen_active && s.fg_fixed_mult == 0) && st.severe_windows >= kSevereStepDownWindows;
            if (++st.over_windows >= kStepDownWindows || fast) {
                int next_idx = idx - 1;
                if (st.sustained_gpu_ms >= kSevereOverloadGpuShare * budget) {
                    next_idx = 0;   // (nothing fits: the floor)
                    for (int j = idx - 1; j >= 0; j--) {
                        if (project_gpu_ms(st.sustained_gpu_ms, cur_pct, ur::percent(stops[j])) <= kProjectedFitShare * budget) {
                            next_idx = j;
                            break;
                        }
                    }
                }
                const int next_id = stops[next_idx];
                const int next_pct = ur::percent(next_id);
                if (st.last_step_up_age >= 0 && st.last_step_up_age <= kStepUpWindows + kStepDownWindows + 2) {
                    st.bounce_level = std::min(st.bounce_level + 1, 2);
                    st.bounce_stop_id = next_id;
                } else if (next_id != st.bounce_stop_id) {
                    st.bounce_level = 0;   // (a further step down for its own sake: not a bounce)
                    st.bounce_stop_id = 0;
                }
                st.resolution_id = next_id;
                st.over_windows = 0;
                st.under_windows = 0;
                st.severe_windows = 0;
                st.sustained_gpu_ms = 0.0f;
                st.cooldown_windows = std::min(kMaxCooldownWindows, kStepDownCooldownWindows << st.bounce_level);
                st.last_step_up_age = -1;
                return {Action::StepDown, cur_id, next_id, cur_pct, next_pct, budget};
            }
        } else {
            st.over_windows = 0;
            st.severe_windows = 0;
            st.sustained_gpu_ms = 0.0f;
        }
        return {Action::Hold, cur_id, cur_id, cur_pct, cur_pct, budget};
    }

    st.over_windows = 0;
    st.severe_windows = 0;
    st.sustained_gpu_ms = 0.0f;
    // (the bounce backoff and its per-stop headroom margin fade after a long calm stretch, so an old bounce never outlasts the scene that caused it)
    if (!cooling && st.bounce_level > 0 && ++st.calm_windows >= kBounceDecayWindows) {
        st.bounce_level--;
        st.calm_windows = 0;
        if (st.bounce_level == 0) st.bounce_stop_id = 0;
    }

    // Conservative step-up: only after cooldown has elapsed, with clear GPU headroom and projected next-stop GPU time
    // safely inside budget (preventing seesaw on coarse steps like 75% -> 100%). Not gated on native FPS so CPU-bound
    // runs that stepped down earlier recover resolution cleanly when GPU headroom permits. The stop a bounce landed on
    // needs a little more headroom, so a borderline pair (e.g. 75% <-> 83%) settles instead of retrying indefinitely.
    if (idx + 1 < count && !cooling) {
        const int next_id = stops[idx + 1];
        const int next_pct = ur::percent(next_id);
        const float projected_gpu = project_gpu_ms(s.gpu_ms, cur_pct, next_pct);
        const float bounce_margin = cur_id == st.bounce_stop_id ? kBounceHeadroomStep : 0.0f;
        const bool clear_headroom = s.gpu_ms < (kStepUpGpuShare - bounce_margin) * budget &&
                                    projected_gpu < (kProjectedStepUpCap - bounce_margin) * budget;
        if (clear_headroom) {
            if (++st.under_windows >= kStepUpWindows) {
                st.resolution_id = next_id;
                st.under_windows = 0;
                st.over_windows = 0;
                st.last_step_up_age = 0;
                return {Action::StepUp, cur_id, next_id, cur_pct, next_pct, budget};
            }
            return {Action::Hold, cur_id, cur_id, cur_pct, cur_pct, budget};
        }
        st.under_windows = 0;
    } else {
        st.under_windows = 0;
    }

    return {Action::Hold, cur_id, cur_id, cur_pct, cur_pct, budget};
}

} // namespace mkwvk::drs

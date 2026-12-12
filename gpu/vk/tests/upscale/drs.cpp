// The host's Dynamic Resolution Scaling (gpu/vk/drs.h), aware of frame generation: a fast step down under sustained GPU
// overload, a slow step up with hysteresis and cooldown (no seesaw), the CPU-bound guard, the menu and load pause, the
// budget at each cap and refresh with frame generation on, the bounds per upscaler, RX_VK_DRS=0; and its wiring.
#include "check.h"
#include "source_text.h"
#include "menu_sources.h"
#include "std_all.h"
#include "gpu/vk/drs.h"

namespace ur = mkwvk::upscaler_rows;
namespace drs = mkwvk::drs;

static int checks = 0, failures = 0;
#define EXPECT(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        std::fprintf(stderr, "FAIL drs line %d: %s\n", __LINE__, #cond); \
    } \
} while (0)

static bool approx(float a, float b, float eps = 0.05f) { return std::fabs(a - b) <= eps; }

static drs::Sample make_sample(float gpu_ms, float draws, float native_fps, int upscaler = ur::FSR3,
                               int cap_fps = 60, int display_hz = 120, bool fg = false,
                               bool integrated = true, int saved_res = 0, bool enabled = true,
                               int min_percent = drs::kMinPercent) {
    drs::Sample s{};
    s.gpu_ms = gpu_ms;
    s.draws = draws;
    s.native_fps = native_fps;
    s.cap_fps = cap_fps;
    s.display_hz = display_hz;
    s.framegen_active = fg;
    s.upscaler = upscaler;
    s.saved_resolution = saved_res;
    s.min_percent = min_percent;
    s.integrated_gpu = integrated;
    s.enabled = enabled;
    return s;
}

static void test_stop_tables_and_bounds() {
    int stops[drs::kMaxStops];

    // Game's own: the slider's stops, 50% to 100% (7 stops, ascending, floor 50%, ceiling 100%): Auto takes any share
    const int gn = drs::stops_for(ur::GAME, stops);
    EXPECT(gn == 7);
    EXPECT(ur::percent(stops[0]) == 50 && ur::percent(stops[1]) == 58 && ur::percent(stops[6]) == 100);

    // FSR 3.1: 50%, 58%, 67%, 75%, 83%, 92%, 100% (7 stops; never 33%)
    const int fn = drs::stops_for(ur::FSR3, stops);
    EXPECT(fn == 7);
    const int expect_fsr3[] = {50, 58, 67, 75, 83, 92, 100};
    for (int i = 0; i < 7; i++) EXPECT(ur::percent(stops[i]) == expect_fsr3[i]);

    // Off: 50% to 100% as FSR 3.1 (7 stops; never 33%)
    const int on = drs::stops_for(ur::OFF, stops);
    EXPECT(on == 7);
    EXPECT(ur::percent(stops[0]) == 50 && ur::percent(stops[6]) == 100);

    // DLSS / FSR 4 / XeSS: 50%..92% (6 stops; 100% is separate Native AA mode; never 33%)
    for (int u : {(int)ur::DLSS, (int)ur::FSR4, (int)ur::XESS}) {
        const int n = drs::stops_for(u, stops);
        EXPECT(n == 6);
        EXPECT(ur::percent(stops[0]) == 50 && ur::percent(stops[n - 1]) == 92);
    }

    // Native AA modes: 0 stops (DRS inactive)
    for (int u : {(int)ur::DLAA, (int)ur::FSR4_AA, (int)ur::XESS_AA}) {
        EXPECT(drs::stops_for(u, stops) == 0);
        EXPECT(drs::initial_stop(u, true) == 0);
        EXPECT(drs::initial_stop(u, false) == 0);
    }

    // Initial stop: highest applicable stop on both integrated and discrete GPUs
    EXPECT(ur::percent(drs::initial_stop(ur::FSR3, true)) == 100);
    EXPECT(ur::percent(drs::initial_stop(ur::FSR3, false)) == 100);
    EXPECT(ur::percent(drs::initial_stop(ur::GAME, true)) == 100);
    EXPECT(ur::percent(drs::initial_stop(ur::GAME, false)) == 100);
    EXPECT(ur::percent(drs::initial_stop(ur::DLSS, true)) == 92);
    EXPECT(ur::percent(drs::initial_stop(ur::DLSS, false)) == 92);
    EXPECT(ur::percent(drs::initial_stop(ur::FSR4, true)) == 92);
    EXPECT(ur::percent(drs::initial_stop(ur::XESS, true)) == 92);
}

static void test_target_budgets_and_framegen() {
    EXPECT(approx(drs::target_fps(30, 120, false), 30.0f));
    EXPECT(approx(drs::target_budget_ms(30, 120, false), 33.333f));
    EXPECT(approx(drs::target_fps(30, 120, true), 30.0f));
    EXPECT(approx(drs::target_fps(40, 120, false), 40.0f));
    EXPECT(approx(drs::target_budget_ms(40, 120, false), 25.0f));
    EXPECT(approx(drs::target_fps(60, 120, false), 60.0f));
    EXPECT(approx(drs::target_budget_ms(60, 120, false), 16.667f));
    EXPECT(approx(drs::target_fps(60, 120, true), 60.0f));
    // Uncapped (0) targets the display's refresh (60 when unknown); positive caps > 60 (90, 120, 144) are honored directly
    EXPECT(approx(drs::target_fps(0, 120, false), 120.0f));
    EXPECT(approx(drs::target_fps(0, 120, true), 120.0f));
    EXPECT(approx(drs::target_fps(0, 0, false), 60.0f));
    // A fixed Target wins over the cap, and FIFO V-Sync still clamps it to the display
    EXPECT(approx(drs::target_fps(60, 144, false, false, 0, 90), 60.0f));   // (a Target above the cap: the cap, it can't pass it)
    EXPECT(approx(drs::target_fps(60, 144, false, false, 0, 45), 45.0f));
    EXPECT(approx(drs::target_fps(0, 144, false, false, 0, 90), 90.0f));
    EXPECT(approx(drs::target_fps(0, 144, false, false, 0, 45), 45.0f));
    EXPECT(approx(drs::target_fps(0, 60, false, true, 0, 90), 60.0f));
    // (the setting is the rate itself: Auto 0, a preset's or the player's own, 20 to 240)
    EXPECT(drs::target_fps_for_option(0) == 0 && drs::target_fps_for_option(-5) == 0 && drs::target_fps_for_option(60) == 60 &&
           drs::target_fps_for_option(97) == 97 && drs::target_fps_for_option(240) == 240 &&
           drs::target_fps_for_option(10) == 20 && drs::target_fps_for_option(999) == 240);
    EXPECT(approx(drs::target_fps(90, 120, false), 90.0f));
    EXPECT(approx(drs::target_fps(120, 120, false), 120.0f));
    EXPECT(approx(drs::target_budget_ms(120, 120, false), 1000.0f / 120.0f));
    EXPECT(approx(drs::target_fps(144, 144, true), 144.0f));
    EXPECT(approx(drs::target_fps(60, 0, true), 60.0f));
    // V-Sync off / Mailbox (fifo_vsync == false) must NOT clamp target to display_hz
    EXPECT(approx(drs::target_fps(0, 48, true, false), 48.0f));
    EXPECT(approx(drs::target_fps(90, 60, false, false), 90.0f));
    EXPECT(approx(drs::target_fps(120, 60, true, false, 2), 120.0f));
    EXPECT(approx(drs::target_fps(60, 60, true, false, 2), 60.0f));
    // FIFO V-Sync (fifo_vsync == true) clamps normal and fixed-FG targets to display_hz / fg_fixed_mult
    EXPECT(approx(drs::target_fps(0, 48, true, true), 48.0f));
    EXPECT(approx(drs::target_budget_ms(0, 48, true, true), 1000.0f / 48.0f));
    EXPECT(approx(drs::target_fps(90, 60, false, true), 60.0f));
    EXPECT(approx(drs::target_fps(120, 60, false, true), 60.0f));
    EXPECT(approx(drs::target_fps(60, 60, true, true, 2), 30.0f));
    EXPECT(approx(drs::target_budget_ms(60, 60, true, true, 2), 33.333f));
    EXPECT(approx(drs::target_fps(120, 120, true, true, 2), 60.0f));
    EXPECT(approx(drs::target_fps(60, 120, true, true, 2), 60.0f));
    EXPECT(approx(drs::target_fps(60, 60, true, true, 0), 60.0f));

    // Active while Frame Generation is enabled (native FPS fed, not multiplied display FPS)
    drs::State st{};
    drs::Result r{};
    // 30 FPS cap + FG active on 120 Hz: budget = 33.33 ms, gpu = 32.0 ms (>92%), native = 25 fps (<98.5% of 30)
    for (int i = 0; i < drs::kStepDownWindows - 1; i++) {
        r = drs::update(st, make_sample(32.0f, 900.0f, 25.0f, ur::FSR3, 30, 120, true, true));
        EXPECT(r.action == drs::Action::Hold);
    }
    r = drs::update(st, make_sample(32.0f, 900.0f, 25.0f, ur::FSR3, 30, 120, true, true));
    EXPECT(r.action == drs::Action::StepDown && r.old_percent == 100 && r.new_percent == 92);
    EXPECT(approx(r.budget_ms, 33.333f));

    // 120 FPS cap (8.333 ms native budget): discrete GPU steps down at 8.0 ms / 95 fps and recovers at 5.0 ms
    drs::State hi{};
    for (int i = 0; i < drs::kStepDownWindows - 1; i++) {
        r = drs::update(hi, make_sample(8.0f, 1000.0f, 95.0f, ur::FSR3, 120, 120, false, false));
        EXPECT(r.action == drs::Action::Hold);
    }
    r = drs::update(hi, make_sample(8.0f, 1000.0f, 95.0f, ur::FSR3, 120, 120, false, false));
    EXPECT(r.action == drs::Action::StepDown && r.old_percent == 100 && r.new_percent == 92);
    EXPECT(approx(r.budget_ms, 1000.0f / 120.0f));
    bool hi_recovered = false;
    for (int i = 0; i < drs::kStepDownCooldownWindows + drs::kStepUpWindows + 2; i++) {
        r = drs::update(hi, make_sample(5.0f, 1000.0f, 120.0f, ur::FSR3, 120, 120, false, false));
        if (r.action == drs::Action::StepUp && r.new_percent == 100) hi_recovered = true;
    }
    EXPECT(hi_recovered && ur::percent(hi.resolution_id) == 100);
}

static void test_overload_stepdown_and_floor() {
    drs::State st{};
    // Discrete GPU starts at 100% on FSR 3.1
    EXPECT(ur::percent(drs::effective_resolution(st, 0, ur::FSR3, false, true)) == 100);
    // Transient 2-window spike followed by normal frame must NOT step down
    EXPECT(drs::update(st, make_sample(16.0f, 1200.0f, 48.0f, ur::FSR3, 60, 120, false, false)).action == drs::Action::Hold);
    EXPECT(drs::update(st, make_sample(16.0f, 1200.0f, 48.0f, ur::FSR3, 60, 120, false, false)).action == drs::Action::Hold);
    EXPECT(drs::update(st, make_sample(13.0f, 1200.0f, 60.0f, ur::FSR3, 60, 120, false, false)).action == drs::Action::Hold);
    EXPECT(ur::percent(st.resolution_id) == 100);

    // Sustained overload walks all the way down 100 -> 92 -> 83 -> 75 -> 67 -> 58 -> 50 and stops at 50%
    const int expected[] = {92, 83, 75, 67, 58, 50};
    for (int want : expected) {
        drs::Result r{};
        for (int w = 0; w < drs::kStepDownWindows; w++)
            r = drs::update(st, make_sample(16.2f, 1200.0f, 45.0f, ur::FSR3, 60, 120, false, false));
        EXPECT(r.action == drs::Action::StepDown && r.new_percent == want);
    }
    // Further overload at 50% floor must hold at 50% (never 33%)
    for (int w = 0; w < 20; w++) {
        const auto r = drs::update(st, make_sample(22.0f, 1200.0f, 35.0f, ur::FSR3, 60, 120, false, false));
        EXPECT(r.action == drs::Action::Hold && ur::percent(st.resolution_id) == 50);
    }
}

static void test_cpu_bound_guard() {
    drs::State st{};
    // Native FPS is low (38 < 54), but GPU time is low (10.5 ms = 63% < 75% of 16.67 ms): CPU-bound -> stay sharp!
    for (int w = 0; w < 30; w++) {
        const auto r = drs::update(st, make_sample(10.5f, 1400.0f, 38.0f, ur::FSR3, 60, 120, false, false));
        EXPECT(r.action == drs::Action::Hold && ur::percent(st.resolution_id) == 100);
    }
    // iGPU starting at 100% with GPU at 12.0 ms (72% of budget: below 75% CPU-bound guard) holds 100%
    drs::State st2{};
    for (int w = 0; w < 30; w++) {
        const auto r = drs::update(st2, make_sample(12.0f, 1400.0f, 40.0f, ur::FSR3, 60, 120, false, true));
        EXPECT(r.action == drs::Action::Hold && ur::percent(st2.resolution_id) == 100);
    }
}

static void test_cpu_bound_recovery() {
    // 1. iGPU in a light scene holds the top stop (100%); after sustained overload drops it to 67%,
    //    CPU-limited 40 FPS play with GPU scaling mildly from 7.5 ms at 67% climbs cleanly to 92% without seesawing.
    {
        drs::State st{};
        for (int w = 0; w < 10; w++) {
            const auto r = drs::update(st, make_sample(7.5f, 1400.0f, 40.0f, ur::FSR3, 60, 120, false, true));
            EXPECT(r.action == drs::Action::Hold && ur::percent(st.resolution_id) == 100);
        }
        // Step down 100 -> 92 -> 83 -> 75 -> 67 under sustained GPU overload
        for (int s = 0; s < 4 * drs::kStepDownWindows; s++)
            drs::update(st, make_sample(16.5f, 1400.0f, 45.0f, ur::FSR3, 60, 120, false, true));
        EXPECT(ur::percent(st.resolution_id) == 67);
        int downs = 0, ups = 0;
        for (int w = 0; w < 150; w++) {
            const int pct = ur::percent(drs::effective_resolution(st, 0, ur::FSR3, true, true));
            const float scale = (float)pct / 67.0f;
            const float gpu = 3.0f + 4.5f * scale * scale;   // 67% -> 7.5 ms, 75% -> 8.6 ms, 83% -> 9.9 ms, 92% -> 11.5 ms
            const auto r = drs::update(st, make_sample(gpu, 1400.0f, 40.0f, ur::FSR3, 60, 120, false, true));
            if (r.action == drs::Action::StepDown) downs++;
            if (r.action == drs::Action::StepUp) ups++;
        }
        EXPECT(downs == 0);
        EXPECT(ups == 3);
        EXPECT(ur::percent(st.resolution_id) == 92);
    }

    // 2. iGPU dropped to 67% then CPU-limited at 40 FPS with very low GPU time (6.5 ms) recovers all the way to 100%
    {
        drs::State st{};
        for (int s = 0; s < 4 * drs::kStepDownWindows; s++)
            drs::update(st, make_sample(16.5f, 1400.0f, 45.0f, ur::FSR3, 60, 120, false, true));
        EXPECT(ur::percent(st.resolution_id) == 67);
        int downs = 0, ups = 0;
        for (int w = 0; w < 80; w++) {
            const auto r = drs::update(st, make_sample(6.5f, 1400.0f, 40.0f, ur::FSR3, 60, 120, false, true));
            if (r.action == drs::Action::StepDown) downs++;
            if (r.action == drs::Action::StepUp) ups++;
        }
        EXPECT(downs == 0);
        EXPECT(ups == 4);   // 67 -> 75 -> 83 -> 92 -> 100
        EXPECT(ur::percent(st.resolution_id) == 100);
    }
}

static void test_low_draw_menu_pause() {
    drs::State st{};
    // Build 2 overloaded play windows, then enter menu (draws < 150) for 10 windows -> no step-down and streak resets
    for (int w = 0; w < drs::kStepDownWindows - 1; w++)
        EXPECT(drs::update(st, make_sample(16.5f, 1200.0f, 45.0f, ur::FSR3, 60, 120, false, true)).action == drs::Action::Hold);
    for (int w = 0; w < 10; w++) {
        const auto r = drs::update(st, make_sample(20.0f, 40.0f, 20.0f, ur::FSR3, 60, 120, false, true));
        EXPECT(r.action == drs::Action::Hold && ur::percent(st.resolution_id) == 100);
    }
    // Single overloaded window after returning from menu must not immediately step down (streak was reset)
    EXPECT(drs::update(st, make_sample(16.5f, 1200.0f, 45.0f, ur::FSR3, 60, 120, false, true)).action == drs::Action::Hold);

    // Low draws with low GPU time must never step up either
    for (int w = 0; w < 30; w++) {
        const auto r = drs::update(st, make_sample(4.0f, 80.0f, 60.0f, ur::FSR3, 60, 120, false, true));
        EXPECT(r.action == drs::Action::Hold && ur::percent(st.resolution_id) == 100);
    }
}

static void test_stepup_hysteresis_and_zero_seesaw() {
    // 1. After step-down, must wait full cooldown + kStepUpWindows of clear headroom before stepping up
    drs::State st{};
    for (int w = 0; w < drs::kStepDownWindows; w++)
        drs::update(st, make_sample(16.2f, 1000.0f, 46.0f, ur::FSR3, 60, 120, false, true));
    EXPECT(ur::percent(st.resolution_id) == 92);

    // Menu pause during cooldown must NOT consume cooldown
    for (int w = 0; w < 20; w++)
        drs::update(st, make_sample(6.0f, 50.0f, 60.0f, ur::FSR3, 60, 120, false, true));
    EXPECT(st.cooldown_windows == drs::kStepDownCooldownWindows);

    // Cooldown windows + (kStepUpWindows - 1) clear headroom windows must all HOLD
    const int wait_total = drs::kStepDownCooldownWindows + drs::kStepUpWindows - 1;
    for (int w = 0; w < wait_total; w++) {
        const auto r = drs::update(st, make_sample(8.5f, 1000.0f, 60.0f, ur::FSR3, 60, 120, false, true));
        EXPECT(r.action == drs::Action::Hold && ur::percent(st.resolution_id) == 92);
    }
    // Next window completes step-up back to 100%
    const auto up = drs::update(st, make_sample(8.5f, 1000.0f, 60.0f, ur::FSR3, 60, 120, false, true));
    EXPECT(up.action == drs::Action::StepUp && up.old_percent == 92 && up.new_percent == 100);

    // 2. Zero-seesaw closed-loop simulation across 150 windows on FSR 3.1 (GPU load proportional to pixels)
    // Scene costs 16.0 ms at 100% (overloaded, 50 fps), ~14.2 ms at 92% (comfortable, 60 fps)
    {
        drs::State sim{};
        int changes = 0;
        for (int w = 0; w < 150; w++) {
            const int pct = ur::percent(drs::effective_resolution(sim, 0, ur::FSR3, true, true));
            const float scale = (float)pct / 100.0f;
            const float gpu = 4.0f + 12.0f * scale * scale;   // 100% -> 16.0 ms, 92% -> 14.2 ms
            const float fps = gpu > 16.67f ? 1000.0f / gpu : (gpu > 15.5f ? 51.0f : 60.0f);
            const auto r = drs::update(sim, make_sample(gpu, 1200.0f, fps, ur::FSR3, 60, 120, true, true));
            if (r.action == drs::Action::StepDown || r.action == drs::Action::StepUp) changes++;
        }
        EXPECT(changes == 1 && ur::percent(sim.resolution_id) == 92);
    }

    // The near-miss boundary: a sustained 59 of 60 fps (16.95 ms) drops a stop; 59.5 fps and a steady 60 hold
    {
        drs::State st{};
        drs::Result r{};
        for (int w = 0; w < drs::kStepDownWindows; w++) r = drs::update(st, make_sample(16.95f, 1200.0f, 59.0f, ur::GAME, 60, 120, false, false));
        EXPECT(r.action == drs::Action::StepDown && r.new_percent == 92);
        for (float fps : {59.5f, 60.0f}) {
            drs::State hold{};
            for (int w = 0; w < 20; w++) r = drs::update(hold, make_sample(16.8f, 1200.0f, fps, ur::GAME, 60, 120, false, false));
            EXPECT(r.action == drs::Action::Hold && ur::percent(hold.resolution_id) == 100);
        }
    }

    // 3. Zero-seesaw closed-loop simulation across 150 windows on Game's own stops, and a near miss of the target drops:
    // 100% costs 17.5 ms (57 fps of 60: 0.90 of the target used to keep it there for ever); 92% costs 15.4 ms and holds
    {
        drs::State sim{};
        int changes = 0;
        for (int w = 0; w < 150; w++) {
            const int pct = ur::percent(drs::effective_resolution(sim, 0, ur::GAME, false, true));
            const float gpu = 4.0f + 13.5f * (pct / 100.0f) * (pct / 100.0f);   // 100% -> 17.5 ms, 92% -> 15.4 ms
            const float fps = gpu > 16.67f ? 1000.0f / gpu : 60.0f;
            const auto r = drs::update(sim, make_sample(gpu, 1200.0f, fps, ur::GAME, 60, 120, false, false));
            if (r.action == drs::Action::StepDown || r.action == drs::Action::StepUp) changes++;
        }
        EXPECT(changes == 1 && ur::percent(sim.resolution_id) == 92);
    }

    // 4. Light zone recovery on Game's own: 92% at 8.5 ms (projected 100% = 12.8 ms < 85%) DOES climb back to 100%!
    {
        drs::State sim{};
        for (int w = 0; w < drs::kStepDownWindows; w++)
            drs::update(sim, make_sample(17.5f, 1200.0f, 49.0f, ur::GAME, 60, 120, false, false));
        EXPECT(ur::percent(sim.resolution_id) == 92);
        bool climbed = false;
        for (int w = 0; w < drs::kStepDownCooldownWindows + drs::kStepUpWindows + 2; w++) {
            const auto r = drs::update(sim, make_sample(8.5f, 1200.0f, 60.0f, ur::GAME, 60, 120, false, false));
            if (r.action == drs::Action::StepUp && r.new_percent == 100) climbed = true;
        }
        EXPECT(climbed && ur::percent(sim.resolution_id) == 100);
    }

    // 5. Bounce cooldown escalation AND decay at the top stop (100%): bounce_level must decay back to 0 and
    //    last_step_up_age must reset to -1 instead of incrementing forever at idx + 1 == count.
    {
        drs::State sim{};
        // Drop 100% -> 92%
        for (int w = 0; w < drs::kStepDownWindows; w++)
            drs::update(sim, make_sample(17.5f, 1200.0f, 48.0f, ur::GAME, 60, 120, false, false));
        EXPECT(ur::percent(sim.resolution_id) == 92 && sim.bounce_level == 0);
        // Climb back 92% -> 100%
        for (int w = 0; w < drs::kStepDownCooldownWindows + drs::kStepUpWindows; w++)
            drs::update(sim, make_sample(8.0f, 1200.0f, 60.0f, ur::GAME, 60, 120, false, false));
        EXPECT(ur::percent(sim.resolution_id) == 100 && sim.last_step_up_age == 0);
        // Immediate bounce back down to 92% escalates bounce_level -> 1 (cooldown 20)
        for (int w = 0; w < drs::kStepDownWindows; w++)
            drs::update(sim, make_sample(17.5f, 1200.0f, 48.0f, ur::GAME, 60, 120, false, false));
        EXPECT(ur::percent(sim.resolution_id) == 92 && sim.bounce_level == 1 &&
              sim.cooldown_windows == drs::kStepDownCooldownWindows * 2);
        // Climb back to top stop (100%) after doubled cooldown + step-up windows
        for (int w = 0; w < drs::kStepDownCooldownWindows * 2 + drs::kStepUpWindows; w++)
            drs::update(sim, make_sample(8.0f, 1200.0f, 60.0f, ur::GAME, 60, 120, false, false));
        EXPECT(ur::percent(sim.resolution_id) == 100 && sim.bounce_level == 1 && sim.last_step_up_age == 0);
        // Holding steady at the top stop must decay bounce_level -> 0 and reset last_step_up_age -> -1
        for (int w = 0; w < drs::kStepUpWindows + drs::kStepDownWindows + 3; w++)
            drs::update(sim, make_sample(11.0f, 1200.0f, 60.0f, ur::GAME, 60, 120, false, false));
        EXPECT(sim.bounce_level == 0 && sim.last_step_up_age == -1);
        // Additional steady windows keep last_step_up_age bounded at -1
        for (int w = 0; w < 20; w++)
            drs::update(sim, make_sample(11.0f, 1200.0f, 60.0f, ur::GAME, 60, 120, false, false));
        EXPECT(sim.bounce_level == 0 && sim.last_step_up_age == -1);
    }
}

static void test_switch_bypass_and_saved_resolution() {
    drs::State st{};
    int saved_resolution = 0;   // Auto

    // RX_VK_DRS=0: completely inactive, effective_resolution == 0 (saved)
    EXPECT(drs::effective_resolution(st, saved_resolution, ur::FSR3, true, false) == 0);
    const auto off = drs::update(st, make_sample(20.0f, 1200.0f, 35.0f, ur::FSR3, 60, 120, false, true, saved_resolution, false));
    EXPECT(off.action == drs::Action::Inactive && st.resolution_id == 0 && saved_resolution == 0);

    // Active DRS steps runtime state only; saved_resolution remains 0
    for (int w = 0; w < drs::kStepDownWindows; w++)
        drs::update(st, make_sample(18.0f, 1200.0f, 40.0f, ur::FSR3, 60, 120, true, true, saved_resolution, true));
    EXPECT(saved_resolution == 0 && ur::percent(st.resolution_id) == 92);
    EXPECT(ur::percent(drs::effective_resolution(st, saved_resolution, ur::FSR3, true, true)) == 92);

    // Switching upscaler mid-play resets runtime state cleanly to the new upscaler's stops
    EXPECT(ur::percent(drs::effective_resolution(st, saved_resolution, ur::GAME, false, true)) == 100);
    EXPECT(st.upscaler == ur::GAME && ur::percent(st.resolution_id) == 100);

    // Switching to fixed resolution (e.g. 75% = id 2) resets DRS state cleanly and returns saved_resolution
    EXPECT(drs::effective_resolution(st, 2, ur::GAME, false, true) == 2);
    EXPECT(st.resolution_id == 0);
    const auto fixed = drs::update(st, make_sample(20.0f, 1200.0f, 35.0f, ur::GAME, 60, 120, false, false, 2, true));
    EXPECT(fixed.action == drs::Action::Inactive && st.resolution_id == 0);

    // Read-only publish must NOT mutate a fresh State, and integrated GPUs start at the top stop (100% on FSR 3.1)
    // and hold it in a light scene until sustained overload occurs.
    drs::State fresh{};
    drs::State tmp0 = fresh;
    EXPECT(ur::percent(drs::effective_resolution(tmp0, 0, ur::FSR3, false, true)) == 100);
    EXPECT(fresh.resolution_id == 0 && fresh.upscaler == -1);
    drs::State tmp1 = fresh;
    EXPECT(ur::percent(drs::effective_resolution(tmp1, 0, ur::FSR3, true, true)) == 100);
    const auto first_igpu = drs::update(fresh, make_sample(14.0f, 1200.0f, 60.0f, ur::FSR3, 60, 120, false, true, 0, true));
    EXPECT(first_igpu.action == drs::Action::Hold && ur::percent(fresh.resolution_id) == 100);
}

static void test_drs_min_scale_floors() {
    // Option mapping: 0 -> 33%, 1 -> 42%, 2 -> 50% (default), out-of-range -> 50%
    EXPECT(drs::min_percent_for_option(0) == 33);
    EXPECT(drs::min_percent_for_option(1) == 42);
    EXPECT(drs::min_percent_for_option(2) == 50);
    EXPECT(drs::min_percent_for_option(3) == 58);
    EXPECT(drs::min_percent_for_option(4) == 67);
    EXPECT(drs::min_percent_for_option(5) == 75);
    EXPECT(drs::min_percent_for_option(-1) == 50);
    EXPECT(drs::min_percent_for_option(99) == 50);

    int stops[drs::kMaxStops];

    // Default 50% floor matches legacy stops_for(u, stops) across every upscaler
    for (int u : {(int)ur::GAME, (int)ur::FSR3, (int)ur::OFF, (int)ur::DLSS, (int)ur::FSR4, (int)ur::XESS}) {
        int a[drs::kMaxStops], b[drs::kMaxStops];
        const int na = drs::stops_for(u, a);
        const int nb = drs::stops_for(u, b, 50);
        EXPECT(na == nb);
        for (int i = 0; i < na; i++) EXPECT(a[i] == b[i]);
    }

    // 42% floor unlocks 42% on FSR 3.1, FSR 4, XeSS and Off; DLSS skips 42% (no NGX mode) and Game stays 50%..100%
    {
        const int n = drs::stops_for(ur::FSR3, stops, 42);
        EXPECT(n == 8 && ur::percent(stops[0]) == 42 && ur::percent(stops[1]) == 50 && ur::percent(stops[n - 1]) == 100);
    }
    for (int u : {(int)ur::FSR4, (int)ur::XESS}) {
        const int n = drs::stops_for(u, stops, 42);
        EXPECT(n == 7 && ur::percent(stops[0]) == 42 && ur::percent(stops[1]) == 50 && ur::percent(stops[n - 1]) == 92);
    }
    {
        const int n = drs::stops_for(ur::OFF, stops, 42);
        EXPECT(n == 8 && ur::percent(stops[0]) == 42 && ur::percent(stops[1]) == 50 && ur::percent(stops[n - 1]) == 100);
    }
    {
        const int n = drs::stops_for(ur::MAKO, stops, 42);
        EXPECT(n == 8 && ur::percent(stops[0]) == 42 && ur::percent(stops[1]) == 50 && ur::percent(stops[n - 1]) == 100);
    }
    {
        const int n = drs::stops_for(ur::DLSS, stops, 42);
        EXPECT(n == 6 && ur::percent(stops[0]) == 50 && ur::percent(stops[n - 1]) == 92);
    }
    {
        const int n = drs::stops_for(ur::GAME, stops, 42);
        EXPECT(n == 7 && ur::percent(stops[0]) == 50 && ur::percent(stops[n - 1]) == 100);
    }

    // 33% floor unlocks 33% (and 42% where supported); DLSS unlocks 33% without 42%; Game stays 50%..100%
    {
        const int n = drs::stops_for(ur::FSR3, stops, 33);
        EXPECT(n == 9 && ur::percent(stops[0]) == 33 && ur::percent(stops[1]) == 42 && ur::percent(stops[2]) == 50 &&
              ur::percent(stops[n - 1]) == 100);
    }
    for (int u : {(int)ur::FSR4, (int)ur::XESS}) {
        const int n = drs::stops_for(u, stops, 33);
        EXPECT(n == 8 && ur::percent(stops[0]) == 33 && ur::percent(stops[1]) == 42 && ur::percent(stops[n - 1]) == 92);
    }
    {
        const int n = drs::stops_for(ur::DLSS, stops, 33);
        EXPECT(n == 7 && ur::percent(stops[0]) == 33 && ur::percent(stops[1]) == 50 && ur::percent(stops[n - 1]) == 92);
    }
    {
        const int n = drs::stops_for(ur::OFF, stops, 33);
        EXPECT(n == 9 && ur::percent(stops[0]) == 33 && ur::percent(stops[1]) == 42 && ur::percent(stops[n - 1]) == 100);
    }
    {
        const int n = drs::stops_for(ur::GAME, stops, 33);
        EXPECT(n == 7 && ur::percent(stops[0]) == 50 && ur::percent(stops[n - 1]) == 100);
    }

    // Sustained overload on FSR 3.1 with 42% floor steps down to 42% and holds there (never 33%)
    {
        drs::State st{};
        const int expected[] = {92, 83, 75, 67, 58, 50, 42};
        for (int want : expected) {
            drs::Result r{};
            for (int w = 0; w < drs::kStepDownWindows; w++)
                r = drs::update(st, make_sample(18.0f, 1200.0f, 40.0f, ur::FSR3, 60, 120, false, true, 0, true, 42));
            EXPECT(r.action == drs::Action::StepDown && r.new_percent == want);
        }
        for (int w = 0; w < 10; w++) {
            const auto r = drs::update(st, make_sample(22.0f, 1200.0f, 30.0f, ur::FSR3, 60, 120, false, true, 0, true, 42));
            EXPECT(r.action == drs::Action::Hold && ur::percent(st.resolution_id) == 42);
        }
    }

    // Sustained overload on FSR 3.1 with 33% floor walks through 42% down to 33%, holds there, and clamps up to 50% if floor is raised
    {
        drs::State st{};
        const int expected[] = {92, 83, 75, 67, 58, 50, 42, 33};
        for (int want : expected) {
            drs::Result r{};
            for (int w = 0; w < drs::kStepDownWindows; w++)
                r = drs::update(st, make_sample(18.0f, 1200.0f, 40.0f, ur::FSR3, 60, 120, false, true, 0, true, 33));
            EXPECT(r.action == drs::Action::StepDown && r.new_percent == want);
        }
        for (int w = 0; w < 10; w++) {
            const auto r = drs::update(st, make_sample(24.0f, 1200.0f, 28.0f, ur::FSR3, 60, 120, false, true, 0, true, 33));
            EXPECT(r.action == drs::Action::Hold && ur::percent(st.resolution_id) == 33);
        }
        // Raising floor back to 50% clamps immediately to 50% on next update
        const auto clamped = drs::update(st, make_sample(14.0f, 1200.0f, 60.0f, ur::FSR3, 60, 120, false, true, 0, true, 50));
        EXPECT(clamped.action == drs::Action::Hold && ur::percent(st.resolution_id) == 50);
    }

    // Snapshot active-bit semantics (kDrsSnapActive in vk_drs.cpp effective_resolution_scale()):
    // active DRS stop 7 preserves 42% (5/12 -> 4167), while fixed/inactive stop 7 snaps via ur::snap_render to 50% (5000).
    auto snap_scale = [](int u, int res, bool drs_active) {
        const int pct = drs_active ? ur::percent(res) : ur::percent(ur::snap_render(u, res));
        const float s = pct / 100.0f;
        return s > 0.0f ? (int)(std::clamp((int)std::lround(s * 12.0f), 1, 12) * 10000.0f / 12.0f + 0.5f) : 0;
    };
    for (int u : {(int)ur::FSR3, (int)ur::FSR4, (int)ur::XESS, (int)ur::OFF}) {
        EXPECT(snap_scale(u, 7, true) == 4167);
        EXPECT(snap_scale(u, 7, false) == 5000);
    }
    // Fixed stops 58% (5), 83% (8), and 92% (9) stay intact under Off, matching FSR 3.1.
    EXPECT(snap_scale(ur::OFF, 5, false) == 5833);
    EXPECT(snap_scale(ur::OFF, 8, false) == 8333);
    EXPECT(snap_scale(ur::OFF, 9, false) == 9167);
    EXPECT(snap_scale(ur::DLSS, 7, false) == 5000);
    EXPECT(snap_scale(ur::GAME, 7, false) == 5000);
}

// One ~1 s window on FSR 3.1 (an iGPU, 120 Hz, no V-Sync clamp) against `cap` fps: fixed_mult is a fixed Frame Generation
// multiplier (0 = Off or Auto, where the native FPS is the display's own average and so a noisier signal)
static drs::Result tick(drs::State& st, float gpu_ms, float fps, int cap = 30, bool fg = false, int fixed_mult = 0) {
    drs::Sample s = make_sample(gpu_ms, 1200.0f, fps, ur::FSR3, cap, 120, fg, true);
    s.fg_fixed_mult = fixed_mult;
    return drs::update(st, s);
}

static int pct_of(const drs::State& st) { return ur::percent(st.resolution_id); }

static void test_severe_overload_multi_stop() {
    // 1. nightly-1020 (68.3 ms / 33.3 ms budget = 2.05x at 9.3 FPS): two consecutive severe windows go straight to the stop
    //    that fits (the 50% floor here), where one stop per three windows took ~16-19 s to crawl 100 -> 58%.
    {
        drs::State st{};
        EXPECT(tick(st, 68.3f, 9.3f).action == drs::Action::Hold);
        EXPECT(tick(st, 20.0f, 30.0f).action == drs::Action::Hold);   // (one severe window then a calm one: a spike, nothing moves)
        EXPECT(pct_of(st) == 100);
        EXPECT(tick(st, 68.3f, 9.3f).action == drs::Action::Hold);
        const auto r = tick(st, 68.3f, 9.3f);
        EXPECT(r.action == drs::Action::StepDown && r.old_percent == 100 && r.new_percent == 50);
    }

    // 2. 1.30x budget (43.3 ms): two windows, to the highest stop whose projected GPU time fits inside the budget (75%).
    {
        drs::State st{};
        EXPECT(tick(st, 43.3f, 23.0f).action == drs::Action::Hold);
        const auto r = tick(st, 43.3f, 23.0f);
        EXPECT(r.action == drs::Action::StepDown && r.old_percent == 100 && r.new_percent == 75);
    }

    // 3. One mild window (0.93x) and then a single severe spike (2.1x) is not two severe windows: it holds, and a
    //    mild + severe + severe streak steps down from the sustained (lowest) GPU time, one stop.
    {
        drs::State st{};
        EXPECT(tick(st, 31.0f, 26.0f).action == drs::Action::Hold);
        EXPECT(tick(st, 70.0f, 9.0f).action == drs::Action::Hold);
        EXPECT(tick(st, 20.0f, 30.0f).action == drs::Action::Hold);
        EXPECT(pct_of(st) == 100);
        drs::State st2{};
        EXPECT(tick(st2, 31.0f, 26.0f).action == drs::Action::Hold);
        EXPECT(tick(st2, 70.0f, 9.0f).action == drs::Action::Hold);
        const auto r = tick(st2, 70.0f, 9.0f);
        EXPECT(r.action == drs::Action::StepDown && r.new_percent == 92);
    }

    // 4. 1.16x budget (38.7 ms) is mildly over: three windows and one stop, not a multi-stop jump.
    {
        drs::State st{};
        EXPECT(tick(st, 38.7f, 25.0f).action == drs::Action::Hold);
        EXPECT(tick(st, 38.7f, 25.0f).action == drs::Action::Hold);
        const auto r = tick(st, 38.7f, 25.0f);
        EXPECT(r.action == drs::Action::StepDown && r.old_percent == 100 && r.new_percent == 92);
    }

    // 5. Auto Frame Generation (no fixed multiplier) keeps three windows even when severe; a fixed multiplier takes two.
    {
        drs::State st{};
        EXPECT(tick(st, 68.3f, 9.3f, 30, true, 0).action == drs::Action::Hold);
        EXPECT(tick(st, 68.3f, 9.3f, 30, true, 0).action == drs::Action::Hold);
        const auto r = tick(st, 68.3f, 9.3f, 30, true, 0);
        EXPECT(r.action == drs::Action::StepDown && r.new_percent == 50);
        drs::State fixed{};
        EXPECT(tick(fixed, 68.3f, 9.3f, 30, true, 2).action == drs::Action::Hold);
        EXPECT(tick(fixed, 68.3f, 9.3f, 30, true, 2).action == drs::Action::StepDown);
    }
}

static void test_bounce_damping_recovers_and_resets() {
    // 1. 75% <-> 83% ping-pong: 75% sits at 65% of the budget (21.6 / 33.3 ms) and 83% at 95% (31.7 ms). After the first
    //    bounce back to 75% the tightened headroom keeps it there through the calm decay window (120 windows), while a light scene still recovers.
    {
        drs::State sim{};
        for (int w = 0; w < 3 * drs::kStepDownWindows; w++) tick(sim, 32.0f, 25.0f);   // 100 -> 92 -> 83 -> 75
        EXPECT(pct_of(sim) == 75);
        int ups = 0, downs = 0;
        for (int w = 0; w < 120; w++) {
            const int pct = ur::percent(drs::effective_resolution(sim, 0, ur::FSR3, true, true));
            const auto r = tick(sim, pct >= 83 ? 31.7f : 21.6f, pct >= 83 ? 25.0f : 30.0f);
            if (r.action == drs::Action::StepUp) ups++;
            if (r.action == drs::Action::StepDown) downs++;
        }
        EXPECT(ups <= 1 && downs <= 1 && pct_of(sim) == 75);
        bool recovered = false;
        for (int w = 0; w < drs::kMaxCooldownWindows + drs::kStepUpWindows + 2 && !recovered; w++) {
            const auto r = tick(sim, 16.0f, 30.0f);
            recovered = r.action == drs::Action::StepUp && r.new_percent == 83;
        }
        EXPECT(recovered && pct_of(sim) == 83);
    }

    // 2. Two bounces (bounce_level 2, cooldown 40) must not latch the lower stop: an ordinary scene at 60% of the budget
    //    (10.0 of 16.7 ms, the stop above projecting to 67%) still climbs back after the cooldown.
    //    3. Then the frame rate cap changes (60 -> 30 fps): the hysteresis belongs to the old budget and starts again, so the
    //    climb takes just the clear-headroom windows.
    {
        drs::State st{};
        const auto overload = [&] { for (int w = 0; w < drs::kStepDownWindows; w++) tick(st, 16.2f, 46.0f, 60); };
        const auto climb = [&](float gpu, int cap, int limit) {
            for (int w = 1; w <= limit; w++)
                if (tick(st, gpu, 55.0f, cap).action == drs::Action::StepUp) return w;
            return 0;
        };
        overload();
        EXPECT(pct_of(st) == 92);
        EXPECT(climb(8.5f, 60, drs::kStepDownCooldownWindows + drs::kStepUpWindows + 2) > 0 && pct_of(st) == 100);
        overload();   // (a bounce)
        EXPECT(pct_of(st) == 92 && st.bounce_level == 1);
        EXPECT(climb(8.5f, 60, 2 * drs::kStepDownCooldownWindows + drs::kStepUpWindows + 2) > 0 && pct_of(st) == 100);
        overload();   // (and another)
        EXPECT(pct_of(st) == 92 && st.bounce_level == 2);

        drs::State after_cap = st;
        EXPECT(climb(10.0f, 60, drs::kMaxCooldownWindows + drs::kStepUpWindows + 2) > 0 && pct_of(st) == 100);

        EXPECT(tick(after_cap, 10.0f, 30.0f, 30).action == drs::Action::Hold);
        EXPECT(after_cap.cooldown_windows == 0 && after_cap.bounce_level == 0);
        int up_at = 0;
        for (int w = 2; w <= drs::kStepUpWindows + 2 && !up_at; w++)
            if (tick(after_cap, 10.0f, 30.0f, 30).action == drs::Action::StepUp) up_at = w;
        EXPECT(up_at == drs::kStepUpWindows && pct_of(after_cap) == 100);
    }

    // 4. Calm decay clears bounce_stop_id when bounce_level reaches 0: after bouncing to 75%, a scene at 65% of budget
    //    (21.6 / 33.3 ms, between the tightened 62% and normal 68% thresholds) stays damped through cooldown + calm decay,
    //    then clears bounce_stop_id and recovers to 83%.
    {
        drs::State st{};
        for (int w = 0; w < 3 * drs::kStepDownWindows; w++) tick(st, 32.0f, 25.0f);   // 100 -> 92 -> 83 -> 75
        EXPECT(pct_of(st) == 75);
        for (int w = 0; w < drs::kStepDownCooldownWindows + drs::kStepUpWindows; w++)
            tick(st, 21.6f, 30.0f);   // climb 75 -> 83
        EXPECT(pct_of(st) == 83);
        for (int w = 0; w < drs::kStepDownWindows; w++) tick(st, 31.7f, 25.0f);   // bounce 83 -> 75
        EXPECT(pct_of(st) == 75 && st.bounce_level == 1 && st.bounce_stop_id == st.resolution_id);
        for (int w = 0; w < 2 * drs::kStepDownCooldownWindows + drs::kBounceDecayWindows - 1; w++) {
            const auto r = tick(st, 21.6f, 30.0f);
            EXPECT(r.action == drs::Action::Hold && pct_of(st) == 75);
        }
        EXPECT(tick(st, 21.6f, 30.0f).action == drs::Action::Hold);
        EXPECT(st.bounce_level == 0 && st.bounce_stop_id == 0);
        bool recovered = false;
        for (int w = 0; w < drs::kStepUpWindows - 1 && !recovered; w++) {
            const auto r = tick(st, 21.6f, 30.0f);
            recovered = r.action == drs::Action::StepUp && r.new_percent == 83;
        }
        EXPECT(recovered && pct_of(st) == 83);
    }
}

TEST_CASE("the host DRS controller (gpu/vk/drs.h)") {
    test_stop_tables_and_bounds();
    test_target_budgets_and_framegen();
    test_overload_stepdown_and_floor();
    test_drs_min_scale_floors();
    test_cpu_bound_guard();
    test_cpu_bound_recovery();
    test_low_draw_menu_pause();
    test_stepup_hysteresis_and_zero_seesaw();
    test_severe_overload_multi_stop();
    test_bounce_damping_recovers_and_resets();
    test_switch_bypass_and_saved_resolution();
    CAPTURE(checks);
    CHECK(failures == 0);
}

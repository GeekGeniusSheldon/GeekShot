#include "gpu/vk/upscaler_rows.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

int main() {
    namespace ur = mkwvk::upscaler_rows;
    using ur::DLSS;
    using ur::GAME;
    CHECK("NR engines", ur::supports_nr(ur::DLSS) && ur::supports_nr(ur::FSR3) && ur::supports_nr(ur::FSR4));
    CHECK("unvalidated NR routes excluded", !ur::supports_nr(ur::GAME) && !ur::supports_nr(ur::OFF) &&
                        !ur::supports_nr(ur::XESS) && !ur::supports_nr(ur::SGSR2) && !ur::supports_nr(ur::MAKO));
    // (canonical twelfths: 0 Auto, 4..=12 = 33%..=100%)
    CHECK("canonical twelfths keep their shares", ur::percent(0) == 0 && ur::percent(12) == 100 && ur::percent(9) == 75 &&
                                                  ur::percent(8) == 67 && ur::percent(6) == 50);
    CHECK("Balanced and Ultra Performance", ur::percent(7) == 58 && ur::percent(4) == 33);
    CHECK("values outside 4..=12 are Auto", ur::percent(13) == 0 && ur::percent(3) == 0 && ur::percent(-1) == 0);
    for (int k = mkwvk::scale_twelfth::kMinTwelfth; k <= mkwvk::scale_twelfth::kMaxTwelfth; k++) {
        CHECK("each share is a twelfth", k * 100 / 12 == ur::percent(k) || (k * 100 + 11) / 12 == ur::percent(k));
    }
    CHECK("DLSS's mode names", !std::strcmp(ur::dlss_mode_name(8), "Quality") && !std::strcmp(ur::dlss_mode_name(7), "Balanced") &&
                                   !std::strcmp(ur::dlss_mode_name(6), "Performance") &&
                                   !std::strcmp(ur::dlss_mode_name(4), "Ultra Performance"));
    CHECK("no mode name for Auto, 100% or 75%", !ur::dlss_mode_name(0) && !ur::dlss_mode_name(12) && !ur::dlss_mode_name(9));

    // the game's own: Auto, 100 (12), 83 (10), 75 (9), 67 (8), 50 (6) (42% and 33% stay out of manual stops)
    CHECK("game: Right", ur::step(GAME, 0, 1) == 12 && ur::step(GAME, 12, 1) == 10 && ur::step(GAME, 10, 1) == 9 &&
                             ur::step(GAME, 9, 1) == 8 && ur::step(GAME, 8, 1) == 6 && ur::step(GAME, 6, 1) == 0);
    CHECK("game: Left", ur::step(GAME, 0, -1) == 6 && ur::step(GAME, 12, -1) == 0 && ur::step(GAME, 9, -1) == 10 &&
                            ur::step(GAME, 10, -1) == 12 && ur::step(GAME, 6, -1) == 8);
    // Auto (this PC) tuning skips manual 83% (10) so two steps from 100% (12) still reach 67% (8)
    CHECK("game tune_step reaches 67% in two steps from 100%",
          ur::tune_step(GAME, 12, 1) == 9 && ur::tune_step(GAME, 9, 1) == 8 && ur::tune_step(GAME, 8, 1) == 6 &&
          ur::tune_step(GAME, 10, 1) == 9 && ur::tune_step(GAME, 10, -1) == 12);
    // Spec masks are strictly monotonic in percent across every upscaler.
    for (const auto& sp : mkwvk::upscaler_spec::kSpecs) {
        for (uint16_t mask : {sp.supported_twelfths, sp.manual_twelfths, sp.auto_tune_twelfths}) {
            int prev_pct = 0;
            int count = 0;
            for (int t = mkwvk::scale_twelfth::kMinTwelfth; t <= mkwvk::scale_twelfth::kMaxTwelfth; ++t) {
                if (!mkwvk::upscaler_spec::has_twelfth(mask, t)) continue;
                const int p = ur::percent(t);
                CHECK("spec twelfths strictly ascending in percent", p > prev_pct);
                prev_pct = p;
                ++count;
            }
            CHECK("spec twelfth mask non-empty", count > 0);
        }
    }
    // DLSS: Auto, 100% (12 = DLAA), 92% (11), 83% (10), 75% (9), Quality 67 (8), Balanced 58 (7), Performance 50 (6), Ultra Performance 33 (4)
    CHECK("dlss: Right", ur::step(DLSS, 0, 1) == 12 && ur::step(DLSS, 12, 1) == 11 && ur::step(DLSS, 11, 1) == 10 &&
                             ur::step(DLSS, 9, 1) == 8 && ur::step(DLSS, 8, 1) == 7 && ur::step(DLSS, 7, 1) == 6 &&
                             ur::step(DLSS, 6, 1) == 4 && ur::step(DLSS, 4, 1) == 0);
    CHECK("dlss: Left", ur::step(DLSS, 0, -1) == 4 && ur::step(DLSS, 12, -1) == 0 && ur::step(DLSS, 4, -1) == 6);
    CHECK("dlss tune_step keeps 4-mode Auto ladder", ur::tune_step(DLSS, 11, 1) == 8 && ur::tune_step(DLSS, 8, 1) == 7 &&
                                                     ur::tune_step(DLSS, 7, 1) == 6 && ur::tune_step(DLSS, 6, 1) == 4);
    // a value that is not a step (saved with another upscaler): its neighbours by size
    CHECK("dlss from 42%", ur::step(DLSS, 5, 1) == 4 && ur::step(DLSS, 5, -1) == 6);
    CHECK("game from 58%", ur::step(GAME, 7, 1) == 6 && ur::step(GAME, 7, -1) == 8);
    CHECK("game from 33%", ur::step(GAME, 4, 1) == 0 && ur::step(GAME, 4, -1) == 6);

    // another upscaler: the nearest rounded display percent (the larger twelfth on an exact tie), Auto stays Auto
    CHECK("snap_render to DLSS", ur::snap_render(DLSS, 0) == 0 && ur::snap_render(DLSS, 12) == 12 && ur::snap_render(DLSS, 9) == 9 &&
                                     ur::snap_render(DLSS, 8) == 8 && ur::snap_render(DLSS, 6) == 6 && ur::snap_render(DLSS, 5) == 6);
    CHECK("snap_render to the game's", ur::snap_render(GAME, 7) == 6 && ur::snap_render(GAME, 4) == 6 && ur::snap_render(GAME, 5) == 6 &&
                                           ur::snap_render(GAME, 8) == 8 && ur::snap_render(GAME, 10) == 10 &&
                                           ur::snap_render(GAME, 11) == 12 && ur::snap_render(GAME, 12) == 12);
    CHECK("a value past the row snaps to Auto", ur::snap_render(GAME, 13) == 0 && ur::snap_render(DLSS, -3) == 0);

    // Dense 8-engine runtime enum (0..=7) matching game/upscalers.toml
    {
        const unsigned all = ur::bit(GAME) | ur::bit(DLSS) | ur::bit(ur::FSR3);
        const unsigned fsr3 = ur::bit(GAME) | ur::bit(ur::FSR3);
        CHECK("dense enum values", GAME == 0 && DLSS == 1 && ur::FSR3 == 2 && ur::FSR4 == 3 &&
                                       ur::XESS == 4 && ur::SGSR2 == 5 && ur::MAKO == 6 && ur::OFF == 7 &&
                                       ur::kUpscalers == 8);
        CHECK("upscaler fixed only with nothing but the game's own",
              ur::upscaler_fixed(ur::bit(GAME)) && !ur::upscaler_fixed(fsr3) && !ur::upscaler_fixed(all));
        CHECK("FSR 3.1 is temporal, Game is spatial", ur::spec_for(ur::FSR3).temporal &&
                                                          ur::spec_for(DLSS).temporal &&
                                                          !ur::spec_for(GAME).temporal);
        CHECK("FSR 3.1 steps: above Quality too", ur::step(ur::FSR3, 0, 1) == 12 && ur::step(ur::FSR3, 12, 1) == 11 &&
                                                    ur::step(ur::FSR3, 11, 1) == 10 && ur::step(ur::FSR3, 10, 1) == 9 &&
                                                    ur::step(ur::FSR3, 9, 1) == 8 && ur::step(ur::FSR3, 8, 1) == 7 &&
                                                    ur::step(ur::FSR3, 4, 1) == 0 && ur::step(ur::FSR3, 0, -1) == 4 &&
                                                    ur::snap_render(ur::FSR3, 9) == 9 && ur::snap_render(ur::FSR3, 5) == 6);
        CHECK("the model row waits with FSR 3.1", ur::model_fixed(ur::FSR3, false) && !ur::model_fixed(DLSS, false));
    }
    // AMD FSR 4, Intel XeSS, GSR 2, MAKO, Off
    {
        using ur::FSR3;
        using ur::FSR4;
        using ur::OFF;
        using ur::XESS;
        const unsigned fsr4 = ur::bit(GAME) | ur::bit(FSR4);
        CHECK("upscaler not fixed with FSR 4 alone", !ur::upscaler_fixed(fsr4));
        CHECK("FSR 4 is temporal", ur::spec_for(FSR4).temporal);
        for (int k : {0, 4, 5, 6, 7, 8, 9, 10, 11, 12})
            for (int dir : {1, -1})
                CHECK("FSR 4 and XeSS step as DLSS",
                      ur::step(FSR4, k, dir) == ur::step(DLSS, k, dir) && ur::snap_render(FSR4, k) == ur::snap_render(DLSS, k) &&
                          ur::step(XESS, k, dir) == ur::step(DLSS, k, dir) && ur::snap_render(XESS, k) == ur::snap_render(DLSS, k));
        CHECK("the model row waits with FSR 4", ur::model_fixed(FSR4, false));
        CHECK("GSR 2 takes FSR 3.1's modes", ur::spec_for(ur::SGSR2).temporal &&
              ur::step(ur::SGSR2, 0, 1) == 12 && ur::snap_render(ur::SGSR2, 11) == 11 &&
              ur::takes_rgba16f_scene(ur::SGSR2) && !ur::supports_nr(ur::SGSR2));
        CHECK("MAKO is spatial", !ur::spec_for(ur::MAKO).temporal && !ur::takes_rgba16f_scene(ur::MAKO) &&
              !ur::supports_nr(ur::MAKO) && ur::family(ur::MAKO) == ur::FAMILY_NONE);
        CHECK("MAKO takes FSR 3.1's stops", ur::step(ur::MAKO, 0, 1) == 12 && ur::step(ur::MAKO, 12, 1) == 11 &&
              ur::step(ur::MAKO, 4, 1) == 0 && ur::snap_render(ur::MAKO, 4) == 4 && ur::snap_render(ur::MAKO, 10) == 10);
        CHECK("MAKO asks no LOD bias", ur::upscale_lod_bias_for(ur::MAKO, 5000, -1.0f) == 0.0f &&
              ur::upscale_lod_bias_for(ur::MAKO, 0, -1.0f) == 0.0f);
        const unsigned menu_min = ur::bit(GAME) | ur::bit(OFF);
        CHECK("the row is not fixed where Off is", !ur::upscaler_fixed(menu_min));
        CHECK("Off is spatial", !ur::spec_for(OFF).temporal);
        CHECK("the model row waits with Off", ur::model_fixed(OFF, false));
        CHECK("off: Right", ur::step(OFF, 0, 1) == 12 && ur::step(OFF, 12, 1) == 11 && ur::step(OFF, 11, 1) == 10 &&
                                ur::step(OFF, 10, 1) == 9 && ur::step(OFF, 9, 1) == 8 && ur::step(OFF, 8, 1) == 7 &&
                                ur::step(OFF, 7, 1) == 6 && ur::step(OFF, 6, 1) == 4 && ur::step(OFF, 4, 1) == 0);
        CHECK("off: Left", ur::step(OFF, 0, -1) == 4 && ur::step(OFF, 4, -1) == 6 && ur::step(OFF, 12, -1) == 0);
        CHECK("off keeps 92%, 83%, 58%", ur::snap_render(OFF, 11) == 11 && ur::snap_render(OFF, 10) == 10 && ur::snap_render(OFF, 7) == 7);
        CHECK("snap_render to Off", ur::snap_render(OFF, 0) == 0 && ur::snap_render(OFF, 12) == 12 && ur::snap_render(OFF, 9) == 9 && ur::snap_render(OFF, 4) == 4 &&
                                 ur::snap_render(OFF, 5) == 6 && ur::snap_render(OFF, 13) == 0);
        CHECK("DLSS's Ultra Performance kept by Off, the game's own takes 50%", ur::snap_render(OFF, 4) == 4 && ur::snap_render(GAME, 4) == 6);
        CHECK("Off's 33% to DLSS stays Ultra Performance", ur::snap_render(DLSS, ur::step(OFF, 6, 1)) == 4);
        for (int k : {0, 4, 5, 6, 7, 8, 9, 10, 11, 12})
            for (int dir : {1, -1})
                CHECK("Off steps as FSR 3.1", ur::step(OFF, k, dir) == ur::step(FSR3, k, dir) &&
                                                  ur::snap_render(OFF, k) == ur::snap_render(FSR3, k));
        CHECK("xess temporal", ur::spec_for(XESS).temporal && ur::takes_rgba16f_scene(XESS));
        CHECK("xess mode names", !ur::xess_mode_name(0) && !ur::xess_mode_name(12) &&
                                     !std::strcmp(ur::xess_mode_name(11), "Ultra Quality Plus") &&
                                     !std::strcmp(ur::xess_mode_name(8), "Ultra Quality") &&
                                     !std::strcmp(ur::xess_mode_name(7), "Balanced") &&
                                     !std::strcmp(ur::xess_mode_name(6), "Balanced") &&
                                     !std::strcmp(ur::xess_mode_name(4), "Ultra Performance"));
    }
    // the Window scaling filter: needed only when the window is not the picture's size (unknown: needed)
    CHECK("filter not needed at the output's size", !ur::filter_needed(2560, 1440, 2560, 1440));
    CHECK("filter needed otherwise", ur::filter_needed(2048, 1152, 2560, 1440) && ur::filter_needed(2560, 1440, 2560, 1080) &&
                                         ur::filter_needed(0, 0, 0, 0) && ur::filter_needed(2560, 1440, 0, 0));
    // the DLSS model row: its presets (NVIDIA's numbers, K = 11), RX_VK_DLSS_PRESET over it, and when it applies
    CHECK("model presets", ur::model_preset(ur::MODEL_K) == 11 && ur::model_preset(ur::MODEL_M) == 13 &&
                               ur::model_preset(ur::MODEL_L) == 12 && ur::model_preset(ur::MODEL_DEFAULT) == 0);
    CHECK("model: a value past the row is K", ur::model_preset(-1) == 11 && ur::model_preset(ur::kModels) == 11);
    CHECK("model without the switch", ur::dlss_preset(ur::MODEL_M, nullptr) == 13 && ur::dlss_preset(ur::MODEL_DEFAULT, nullptr) == 0);
    CHECK("RX_VK_DLSS_PRESET wins", ur::dlss_preset(ur::MODEL_M, "K") == 11 && ur::dlss_preset(ur::MODEL_K, "m") == 13 &&
                                        ur::dlss_preset(ur::MODEL_K, "J") == 10 && ur::dlss_preset(ur::MODEL_M, "0") == 0);
    CHECK("RX_VK_DLSS_PRESET not a preset", !ur::preset_env(nullptr) && !ur::preset_env("") && !ur::preset_env("1") &&
                                                !ur::preset_env("05") && ur::dlss_preset(ur::MODEL_M, "7") == 13 &&
                                                ur::dlss_preset(ur::MODEL_L, "") == 12);
    CHECK("preset letters", ur::preset_letter(11) == 'K' && ur::preset_letter(13) == 'M' && ur::preset_letter(0) == '0');
    {
        const uint64_t gb6 = 6ull << 30, gb7 = 7ull << 30, gb8 = 8ull << 30, gb9 = 9ull << 30, gb12 = 12ull << 30;
        CHECK("preset E is 5", ur::kPresetE == 5 && ur::preset_letter(ur::kPresetE) == 'E');
        CHECK("6 GB: the K row draws E", ur::dlss_preset(ur::MODEL_K, nullptr, gb6) == 5 && ur::model_preset(ur::MODEL_K, gb6) == 5 &&
                                             ur::cnn_for_vram(ur::MODEL_K, gb6));
        CHECK("below 7 GiB: E in other modes", ur::cnn_for_vram(ur::MODEL_K, gb7 - 1, false) &&
                                              !ur::cnn_for_vram(ur::MODEL_K, gb7, false));
        CHECK("8 GiB: the K row draws E in Quality", ur::dlss_preset(ur::MODEL_K, nullptr, gb8, true) == 5 &&
                                                    ur::cnn_for_vram(ur::MODEL_K, gb9 - 1, true));
        CHECK("8 GiB: other modes use K", ur::dlss_preset(ur::MODEL_K, nullptr, gb8, false) == 11 &&
                                           !ur::cnn_for_vram(ur::MODEL_K, gb8, false));
        CHECK("9 GB and more (12 GB), or not known: K", ur::dlss_preset(ur::MODEL_K, nullptr, gb12) == 11 &&
                                                        ur::dlss_preset(ur::MODEL_K, nullptr, gb9, true) == 11 &&
                                                        ur::dlss_preset(ur::MODEL_K, nullptr, 0) == 11 && !ur::cnn_for_vram(ur::MODEL_K, 0));
        CHECK("6 GB: M, L and NVIDIA's default as chosen", ur::dlss_preset(ur::MODEL_M, nullptr, gb6) == 13 &&
                                                               ur::dlss_preset(ur::MODEL_L, nullptr, gb6) == 12 &&
                                                               ur::dlss_preset(ur::MODEL_DEFAULT, nullptr, gb6) == 0 &&
                                                               !ur::cnn_for_vram(ur::MODEL_M, gb6) && !ur::cnn_for_vram(ur::MODEL_DEFAULT, gb6));
        CHECK("6 GB: RX_VK_DLSS_PRESET wins", ur::dlss_preset(ur::MODEL_K, "K", gb6) == 11 && ur::dlss_preset(ur::MODEL_K, "m", gb6) == 13 &&
                                                  ur::dlss_preset(ur::MODEL_K, "0", gb6) == 0);
        CHECK("6 GB: a switch that is no preset leaves E", ur::dlss_preset(ur::MODEL_K, "1", gb6) == 5 &&
                                                               ur::dlss_preset(ur::MODEL_K, "", gb6) == 5 &&
                                                               ur::dlss_preset(ur::MODEL_K, "05", gb6) == 5);
    }
    CHECK("model row fixed with the game's own or the switch", ur::model_fixed(GAME, false) && !ur::model_fixed(DLSS, false) &&
                                                               ur::model_fixed(DLSS, true));
    CHECK("FSR 4 model values", ur::FSR4_MODEL_AUTO == 0 && ur::FSR4_MODEL_LITE == 1 && ur::kFsr4Models == 2);
    CHECK("FSR 4 model row fixed with another upscaler", !ur::fsr4_model_fixed(ur::FSR4) && ur::fsr4_model_fixed(ur::DLSS));

    // Vendor families and snap_render
    {
        using ur::FSR3;
        using ur::FSR4;
        CHECK("families", ur::family(DLSS) == ur::FAMILY_DLSS &&
                              ur::family(FSR3) == ur::FAMILY_FSR && ur::family(FSR4) == ur::FAMILY_FSR &&
                              ur::family(ur::XESS) == ur::FAMILY_XESS && ur::family(GAME) == ur::FAMILY_NONE &&
                              ur::family(ur::OFF) == ur::FAMILY_NONE && ur::family(-1) == ur::FAMILY_NONE &&
                              ur::family(ur::kUpscalers) == ur::FAMILY_NONE);
        CHECK("slider values", ur::percent(5) == 42 && ur::percent(10) == 83 && ur::percent(11) == 92);
        CHECK("snap_render keeps a stop", ur::snap_render(DLSS, 10) == 10 && ur::snap_render(DLSS, 12) == 12 &&
                                              ur::snap_render(FSR4, 9) == 9 && ur::snap_render(DLSS, 0) == 0);
        CHECK("snap_render: saved 42% snaps to 50%", ur::snap_render(DLSS, 5) == 6);
        CHECK("snap_render: Game's own and FSR 3.1 match manual_twelfths", ur::snap_render(GAME, 7) == 6 &&
                                                                               ur::snap_render(FSR3, 9) == 9);
    }
    {   // the texture LOD bias added to the game's -0.5
        const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
        const auto total = [&](int up, int share) { return -0.5f + ur::upscale_lod_bias_for(up, share, -1.0f); };
        const auto nvidia = [](float r) { return -0.5f - std::log2(0.75f) + std::log2(r) - 1.0f; };
        for (int share : {3333, 5000, 5833, 6667, 7500, 9167, 10000})
            CHECK("DLSS: NVIDIA's mip bias at each fixed share", near(total(DLSS, share), nvidia(share / 10000.0f)));
        CHECK("DLSS Quality: 1.17 more", near(ur::upscale_lod_bias_for(DLSS, 6667, -1.0f), -1.1699f));
        CHECK("DLSS Performance: 1.58 more", near(ur::upscale_lod_bias_for(DLSS, 5000, -1.0f), -1.585f));
        CHECK("DLSS at 100% (DLAA): -0.585", near(total(DLSS, 10000), nvidia(1.0f)));
        CHECK("DLSS at Auto: the game's 3/4", near(total(DLSS, 0), nvidia(0.75f)));
        CHECK("every DLSS bias is negative and lower at smaller shares",
              ur::upscale_lod_bias_for(DLSS, 3333, -1.0f) < ur::upscale_lod_bias_for(DLSS, 5000, -1.0f) &&
                  ur::upscale_lod_bias_for(DLSS, 5000, -1.0f) < ur::upscale_lod_bias_for(DLSS, 6667, -1.0f) &&
                  ur::upscale_lod_bias_for(DLSS, 10000, -1.0f) < 0.0f);
        CHECK("offset 0: the render size's own detail", near(ur::upscale_lod_bias_for(DLSS, 6667, 0.0f), std::log2(6667 / 7500.0f)) &&
                                                            ur::upscale_lod_bias_for(DLSS, 0, 0.0f) == 0.0f &&
                                                            ur::upscale_lod_bias_for(DLSS, 10000, 0.0f) == 0.0f);
        CHECK("FSR 3.1 / FSR 4: same -1.0 offset as DLSS",
              near(ur::upscale_lod_bias_for(ur::FSR3, 5000, -1.0f), -1.585f) &&
                  near(ur::upscale_lod_bias_for(ur::FSR4, 0, -1.0f), -1.0f) &&
                  near(ur::upscale_lod_bias_for(ur::FSR3, 10000, -1.0f), -0.585f) &&
                  near(ur::upscale_lod_bias_for(ur::FSR4, 10000, -1.0f), -0.585f));
        CHECK("XeSS: the output's mips below 3/4 only",
              near(ur::upscale_lod_bias_for(ur::XESS, 5000, -1.0f), std::log2(5000 / 7500.0f)) &&
                  ur::upscale_lod_bias_for(ur::XESS, 0, -1.0f) == 0.0f &&
                  ur::upscale_lod_bias_for(ur::XESS, 10000, -1.0f) == 0.0f);
        CHECK("no bias for the game's own and Off",
              ur::upscale_lod_bias_for(GAME, 6667, -1.0f) == 0.0f && ur::upscale_lod_bias_for(ur::OFF, 5000, -1.0f) == 0.0f);
    }
    {   // the 3D's size the Render resolution row shows beside each share (render_size: the renderer's own rounding)
        uint32_t w = 0, h = 0;
        CHECK("4K 16:9 at 50% is 1920x1080", ur::render_size(ur::OFF, 6, 3840, 2160, w, h) && w == 1920 && h == 1080);
        CHECK("4K at 67% is 8/12, 2560x1440", ur::render_size(GAME, 8, 3840, 2160, w, h) && w == 2560 && h == 1440);
        CHECK("2048x1152 at 58% is 1195x672", ur::render_size(DLSS, 7, 2048, 1152, w, h) && w == 1195 && h == 672);
        CHECK("21:9 at 50%", ur::render_size(GAME, 6, 5120, 2160, w, h) && w == 2560 && h == 1080);
        CHECK("Auto has no size", !ur::render_size(GAME, 0, 3840, 2160, w, h) && w == 0 && h == 0);
        CHECK("DLSS at 100% (DLAA) draws full size", ur::render_size(DLSS, 12, 3840, 2160, w, h) && w == 3840 && h == 2160);
    }
    std::puts("upscaler rows: all checks passed");
}

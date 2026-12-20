// vk_dlss.cpp's prepare() (cut) against a recording NGX stand-in: the feature made at the largest render size it is
// given (a fixed step's, the host dynamic resolution's top under Auto, NGX's recommended one otherwise), within the
// mode's range; another largest size makes it again once held; refusals retried (release() and dlss_retry() reset them).
#include "check.h"
#include "std_all.h"
#include "dlss_checks.h"
#include "upscaler_rows.h"
namespace dlss_checks = mkwvk::dlss_checks;
namespace upscaler_rows = mkwvk::upscaler_rows;
using VkCommandBuffer = int;
enum NVSDK_NGX_PerfQuality_Value {
    NVSDK_NGX_PerfQuality_Value_MaxPerf, NVSDK_NGX_PerfQuality_Value_Balanced,
    NVSDK_NGX_PerfQuality_Value_MaxQuality, NVSDK_NGX_PerfQuality_Value_UltraPerformance,
    NVSDK_NGX_PerfQuality_Value_DLAA = 5
};
constexpr int NVSDK_NGX_DLSS_Hint_Render_Preset_K = 11, NVSDK_NGX_DLSS_Hint_Render_Preset_L = 12,
              NVSDK_NGX_DLSS_Hint_Render_Preset_M = 13, NVSDK_NGX_DLSS_Hint_Render_Preset_Default = 0,
              NVSDK_NGX_DLSS_Hint_Render_Preset_E = 5;
constexpr int NVSDK_NGX_DLSS_Feature_Flags_MVLowRes = 1, NVSDK_NGX_DLSS_Feature_Flags_IsHDR = 2,
              NVSDK_NGX_DLSS_Feature_Flags_AutoExposure = 4;
constexpr const char* NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA = "aa";
constexpr const char* NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality = "quality";
constexpr const char* NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced = "balanced";
constexpr const char* NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance = "performance";
constexpr const char* NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance = "ultra";
constexpr const char* NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality = "ultra-quality";
struct NVSDK_NGX_Handle {};
using NVSDK_NGX_Result = unsigned;
#define NVSDK_NGX_FAILED(result) ((result) != 0)
// (NGX's result for a creation refused for want of video memory: the one failure prepare may retry by time. Its real value
// is NVSDK_NGX_Result_Fail | 13; the stand-in only has to be this fixture's distinct failure)
constexpr NVSDK_NGX_Result NVSDK_NGX_Result_FAIL_OutOfGPUMemory = 13;
struct NVSDK_NGX_DLSS_Create_Params {
    struct {
        unsigned InWidth = 0, InHeight = 0, InTargetWidth = 0, InTargetHeight = 0;
        NVSDK_NGX_PerfQuality_Value InPerfQualityValue{};
    } Feature;
    unsigned InFeatureCreateFlags = 0;
};
struct State {
    dlss_checks::PresetSettle settle;
    unsigned feature_wanted = 0;
    dlss_checks::PresetSettle mode_settle;
    unsigned feature_size = 0;
    dlss_checks::PresetSettle size_settle;
    unsigned full_frames_held = 0;
    NVSDK_NGX_Handle* feature = nullptr;
    unsigned feature_ow = 0, feature_oh = 0, feature_rw = 0, feature_rh = 0, min_rw = 0, min_rh = 0;
    unsigned feature_preset = 0;
    unsigned feature_model = 0;
    bool feature_hdr = false, feature_aa = false, feature_want_aa = false;
    uint64_t features_made = 0;
    dlss_checks::retry::Refusal refusal;
    void* caps = nullptr;
    void* params = nullptr;
};
State state;
State& st() { return state; }
std::atomic<bool> feature_quality{false};
std::atomic<bool> present_native_pq{false};
bool temporal_hdr_input() { return false; }   // (vk_temporal.cpp: DLAA before the bloom, not in this fixture)
bool prewarm = true;   // (RX_VK_DLSS_PREWARM, on by default)
bool temporal_prewarm_on() { return prewarm; }
namespace perf_report { enum { kDlssRecreated = 4 }; }
unsigned recreated = 0;
void perf_event(int event) { if (event == perf_report::kDlssRecreated) recreated++; }
uint64_t frame = 0;
uint64_t texture_frame_no() { return frame; }
unsigned preset = 11;
struct { int dlss_model = upscaler_rows::MODEL_K; } opts;
uint64_t vram = 0;
uint64_t device_vram_bytes() { return vram; }
const char* dlss_preset_env() {
    static char letter[2]{};
    letter[0] = upscaler_rows::preset_letter(preset);
    return preset ? letter : nullptr;
}
int share = 0;   // (resolution_scale(): 0 is Auto)
int resolution_scale() { return share; }
// (vk_drs.cpp upscale_input_largest: a fixed step's size; under Auto the host dynamic resolution's top (drs_top, 1/10000),
// or 0x0 for the game's own dynamic size (drs_top 0); the output's at full scale)
int drs_top = 0;
bool effective_resolution_auto() { return share == 0 && drs_top == 0; }
bool drs_active_now() { return drs_top > 0; }
void upscale_input_largest(unsigned ow, unsigned oh, bool full, unsigned& w, unsigned& h) {
    const int scale = full ? 10000 : share > 0 ? share : drs_top;
    w = ow, h = oh;
    if (scale <= 0) w = h = 0;
    else if (scale < 10000) upscaler_rows::share_size(ow, oh, scale / 10000.0f, w, h);
}
void logf(const char*, ...) {}
void note_other_work() {}   // (vk_work.h: NGX's own commands, counted as other work)
void temporal_later(std::function<void()> f) { f(); }
void NVSDK_NGX_VULKAN_ReleaseFeature(NVSDK_NGX_Handle*) {}
unsigned quality_hint = 0, dlaa_hint = 0;
void NVSDK_NGX_Parameter_SetUI(void*, const char* param, unsigned value) {
    if (!std::strcmp(param, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality)) quality_hint = value;
    if (!std::strcmp(param, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA)) dlaa_hint = value;
}
namespace mkwvk::rec { enum { B_DIRECT }; void boundary(int) {} }
struct Settings { unsigned w, h, min_w, min_h, max_w, max_h; bool fails = false; };
Settings settings[6];
unsigned queries = 0, creations = 0;
NVSDK_NGX_Result create_result = 0;   // (0: made; else the result NGX's creation returns)
NVSDK_NGX_DLSS_Create_Params captured;
NVSDK_NGX_Result NGX_DLSS_GET_OPTIMAL_SETTINGS(void*, unsigned, unsigned, NVSDK_NGX_PerfQuality_Value mode,
    unsigned* w, unsigned* h, unsigned* max_w, unsigned* max_h, unsigned* min_w, unsigned* min_h, float*) {
    queries++;
    const auto& s = settings[mode];
    *w = s.w; *h = s.h; *max_w = s.max_w; *max_h = s.max_h; *min_w = s.min_w; *min_h = s.min_h;
    return s.fails ? 1 : 0;
}
NVSDK_NGX_Result NGX_VULKAN_CREATE_DLSS_EXT(int, int, int, NVSDK_NGX_Handle** handle, void*,
                                         NVSDK_NGX_DLSS_Create_Params* params) {
    static NVSDK_NGX_Handle feature;
    captured = *params;
    creations++;
    *handle = create_result ? nullptr : &feature;
    return create_result;
}
const char* fail_create_env = nullptr;
const char* test_getenv(const char* name) {
    return !std::strcmp(name, "RX_VK_DLSS_FAIL_CREATE") ? fail_create_env : nullptr;
}
#define getenv test_getenv
// (async DLSS's own feature: not made here)
static void async_release() {}
[[maybe_unused]] static void async_made(const NVSDK_NGX_DLSS_Create_Params&, unsigned, unsigned) {}   // (before async DLSS ran prepare's)
#include "cut/dlss_prepare.inc"
#undef getenv
// (async DLSS's evaluation, on the compute queue: NGX's, the feature it is given kept)
struct TemporalFrame { int color = 0, depth = 0, motion = 0, output = 0; float jitter[2]{}; unsigned render_w = 0, render_h = 0; bool reset = false; };
struct NVSDK_NGX_Resource_VK {};
struct NVSDK_NGX_VK_DLSS_Eval_Params {
    struct { NVSDK_NGX_Resource_VK *pInColor = nullptr, *pInOutput = nullptr; } Feature;
    NVSDK_NGX_Resource_VK *pInDepth = nullptr, *pInMotionVectors = nullptr;
    float InJitterOffsetX = 0, InJitterOffsetY = 0, InMVScaleX = 0, InMVScaleY = 0;
    struct { unsigned Width, Height; } InRenderSubrectDimensions{};
    int InReset = 0;
};
NVSDK_NGX_Resource_VK resource(int, bool) { return {}; }
NVSDK_NGX_Handle* evaluated = nullptr;
NVSDK_NGX_Result NGX_VULKAN_EVALUATE_DLSS_EXT(int, NVSDK_NGX_Handle* feature, void*, NVSDK_NGX_VK_DLSS_Eval_Params*) {
    evaluated = feature;
    return 0;
}
void async_barrier(int) {}
bool async_fail(const char*, unsigned = 0) { return false; }
// (what async DLSS held of its own: a feature beside State's, and with it twice the video memory. Not used any more)
struct AsyncDlss { NVSDK_NGX_Handle* feature = nullptr; void* params = nullptr; bool reset = false; };
[[maybe_unused]] AsyncDlss& async_dlss() { static AsyncDlss a; return a; }
#include "cut/dlss_async_evaluate.inc"
#include "cut/dlss_release.inc"
#include "cut/dlss_retry.inc"
void reset() {
    state = {}; frame = 0; queries = creations = recreated = 0; create_result = 0; prewarm = true; share = 0; drs_top = 0;
    fail_create_env = nullptr;
    feature_quality = false; vram = 0; opts.dlss_model = upscaler_rows::MODEL_K;
    settings[2] = {2293, 960, 1720, 720, 3440, 1440};
    settings[5] = {3440, 1440, 3440, 1440, 3440, 1440};
    settings[1] = {2007, 840, 1720, 720, 3440, 1440};
    settings[0] = {1720, 720, 1720, 720, 3440, 1440};
    settings[3] = {1146, 480, 1146, 480, 1146, 480};
}
int call(unsigned rw, unsigned rh, unsigned& iw, unsigned& ih, bool native = false) {
    const char* why = nullptr;
    return prepare(0, rw, rh, 3440, 1440, native, &iw, &ih, &why);
}
TEST_CASE("async DLSS runs the one feature prepare made, on the compute queue") {
    unsigned iw = 0, ih = 0;
    for (unsigned p : {11u, 13u}) {
        reset(); preset = p;
        REQUIRE((call(2294, 960, iw, ih) == 2 && state.feature));
        evaluated = nullptr;
        CHECK((async_evaluate(1, {}) && evaluated == state.feature && creations == 1));
    }
}
TEST_CASE("the DLSS feature's size, mode, preset and retries") {
    for (unsigned p : {11u, 12u, 13u}) for (bool hdr : {false, true}) {
        reset(); preset = p; present_native_pq = hdr;
        unsigned iw = 0, ih = 0;
        CHECK((call(2294, 960, iw, ih) == 2));
        CHECK((captured.Feature.InWidth == 2293 && captured.Feature.InHeight == 960));
        CHECK((captured.Feature.InTargetWidth == 3440 && captured.Feature.InTargetHeight == 1440));
        CHECK((captured.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_MaxQuality));
        CHECK((captured.InFeatureCreateFlags == unsigned(1 | (hdr ? 6 : 0))));
        CHECK((state.feature_preset == p && iw == 3440 && ih == 1440));
        const unsigned before = queries;
        // The full advertised dynamic range remains available without recreating.
        CHECK((call(2867, 1200, iw, ih) == 1 && creations == 1 && queries == before));
        CHECK((call(1720, 720, iw, ih) == 1 && creations == 1));
        CHECK((call(1434, 600, iw, ih) == 0 && creations == 1 && state.feature != nullptr));
        // Native AA retains the full-resolution creation size.
        CHECK((call(3440, 1440, iw, ih, true) == 2 && creations == 2));
        CHECK((captured.Feature.InWidth == 3440 && captured.Feature.InHeight == 1440));
        CHECK((captured.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_DLAA));
        CHECK((iw == 3440 && ih == 1440));
        CHECK((recreated == 1));   // (the second feature is counted as made again)
    }
    for (bool on : {true, false}) {
        // Under host DRS (drs_top = 10000), effective_resolution_auto() is false and drs_active_now() is true;
        // a full-size non-native-AA frame always selects MaxQuality even with prewarm off, and stepping
        // 100% -> 92% -> 83% -> 100% reuses the single feature without recreation.
        reset(); prewarm = on; share = 0; drs_top = 10000;
        CHECK((!effective_resolution_auto() && drs_active_now()));
        unsigned iw = 0, ih = 0;
        CHECK((call(3440, 1440, iw, ih) == 2 && creations == 1 && recreated == 0));
        CHECK((captured.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_MaxQuality));
        CHECK((!state.feature_aa && !state.feature_want_aa));
        CHECK((call(3154, 1320, iw, ih) == 1 && creations == 1 && recreated == 0));
        CHECK((call(2867, 1200, iw, ih) == 1 && creations == 1 && recreated == 0));
        CHECK((call(3440, 1440, iw, ih) == 1 && creations == 1 && recreated == 0));
    }
    {
        // Leaving fixed 100% DLAA for Auto/DRS 100% must miss the DLAA cache and create MaxQuality (1 recreation).
        reset(); prewarm = false; share = 10000;
        unsigned iw = 0, ih = 0;
        CHECK((call(3440, 1440, iw, ih, true) == 2 && state.feature_aa && state.feature_want_aa));
        share = 0; drs_top = 10000;
        CHECK((!effective_resolution_auto() && drs_active_now()));
        CHECK((call(3440, 1440, iw, ih, false) == 2 && !state.feature_aa && !state.feature_want_aa));
        CHECK((captured.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_MaxQuality));
        CHECK((recreated == 1));
    }
    {
        // F2: If NGX exposes no scaled range accepting the full output size, Dynamic 100% falls back to DLAA and
        // must reuse that fallback feature on consecutive full-size frames without thrashing.
        reset(); prewarm = false; share = 0; drs_top = 10000;
        for (int m : {0, 1, 2, 3}) settings[m].max_w = 2867, settings[m].max_h = 1200;
        unsigned iw = 0, ih = 0;
        CHECK((call(3440, 1440, iw, ih, false) == 2 && creations == 1 && recreated == 0));
        CHECK((captured.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_DLAA));
        CHECK((state.feature_aa && !state.feature_want_aa));
        CHECK((call(3440, 1440, iw, ih, false) == 1 && creations == 1 && recreated == 0));
        CHECK((call(3440, 1440, iw, ih, false) == 1 && creations == 1 && recreated == 0));
    }
    reset(); preset = 11;
    settings[2].fails = true;  // Skipped entries must not shift the selected optimal dimensions.
    unsigned iw = 0, ih = 0;
    CHECK((call(2294, 960, iw, ih) == 2));
    CHECK((captured.Feature.InWidth == 2007 && captured.Feature.InHeight == 840));
    CHECK((captured.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_Balanced));
    reset();
    CHECK((call(1147, 480, iw, ih) == 2));
    CHECK((captured.Feature.InWidth == 1146 && captured.Feature.InHeight == 480));
    CHECK((iw == 1147 && ih == 480));  // Rounded render size still receives sufficient backing storage.
    // (a failure that is not out of video memory stays refused: not tried again each frame, nor after a retry interval,
    // only at once for another key)
    reset(); create_result = 1;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 1));
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 1));
    frame = 100000;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 1));
    preset = 12;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 2));
    // (out of video memory is often temporary: tried again once the interval has passed, at most three attempts, then the
    // refusal stays. A different key is tried at once)
    reset(); preset = 11; create_result = NVSDK_NGX_Result_FAIL_OutOfGPUMemory;
    frame = 0;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 1));
    frame = 599;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 1));
    frame = 600;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 2));
    frame = 1199;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 2));
    frame = 1200;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 3));
    frame = 1800;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 3));
    frame = 100000;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 3));
    preset = 12;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 4));
    // (a final refusal is cleared by a DLSS setting change: dlss_retry clears it and the next call creates at once)
    reset(); preset = 11; create_result = NVSDK_NGX_Result_FAIL_OutOfGPUMemory;
    frame = 0;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 1));
    frame = 600;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 2));
    frame = 1200;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 3));
    CHECK((state.refusal.ended && state.refusal.tries == 3));
    dlss_retry();
    CHECK((state.refusal.key == 0 && state.refusal.tries == 0 && !state.refusal.ended));
    create_result = 0; frame = 1201;
    CHECK((call(2294, 960, iw, ih) == 2 && creations == 4));
    // (and by release(), another engine chosen or the chain idle: the feature and the refusal go together)
    reset(); preset = 11; create_result = NVSDK_NGX_Result_FAIL_OutOfGPUMemory;
    frame = 0;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 1));
    frame = 600;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 2));
    frame = 1200;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 3));
    static NVSDK_NGX_Handle kept;
    state.feature = &kept;
    release();
    CHECK((state.refusal.key == 0 && state.refusal.tries == 0 && !state.refusal.ended && state.feature == nullptr));
    create_result = 0; frame = 1201;
    CHECK((call(2294, 960, iw, ih) == 2 && creations == 4));
    // (the test hook: the next creation returns the chosen result, then the real one)
    reset(); preset = 11; fail_create_env = "13:1";
    frame = 0;
    CHECK((call(2294, 960, iw, ih) == 0 && creations == 1));
    frame = 600;
    CHECK((call(2294, 960, iw, ih) == 2 && creations == 2));
    fail_create_env = nullptr;
    // (a fixed Render resolution gets its own quality mode, though Quality's range holds its size too)
    const auto ranged = [] {
        reset(); preset = 11;
        settings[2] = {2293, 960, 1720, 720, 3440, 1440};   // (Quality)
        settings[1] = {1995, 835, 1720, 720, 3440, 1440};   // (Balanced)
        settings[0] = {1720, 720, 1720, 720, 3440, 1440};   // (Performance)
    };
    ranged(); share = 5000;
    CHECK((call(1720, 720, iw, ih) == 2 && captured.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_MaxPerf));
    CHECK((captured.Feature.InWidth == 1720 && captured.Feature.InHeight == 720));
    ranged(); share = 5833;
    CHECK((call(2007, 840, iw, ih) == 2 && captured.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_Balanced));
    // (Quality to Performance in the menu: made again once the row has held it, then reused)
    ranged(); share = 6667; frame = 0;
    CHECK((call(2294, 960, iw, ih) == 2 && captured.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_MaxQuality));
    share = 5000; frame = 1;
    CHECK((call(1720, 720, iw, ih) == 1 && creations == 1));
    frame = 31;
    CHECK((call(1720, 720, iw, ih) == 2 && captured.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_MaxPerf));
    frame = 100;
    CHECK((call(1720, 720, iw, ih) == 1 && creations == 2));
    // (a fixed step's feature is made at its own size: 67 % at 2294x960, the game's twelfths. 75 % is Quality's too, but its
    // size is not 67 %'s: made again at 2580x1080 once the row has held it, and back down to 67 % made again too, though the
    // range holds it: NGX keeps the larger buffers and presets L and M cost what they hold. The game's own dynamic size
    // (Auto, drs_top 0) names no largest size: NGX's recommended one)
    ranged(); share = 6667; frame = 0;
    CHECK((call(2294, 960, iw, ih) == 2 && captured.Feature.InWidth == 2294 && captured.Feature.InHeight == 960));
    share = 7500; frame = 100;
    CHECK((call(2580, 1080, iw, ih) == 1 && creations == 1));
    frame = 130;
    CHECK((call(2580, 1080, iw, ih) == 2 && creations == 2));
    CHECK((captured.Feature.InWidth == 2580 && captured.Feature.InHeight == 1080 &&
           captured.Feature.InPerfQualityValue == NVSDK_NGX_PerfQuality_Value_MaxQuality));
    share = 6667; frame = 200;
    CHECK((call(2294, 960, iw, ih) == 1 && creations == 2));
    frame = 230;
    CHECK((call(2294, 960, iw, ih) == 2 && creations == 3 && captured.Feature.InWidth == 2294));
    share = 0; frame = 300;
    CHECK((call(1720, 720, iw, ih) == 1 && creations == 3));
    frame = 330;
    CHECK((call(1720, 720, iw, ih) == 2 && creations == 4 && captured.Feature.InWidth == 2293));
    // (Auto with the host's dynamic resolution: made at its top, 11/12 (3154x1320), and kept as it steps down within the
    // range: no feature for each step, and no growth when it steps back up)
    ranged(); drs_top = 9167; frame = 0;
    CHECK((call(3154, 1320, iw, ih) == 2 && captured.Feature.InWidth == 3154 && captured.Feature.InHeight == 1320));
    frame = 100;
    CHECK((call(2294, 960, iw, ih) == 1 && call(1720, 720, iw, ih) == 1 && call(3154, 1320, iw, ih) == 1 && creations == 1));
    // (DLAA to 75 %: the first frames still come at full size. They are not given to a feature (the game's own upscale draws
    // them), at most 30 in a row; the feature is made from the first frame at 75 %, at its size)
    ranged(); share = 7500; frame = 0;
    CHECK((call(3440, 1440, iw, ih) == 0 && call(3440, 1440, iw, ih) == 0 && creations == 0));
    CHECK((call(2580, 1080, iw, ih) == 2 && creations == 1 && captured.Feature.InWidth == 2580));
    CHECK((call(3440, 1440, iw, ih) == 0 && creations == 1));   // (one again later: not given to the 75 % feature either)
    for (int i = 0; i < 29; i++) call(3440, 1440, iw, ih);
    CHECK((call(3440, 1440, iw, ih) == 1 && creations == 1));   // (the 31st in a row: the game stays at full size, taken)
    // (a fixed step's first frame at its size before the row has settled (a load right after the change): made at once, as
    // the first feature always is, at that size)
    ranged(); share = 9167; frame = 0;
    CHECK((call(3154, 1320, iw, ih) == 2 && captured.Feature.InWidth == 3154));
    // The 8 GiB default follows the feature NGX actually made, including through Auto and a settled mode transition.
    ranged(); preset = 0; vram = 8ull << 30;
    CHECK((call(1720, 720, iw, ih) == 2 && feature_quality && state.feature_preset == 5));
    CHECK((quality_hint == 5 && dlaa_hint == 11));
    opts.dlss_model = upscaler_rows::MODEL_M; frame = 1;
    CHECK((call(1720, 720, iw, ih) == 1 && state.feature_preset == 5));
    opts.dlss_model = upscaler_rows::MODEL_L; frame = 2;
    CHECK((call(1720, 720, iw, ih) == 1 && state.feature_preset == 5));
    frame = 32;
    CHECK((call(1720, 720, iw, ih) == 2 && state.feature_preset == 12 && creations == 2));
    ranged(); preset = 0; vram = 8ull << 30;
    CHECK((call(1720, 720, iw, ih) == 2 && feature_quality && state.feature_preset == 5));
    share = 5000; frame = 1;
    CHECK((call(1720, 720, iw, ih) == 1 && feature_quality && state.feature_preset == 5));
    frame = 31;
    CHECK((call(1720, 720, iw, ih) == 2 && !feature_quality && state.feature_preset == 11));
    CHECK((call(3440, 1440, iw, ih, true) == 2 && !feature_quality && state.feature_preset == 11));
    share = 3333;
    CHECK((call(1146, 480, iw, ih) == 2 && !feature_quality && state.feature_preset == 11));
    ranged(); preset = 11; vram = 8ull << 30;
    CHECK((call(2294, 960, iw, ih) == 2 && feature_quality && state.feature_preset == 11 && quality_hint == 11));
    release();
    CHECK((!feature_quality));
    ranged(); preset = 0; vram = 6ull << 30;
    CHECK((call(3440, 1440, iw, ih, true) == 2 && !feature_quality && state.feature_preset == 5));
}

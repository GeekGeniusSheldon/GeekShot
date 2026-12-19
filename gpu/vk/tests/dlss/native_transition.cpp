
// The temporal chain's dispatch (vk_temporal.cpp) and DLSS's feature reuse (vk_dlss.cpp prepare), cut, with no Vulkan or
// NGX: queued scaled frames keep the feature, the native wait is bounded, HDR and an engine switch make it again (#744).
#include "check.h"
#include "std_all.h"
#include "gpu/vk/upscaler_rows.h"
namespace ur = mkwvk::upscaler_rows;
namespace upscaler_spec = mkwvk::upscaler_spec;
struct ActiveUpscaler {
    upscaler_spec::Upscaler engine = upscaler_spec::Upscaler::Game;
    bool force_native_aa = false;
    bool operator==(const ActiveUpscaler&) const = default;
};
static ActiveUpscaler g_active{};
static bool g_fixed_native_aa = false;
static ActiveUpscaler temporal_active() { return g_active; }
static bool effective_fixed_native_aa() { return g_fixed_native_aa; }
static const char* name_of(int mode, bool native_aa = false) {
    const auto& sp = ur::spec_for(mode);
    return (native_aa && sp.native_aa_label) ? sp.native_aa_label : sp.label;
}
struct TestEngine {
    const char* name = "fixture";
    bool feature = false, feature_aa = false, feature_want_aa = false;
    bool feature_hdr = false, requested_hdr = false;
    uint32_t feature_ow = 0, feature_oh = 0, feature_rw = 0, feature_rh = 0;
    uint32_t min_rw = 0, min_rh = 0;
    unsigned feature_preset = 0, feature_model = 0, creations = 0;
    int prepare(int, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh, bool native_aa,
                uint32_t* in_w, uint32_t* in_h, const char**) {
        auto& s = *this;
        const unsigned retained_preset = 0;
        const unsigned model = 0;
        const bool hdr = requested_hdr;
        const bool aa = native_aa && rw == ow && rh == oh;
        const bool other_mode = false;
        const bool other_size = false;
        #include "cut/dlss_reuse.inc"
        // Model a scaled feature that can accept full-size input, just as NGX can.
        feature = true;
        feature_hdr = hdr;
        feature_aa = aa;
        feature_want_aa = aa;
        feature_ow = feature_rw = ow;
        feature_oh = feature_rh = oh;
        min_rw = feature_aa ? ow : ow / 2;
        min_rh = feature_aa ? oh : oh / 2;
        ++creations;
        return 2;
    }
    int prepare(int cmd, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh,
                uint32_t* iw, uint32_t* ih, const char** why) {
        return prepare(cmd, rw, rh, ow, oh, false, iw, ih, why);
    }
    void release() { feature = false; }
};
struct Engine { TestEngine* e; };
struct State {
    TestEngine* drawing = nullptr;
    uint64_t last_frame = 0;
    upscaler_spec::Upscaler drawn_engine = upscaler_spec::Upscaler::Game;
    bool drawn_native_aa = false;
    bool dlaa_waiting = false;
    uint64_t dlaa_wait_frame = 0;
};
static uint64_t fixture_frame = 0;
static uint64_t texture_frame_no() { return fixture_frame; }
static void descriptors_disturbed() {}
template <class... Args> static void logf(const char*, Args...) {}
static void step(State& s, Engine engine, int mode, bool fixed_aa, uint32_t rw, uint32_t rh, bool advance = true) {
    if (advance) ++fixture_frame;
    g_active = {static_cast<upscaler_spec::Upscaler>(mode), fixed_aa};
    g_fixed_native_aa = fixed_aa;
    const uint32_t ow = 3440, oh = 1440;
    const int cmd = 0;
    #include "cut/temporal_dispatch.inc"
    (void)ready;
    s.drawn_engine = active.engine;
    s.drawn_native_aa = native;
}

TEST_CASE("queued scenes, the bounded native wait, reuse, HDR and an engine switch") {
    State state;
    TestEngine ngx, fsr;
    step(state, {&ngx}, ur::DLSS, false, 1720, 720);
    step(state, {&ngx}, ur::DLSS, true, 1720, 720);
    step(state, {&ngx}, ur::DLSS, true, 2294, 960);
    CHECK_MESSAGE(!(ngx.creations != 1 || ngx.feature_ow != 3440 || ngx.feature_oh != 1440),
                  "the queued scaled frames changed the DLSS feature");
    step(state, {&ngx}, ur::DLSS, true, 3440, 1440);
    step(state, {&ngx}, ur::DLSS, true, 3440, 1440);
    CHECK_FALSE((ngx.creations != 2 || !ngx.feature_aa));
    step(state, {&fsr}, ur::FSR4, true, 1720, 720);
    CHECK_FALSE((ngx.feature || fsr.feature_ow != 1720));
    // Leaving fixed 100% DLAA for DRS/scaled 100% rebuilds once (s.feature_aa == aa) instead of leaking DLAA.
    State auto_native;
    TestEngine already_native;
    step(auto_native, {&already_native}, ur::DLSS, false, 3440, 1440);
    step(auto_native, {&already_native}, ur::DLSS, true, 3440, 1440);
    CHECK_FALSE((already_native.creations != 2 || !already_native.feature_aa));
    step(auto_native, {&already_native}, ur::DLSS, false, 3440, 1440);
    CHECK_FALSE((already_native.creations != 3 || already_native.feature_aa));
    State startup;
    TestEngine startup_ngx;
    step(startup, {&startup_ngx}, ur::DLSS, true, 1720, 720);
    CHECK_FALSE((startup_ngx.creations != 1 || startup_ngx.feature_ow != 1720));
    State undersized;
    TestEngine small;
    step(undersized, {&small}, ur::DLSS, false, 1720, 720);
    for (int i = 0; i < 3; ++i) step(undersized, {&small}, ur::DLSS, true, 1720, 720);
    CHECK_FALSE((small.creations != 1 || undersized.drawn_native_aa));
    step(undersized, {&small}, ur::DLSS, true, 1720, 720);
    step(undersized, {&small}, ur::DLSS, true, 1720, 720);
    CHECK_FALSE((small.creations != 2 || !small.feature_aa || small.feature_ow != 1720 || !undersized.drawn_native_aa));
    already_native.requested_hdr = true;
    step(auto_native, {&already_native}, ur::DLSS, true, 3440, 1440);
    CHECK_FALSE((already_native.creations != 4 || !already_native.feature_hdr));
    already_native.requested_hdr = false;
    step(auto_native, {&already_native}, ur::DLSS, true, 3440, 1440);
    CHECK_FALSE((already_native.creations != 5 || already_native.feature_hdr));
    State repeated;
    TestEngine same_frame;
    step(repeated, {&same_frame}, ur::DLSS, false, 1720, 720);
    step(repeated, {&same_frame}, ur::DLSS, true, 1720, 720);
    for (int i = 0; i < 5; ++i) step(repeated, {&same_frame}, ur::DLSS, true, 1720, 720, false);
    CHECK_FALSE((same_frame.creations != 1 || repeated.drawn_native_aa));
    step(repeated, {&same_frame}, ur::DLSS, false, 1720, 720);
    for (int i = 0; i < 3; ++i) step(repeated, {&same_frame}, ur::DLSS, true, 1720, 720);
    CHECK_FALSE((same_frame.creations != 1 || repeated.drawn_native_aa));
    step(repeated, {&same_frame}, ur::DLSS, true, 1720, 720);
    CHECK_FALSE((same_frame.creations != 2 || !repeated.drawn_native_aa));
    // FSR 4's and XeSS's native AA entered from their own scaled mode: the queued scaled frames are drawn by the scaled
    // engine, as DLSS's are for DLAA, not made into a native context at the queued size (#744: FSR 4 made for 1429x804,
    // the creation failed and FSR 4 stayed off)
    const int engines[2] = {ur::FSR4, ur::XESS};
    for (int k = 0; k < 2; ++k) {
        State entering;
        TestEngine scaled;
        step(entering, {&scaled}, engines[k], false, 1720, 720);
        step(entering, {&scaled}, engines[k], true, 1720, 720);
        CAPTURE(k);   // (0 FSR 4, 1 XeSS: a queued scaled frame made a native context at its size)
        CHECK_FALSE((scaled.creations != 1 || scaled.feature_ow != 3440 || entering.drawn_native_aa));
        step(entering, {&scaled}, engines[k], true, 3440, 1440);
        CHECK_FALSE((scaled.creations != 2 || !scaled.feature_aa || !entering.drawn_native_aa));
        // (a scene that stays small: the wait ends after three frames and the native AA runs at that size, as DLAA's does)
        State stays;
        TestEngine small_scaled;
        step(stays, {&small_scaled}, engines[k], false, 1720, 720);
        for (int i = 0; i < 3; ++i) step(stays, {&small_scaled}, engines[k], true, 1720, 720);
        CHECK_FALSE((small_scaled.creations != 1 || stays.drawn_native_aa));
        step(stays, {&small_scaled}, engines[k], true, 1720, 720);
        CHECK_FALSE((small_scaled.creations != 2 || small_scaled.feature_ow != 1720 || !stays.drawn_native_aa));
    }
}

// The Insert menu's upscaler and Quality preset modules (gpu/vk/menu/upscaler.cpp, preset.cpp) built as the renderer builds
// them, without MENU_LAYOUT_ONLY, over stand-ins for what they ask the renderer (below): the rows' help lines, their locks
// (MENU_LOCK) and appliers (MENU_SETTINGS), and the preset engine (apply_preset, apply_auto, auto_chosen). No game or GPU.
// Built and run by tests/test_menu_hooks.py; preset.cpp is its own translation unit, upscaler.cpp is included here for its
// file-local hn_* and lock_* functions.
#include "../../gpu/vk/menu/upscaler.cpp"

#include "menu/preset.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace mkwvk {

Options opts;

// ---- the stand-ins: what the modules ask the renderer, as the test sets it ----
namespace hooks {
DlssWhy dlss = DLSS_OK;
FsrWhy fsr = FSR_OK;
XessWhy xess = XESS_OK;
bool built = true;                  // (DLSS, FSR 4 and XeSS in the build)
int running = -1;                   // (the upscaler that runs: -1 the Upscaler row's value, opts.dlss)
unsigned available = 0;             // (upscalers_available)
uint64_t vram = 0;                  // (device_vram_bytes)
bool start = false;                 // (menu::starting: the start pass)
int drs_resets = 0, sampler_changes = 0, failures_reset = 0, snapshots = 0;
Fsr4Model fsr4_model = FSR4_MODEL_AUTO;
std::vector<std::pair<std::string, int>> game_sets;   // (menu_game_set's calls)

void reset() {
    opts = Options{};
    dlss = DLSS_OK, fsr = FSR_OK, xess = XESS_OK, built = true, running = -1;
    available = (1u << ur::kUpscalers) - 1, vram = 12ull << 30, start = false;
    drs_resets = sampler_changes = failures_reset = snapshots = 0;
    fsr4_model = FSR4_MODEL_AUTO;
    game_sets.clear();
}
} // namespace hooks

DlssWhy dlss_why() { return hooks::dlss; }
FsrWhy fsr4_why() { return hooks::fsr; }
XessWhy xess_why() { return hooks::xess; }
bool dlss_built() { return hooks::built; }
bool fsr4_built() { return hooks::built; }
bool xess_built() { return hooks::built; }
const char* menu_dlss_why_text(int why) {
    static const char* const t[] = {nullptr, "DLSS reason 1", "DLSS reason 2", "DLSS reason 3", "DLSS reason 4",
                                    "DLSS reason 5", "DLSS reason 6", "DLSS reason 7", "DLSS reason 8"};
    static_assert(sizeof t / sizeof t[0] >= DLSS_WHY_COUNT, "a DLSS reason has no stand-in text");
    return why > 0 && why < DLSS_WHY_COUNT ? t[why] : nullptr;
}
int upscaler() { return hooks::running >= 0 ? hooks::running : opts.dlss; }
int upscaler_row() { return upscaler(); }
unsigned upscalers_available() { return hooks::available; }
uint64_t device_vram_bytes() { return hooks::vram; }
void drs_reset() { hooks::drs_resets++; }
void samplers_changed() { hooks::sampler_changes++; }
void temporal_reset_failure() { hooks::failures_reset++; }
void fsr4_set_model(Fsr4Model model) { hooks::fsr4_model = model; }
void menu_game_set(const char* key, int value) { hooks::game_sets.emplace_back(key, value); }
void drs_publish_snapshot() { hooks::snapshots++; }
bool menu_value_held(const int*) { return false; }

namespace menu {
static std::vector<Lock>& lock_list() {
    static std::vector<Lock> l;
    return l;
}
static std::vector<SettingsApplier>& applier_list() {
    static std::vector<SettingsApplier> l;
    return l;
}
int add_lock(const char* key, const char* (*why)()) {
    lock_list().push_back({key, why});
    return 0;
}
const std::vector<Lock>& locks() { return lock_list(); }
int add_settings_applier(const char* name, std::initializer_list<const char*> keys, SettingsApply apply) {
    applier_list().push_back({name, std::vector<const char*>(keys), apply});
    return 0;
}
const std::vector<SettingsApplier>& settings_appliers() { return applier_list(); }
bool starting() { return hooks::start; }
} // namespace menu

} // namespace mkwvk

namespace {

using namespace mkwvk;
int failures = 0;

void need(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}
bool has(const char* text, const char* part) { return text && part && std::strstr(text, part); }

const menu::Lock* lock_of(const char* key) {
    for (const menu::Lock& l : menu::locks())
        if (!std::strcmp(l.key, key)) return &l;
    return nullptr;
}
const menu::SettingsApplier* applier_of(const char* name) {
    for (const menu::SettingsApplier& a : menu::settings_appliers())
        if (!std::strcmp(a.name, name)) return &a;
    return nullptr;
}

// The renderer's locks, by key (the capabilities' locked list), each locked exactly when upscaler_rows.h says its row has
// nothing to choose, its line then the row's help
void check_locks() {
    for (const char* key : {"dlss", "dlss_model", "fsr4_model", "dlss_pre_bloom", "resolution"})
        need(lock_of(key) != nullptr, "upscaler.cpp: a lock is not registered by its key (MENU_LOCK)");
    hooks::reset();
    need(lock_dlss() == nullptr, "lock_dlss: the Upscaler is locked with every upscaler running here");
    hooks::available = ur::bit(ur::GAME);
    hooks::dlss = DLSS_NEEDS_RTX;
    const char* why = lock_dlss();
    need(why != nullptr, "lock_dlss: the Upscaler is not locked with only the game's own running (ur::upscaler_fixed)");
    need(has(why, menu_dlss_why_text(DLSS_NEEDS_RTX)), "lock_dlss: its line does not say why DLSS is not offered");
    need(lock_of("dlss") && lock_of("dlss")->why() == why, "the dlss lock by key is not lock_dlss");
    for (int u = 0; u < ur::kUpscalers; u++) {
        hooks::reset();
        hooks::running = u;
        need((lock_resolution() != nullptr) == ur::render_fixed(u), "lock_resolution is not ur::render_fixed(upscaler())");
        need((lock_dlss_model() != nullptr) == ur::model_fixed(u, false),
             "lock_dlss_model is not ur::model_fixed(upscaler(), RX_VK_DLSS_PRESET)");
        need((lock_fsr4_model() != nullptr) == ur::fsr4_model_fixed(u), "lock_fsr4_model is not ur::fsr4_model_fixed(upscaler())");
        need((lock_dlss_pre_bloom() != nullptr) == ur::pre_bloom_fixed(u),
             "lock_dlss_pre_bloom is not ur::pre_bloom_fixed(upscaler())");
    }
}

// The Upscaler's help: the game's own says why DLSS, FSR 4 and XeSS are not offered (where they are built in); DLSS and DLAA
// ask for more Sharpness
void check_upscaler_help() {
    hooks::reset();
    hooks::running = ur::GAME;
    hooks::dlss = DLSS_NEEDS_DRIVER, hooks::fsr = FSR_NO_LIBRARY, hooks::xess = XESS_NO_LIBRARY;
    const char* now = hn_upscaler(0, -1);
    need(has(now, "The game's own network."), "hn_upscaler: the game's own line is not first");
    need(has(now, menu_dlss_why_text(DLSS_NEEDS_DRIVER)), "hn_upscaler: the help no longer says why DLSS is not offered");
    need(has(now, "AMD's files were not found"), "hn_upscaler: the help no longer says why FSR 4 is not offered");
    need(has(now, "libxess.dll was not found"), "hn_upscaler: the help no longer says why XeSS is not offered");
    hooks::built = false;
    need(now && !std::strcmp(hn_upscaler(0, -1), "The game's own network."),
         "hn_upscaler: a build without DLSS, FSR 4 or XeSS gives reasons for them");
    // (every variant: DLSS's reasons, then FSR's, then XeSS's, then none)
    for (int d = 1; d < DLSS_WHY_COUNT; d++)
        need(has(hn_upscaler(ur::GAME, d), menu_dlss_why_text(d)), "hn_upscaler: a DLSS reason's variant does not say it");
    std::string fsr;
    for (int v = DLSS_WHY_COUNT; v < (int)DLSS_WHY_COUNT + (int)FSR_WHY_COUNT - 1; v++) {
        const char* t = hn_upscaler(ur::GAME, v);
        fsr += t ? t : "";
    }
    for (const char* reason : {"not in this build", "RX_VK_FSR4=0", "AMD's files were not found", "no FSR 4 for this GPU"})
        need(fsr.find(reason) != std::string::npos, "hn_upscaler: the help no longer says why FSR 4 is not offered");
    need(hn_upscaler(ur::GAME, (int)DLSS_WHY_COUNT + (int)FSR_WHY_COUNT + XESS_WHY_COUNT - 2) == nullptr,
         "hn_upscaler: a variant past the reasons is not the end");
    need(hn_upscaler(ur::DLSS, 1) == nullptr, "hn_upscaler: an upscaler but the game's own has a second variant");
    need(has(hn_upscaler(ur::DLSS, 0), "Sharpness to around 80%") && has(hn_upscaler(ur::DLAA, 0), "Sharpness to around 80%"),
         "hn_upscaler: NVIDIA DLSS and DLAA do not say to set Sharpness to around 80%");
    need(!has(hn_upscaler(ur::FSR3, 0), "Sharpness"), "hn_upscaler: FSR 3.1 asks for DLSS's Sharpness");
    // (the capabilities' reasons: the line's own, "" where it runs)
    hooks::reset();
    hooks::dlss = DLSS_NO_RUNTIME, hooks::fsr = FSR_NO_MODEL;
    LsCapabilities caps{};
    menu_caps_upscaler(&caps);
    need(!std::strcmp(caps.upscaler_why[0], menu_dlss_why_text(DLSS_NO_RUNTIME)),
         "menu_caps_upscaler: the capabilities do not say why DLSS is not offered");
    need(has(caps.upscaler_why[1], "no FSR 4 for this GPU"), "menu_caps_upscaler: the capabilities do not say why FSR 4 is not offered");
    need(!caps.upscaler_why[2][0], "menu_caps_upscaler: XeSS that runs has a reason");
    hooks::dlss = DLSS_OK;
    menu_caps_upscaler(&caps);
    need(!caps.upscaler_why[0][0], "menu_caps_upscaler: DLSS that runs has a reason");
}

// The Render resolution's help follows the Upscaler shown: DLSS's modes ask for more Sharpness. The DLSS model's: the CNN
// preset E that DLSS draws with on a card under 7 GB
void check_resolution_and_model_help() {
    hooks::reset();
    hooks::running = ur::DLSS;
    for (int v : {0, 3, 5, 4, 6}) {   // (Auto, 67, 58, 50, 33 %)
        need(has(hn_resolution(v, -1), "Sharpness to around 80%"), "hn_resolution: a DLSS mode does not say to set Sharpness to around 80%");
        need(has(hn_resolution(v, ur::DLSS), "Sharpness to around 80%"), "hn_resolution: DLSS's variant is not DLSS's line");
    }
    hooks::running = ur::GAME;
    need(hn_resolution(3, -1) && !has(hn_resolution(3, -1), "Sharpness"),
         "hn_resolution: the line is not for the Upscaler shown (upscaler())");
    need(hn_resolution(1, ur::kUpscalers) == nullptr, "hn_resolution: a variant past the upscalers is not the end");
    hooks::running = ur::DLSS;
    hooks::vram = 6ull << 30;
    need(has(hn_dlss_model(ur::MODEL_K, -1), "less than 7 GB"), "hn_dlss_model: a card under 7 GB is not shown the CNN preset E");
    need(!has(hn_dlss_model(ur::MODEL_M, -1), "less than 7 GB"), "hn_dlss_model: another model than K is shown the CNN");
    hooks::vram = 12ull << 30;
    need(!has(hn_dlss_model(ur::MODEL_K, -1), "less than 7 GB"), "hn_dlss_model: a card of 12 GB is shown the CNN preset E");
    hooks::running = ur::GAME;
    need(has(hn_dlss_model(ur::MODEL_K, -1), "choose one in the Upscaler row"), "hn_dlss_model: the row does not wait for DLSS");
}

// The appliers take the game's snapshot, run their effects once, and leave a locked row as it is
void check_appliers() {
    const menu::SettingsApplier* up = applier_of("upscaler");
    need(up && applier_of("upscaler_rows"), "upscaler.cpp: an applier is not registered (MENU_SETTINGS)");
    if (!up) return;
    hooks::reset();
    hooks::available = ur::bit(ur::GAME);
    LsSettings now{};
    now.dlss = ur::DLSS;
    up->apply(now, now);
    need(opts.dlss == 0 && hooks::drs_resets == 0, "the upscaler applier takes a locked Upscaler");
    hooks::reset();
    now.dlss = ur::FSR4, now.fsr4_model = 1;
    up->apply(now, now);
    need(opts.dlss == ur::FSR4, "the upscaler applier does not take the Upscaler");
    need(hooks::drs_resets == 1 && hooks::sampler_changes == 1 && hooks::failures_reset == 1,
         "the upscaler applier does not run the Upscaler's effects once");
    need(opts.fsr4_model == 1 && hooks::fsr4_model == FSR4_MODEL_LITE, "the upscaler applier does not choose FSR 4's model again");
    up->apply(now, now);
    need(hooks::drs_resets == 1, "the upscaler applier runs its effects again for the same snapshot");
    hooks::reset();
    hooks::start = true;
    now.dlss = ur::DLSS, now.fsr4_model = 0;
    up->apply(now, now);
    need(opts.dlss == ur::DLSS && hooks::drs_resets == 0, "the start pass runs the upscaler applier's effects");
}

// The Quality preset engine: each tier's rows (its Render resolution kTierResolution's, on the upscaler's steps), Auto (this
// PC)'s from the profile (its upscaler first, never the Output resolution), and Auto chosen again
void check_presets() {
    namespace as = ::auto_settings;
    for (int p = 1; p <= 5; p++) {
        hooks::reset();
        apply_preset(p);
        need(opts.resolution == as::kTierResolution[p], "apply_preset: a tier's Render resolution is not auto_settings.h kTierResolution's");
        need(opts.budget == p && hooks::snapshots == 1, "apply_preset: the tier is not kept as the budget, or not published");
        need(hooks::game_sets.size() == 1 && hooks::game_sets[0].first == "shadow_resolution" && hooks::game_sets[0].second == 0,
             "apply_preset: Shadow resolution is not set back to Auto");
        need(opts.dlss == 0, "apply_preset: a preset changes the Upscaler");
    }
    hooks::reset();
    opts.dlss = ur::DLSS;
    apply_preset(3);
    need(opts.resolution == ur::snap_render(ur::DLSS, as::kTierResolution[3]) && opts.dlss == ur::DLSS,
         "apply_preset: with DLSS the Render resolution is not on DLSS's steps");
    hooks::reset();
    apply_preset(0);
    need(opts.budget == 0 && hooks::game_sets.empty() && opts.resolution == 0, "apply_preset: Custom sets rows");

    hooks::reset();
    auto_choice = {};
    apply_auto();
    need(opts.preset == 0 && hooks::snapshots == 0, "apply_auto: no profile yet sets rows");
    hooks::reset();
    auto_choice = {};
    auto_choice.tier = 3, auto_choice.upscaler = ur::DLSS;
    auto_fp = 42, auto_for = 0, auto_tuned = 7, auto_tuning.steps = 3;
    opts.output_res = 5, opts.handheld = 1;
    apply_auto();
    need(opts.dlss == ur::DLSS, "apply_auto: the profile's Upscaler is not set");
    need(opts.resolution == ur::snap_render(ur::DLSS, as::kTierResolution[3]),
         "apply_auto: the Render resolution is not on the profile's upscaler's steps (opts.dlss set before apply_preset)");
    need(opts.output_res == 5, "apply_auto: Auto sets the Output resolution (a new install's first menu close asks to restart)");
    need(opts.preset == kAutoPreset && opts.handheld == 0, "apply_auto: not Auto (this PC), or the handheld profile kept");
    need(auto_for == 42 && auto_tuned == 0 && auto_tuning.steps == 0, "apply_auto: not chosen for this PC, or the tuning kept");
    hooks::reset();
    auto_choice.tier = 1, auto_choice.upscaler = ur::GAME, auto_choice.resolution = 5;
    apply_preset(kAutoPreset);
    need(opts.preset == kAutoPreset, "apply_preset: Auto (this PC) chosen on the row is not apply_auto");
    need(opts.upscale == 0 && opts.sharpness == 0, "apply_auto: Minimum's Auto is not the plain scale");
    need(opts.resolution == ur::snap_render(ur::GAME, 5), "apply_auto: the profile's own Render resolution is not taken");

    hooks::reset();
    auto_choice = {};
    auto_choice.tier = 2;
    auto_fp = 99, auto_for = 1, auto_tuned = 5, auto_tuning.steps = 2;
    auto_chosen();
    need(opts.budget == 2 && auto_for == 99 && auto_tuned == 0 && auto_tuning.steps == 0,
         "auto_chosen: the tier, this PC's fingerprint or the tuning begun again is missing");
}

} // namespace

int main() {
#ifdef _WIN32
    _putenv("RX_VK_DLSS_PRESET=");
#else
    unsetenv("RX_VK_DLSS_PRESET");
#endif
    check_locks();
    check_upscaler_help();
    check_resolution_and_model_help();
    check_appliers();
    check_presets();
    if (failures) {
        std::fprintf(stderr, "%d menu hook check(s) failed\n", failures);
        return 1;
    }
    std::printf("menu hooks: ok\n");
    return 0;
}

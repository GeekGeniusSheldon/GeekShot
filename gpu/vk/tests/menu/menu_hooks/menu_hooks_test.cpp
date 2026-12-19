// The Insert menu's upscaler and Quality preset modules (gpu/vk/settings/upscaler.cpp, preset.cpp) built as the renderer builds
// them, over stand-ins for what they ask the renderer (below): their locks and reason codes
// (RENDERER_LOCK) and appliers (ON_SETTINGS); the Quality presets' rules are the game's (engine_rules, its tests). No game or GPU.
// The menu_hooks check (gpu/vk/tests/menu/tests.cmake); preset.cpp is its own translation unit, upscaler.cpp is included here for its
// file-local lock_* functions.
#include "gpu/vk/settings/upscaler.cpp"

#include "settings/preset.h"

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
bool fixed_native_aa = false;       // (effective_fixed_native_aa)
unsigned available = 0;             // (upscalers_available)
uint64_t vram = 0;                  // (device_vram_bytes)
bool start = false;                 // (settings_reg::starting: the start pass)
int drs_resets = 0, sampler_changes = 0, failures_reset = 0, snapshots = 0;
Fsr4Model fsr4_model = FSR4_MODEL_AUTO;
std::vector<std::pair<std::string, int>> game_sets;   // (game_setting_store's calls)

void reset() {
    opts = Options{};
    dlss = DLSS_OK, fsr = FSR_OK, xess = XESS_OK, built = true, running = -1, fixed_native_aa = false;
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
int upscaler() { return hooks::running >= 0 ? hooks::running : opts.dlss; }
int upscaler_row() { return upscaler(); }
bool effective_fixed_native_aa() { return hooks::fixed_native_aa; }
unsigned upscalers_available() { return hooks::available; }
uint64_t device_vram_bytes() { return hooks::vram; }
void drs_reset() { hooks::drs_resets++; }
void samplers_changed() { hooks::sampler_changes++; }
std::atomic<int> skip_tail_want{1};   // (vk_replay.cpp: the Skip Upscaler Wait row as the upscaler applier publishes it)
void temporal_reset_failure() { hooks::failures_reset++; }
void fsr4_set_model(Fsr4Model model) { hooks::fsr4_model = model; }
void game_setting_store(const char* key, int value) { hooks::game_sets.emplace_back(key, value); }
void drs_publish_snapshot() { hooks::snapshots++; }
bool value_held(const int*) { return false; }

namespace settings_reg {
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
} // namespace settings_reg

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

const settings_reg::Lock* lock_of(const char* key) {
    for (const settings_reg::Lock& l : settings_reg::locks())
        if (!std::strcmp(l.key, key)) return &l;
    return nullptr;
}
const settings_reg::SettingsApplier* applier_of(const char* name) {
    for (const settings_reg::SettingsApplier& a : settings_reg::settings_appliers())
        if (!std::strcmp(a.name, name)) return &a;
    return nullptr;
}

// The renderer's locks, by key (the capabilities' locked list), each locked exactly when upscaler_rows.h says its setting
// has nothing to choose, saying a reason code (the game's texts: api services/renderer_reasons.rs)
void check_locks() {
    for (const char* key : {"dlss_model", "fsr4_model", "dlss_pre_bloom"})
        need(lock_of(key) != nullptr, "upscaler.cpp: a lock is not registered by its key (RENDERER_LOCK)");
    for (int u = 0; u < ur::kUpscalers; u++) {
        hooks::reset();
        hooks::running = u;
        const char* model = lock_dlss_model();
        need((model != nullptr) == ur::model_fixed(u, false),
             "lock_dlss_model is not ur::model_fixed(upscaler(), RX_VK_DLSS_PRESET)");
        need(!model || !std::strcmp(model, "not_dlss"), "lock_dlss_model: not its reason code");
        need((lock_fsr4_model() != nullptr) == ur::fsr4_model_fixed(u), "lock_fsr4_model is not ur::fsr4_model_fixed(upscaler())");
        for (bool aa : {false, true}) {
            hooks::fixed_native_aa = aa;
            need((lock_dlss_pre_bloom() != nullptr) == ur::pre_bloom_fixed(u, aa),
                 "lock_dlss_pre_bloom is not ur::pre_bloom_fixed(upscaler(), effective_fixed_native_aa())");
        }
    }
}

// The capabilities' reasons: a code for each engine that is built in and does not run, "" where it runs
void check_reasons() {
    hooks::reset();
    hooks::dlss = DLSS_NO_RUNTIME, hooks::fsr = FSR_NO_MODEL;
    LsCapabilities caps{};
    caps_upscaler(&caps);
    need(!std::strcmp(caps.upscaler_why[0], ("dlss:" + std::to_string(DLSS_NO_RUNTIME)).c_str()),
         "caps_upscaler: the capabilities do not say why DLSS is not offered");
    need(!std::strcmp(caps.upscaler_why[1], ("fsr4:" + std::to_string(FSR_NO_MODEL)).c_str()),
         "caps_upscaler: the capabilities do not say why FSR 4 is not offered");
    need(!caps.upscaler_why[2][0], "caps_upscaler: XeSS that runs has a reason");
    hooks::dlss = DLSS_OK;
    caps_upscaler(&caps);
    need(!caps.upscaler_why[0][0], "caps_upscaler: DLSS that runs has a reason");
    hooks::built = false;
    hooks::dlss = DLSS_NOT_BUILT;
    caps_upscaler(&caps);
    need(!caps.upscaler_why[0][0], "caps_upscaler: a build without DLSS gives a reason for it");
}

// The appliers take the game's snapshot, run their effects once, and leave a locked row as it is
void check_appliers() {
    const settings_reg::SettingsApplier* up = applier_of("upscaler");
    const settings_reg::SettingsApplier* rows = applier_of("upscaler_rows");
    need(up && rows, "upscaler.cpp: an applier is not registered (ON_SETTINGS)");
    if (!up || !rows) return;
    hooks::reset();
    LsSettings now{};
    now.dlss = ur::FSR4, now.fsr4_model = 1;
    up->apply(now, now);
    need(opts.dlss == ur::FSR4, "the upscaler applier does not take the Upscaler");
    need(hooks::drs_resets == 1 && hooks::sampler_changes == 1 && hooks::failures_reset == 1,
         "the upscaler applier does not run the Upscaler's effects once");
    need(opts.fsr4_model == 1 && hooks::fsr4_model == FSR4_MODEL_LITE, "the upscaler applier does not choose FSR 4's model again");
    up->apply(now, now);
    need(hooks::drs_resets == 1, "the upscaler applier runs its effects again for the same snapshot");
    hooks::reset();
    now.drs_min_scale = 1;
    rows->apply(now, now);
    need(opts.drs_min_scale == 1 && hooks::drs_resets == 1 && hooks::sampler_changes == 1,
         "the upscaler_rows applier does not apply drs_min_scale once");
    rows->apply(now, now);
    need(hooks::drs_resets == 1 && hooks::sampler_changes == 1,
         "the upscaler_rows applier runs drs_min_scale effects again for the same snapshot");
    hooks::reset();
    hooks::start = true;
    now.dlss = ur::DLSS, now.fsr4_model = 0, now.drs_min_scale = 0;
    up->apply(now, now);
    rows->apply(now, now);
    need(opts.dlss == ur::DLSS && opts.drs_min_scale == 0 && hooks::drs_resets == 0,
         "the start pass runs the upscaler appliers' effects");
}

} // namespace

int main() {
#ifdef _WIN32
    _putenv("RX_VK_DLSS_PRESET=");
#else
    unsetenv("RX_VK_DLSS_PRESET");
#endif
    check_locks();
    check_reasons();
    check_appliers();
    if (failures) {
        std::fprintf(stderr, "%d menu hook check(s) failed\n", failures);
        return 1;
    }
    std::printf("menu hooks: ok\n");
    return 0;
}

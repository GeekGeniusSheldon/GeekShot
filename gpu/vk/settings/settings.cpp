// The renderer's side of the game's settings (#2434): the snapshots it reads (settings_now, settings_start), the values it
// holds itself (Options), the appliers', actions' and locks' registries and the start pass over them. The game owns
// every setting and every rule; the renderer writes nothing back.
#include "settings/internal.h"
#include "settings/settings_apply.h"

namespace mkwvk {

Options opts;

/// One bit per upscaler that runs here (upscaler_rows.h bit). Each backend caches its own answer, so this costs nothing
unsigned upscalers_available() {
    return ur::bit(ur::GAME) | ur::bit(ur::OFF) | ur::bit(ur::MAKO) | ur::dlss_bits(dlss_why() == DLSS_OK) |
           (fsr3::supported() ? ur::bit(ur::FSR3) : 0u) | ur::fsr4_bits(fsr4_why() == FSR_OK) |
           ur::xess_bits(xess_why() == XESS_OK) | (sgsr2_supported() ? ur::bit(ur::SGSR2) : 0u);
}
/// (FSR 3.1 has inputs of its own; DLSS, FSR 4 and XeSS run on the frame chain they share, temporal_mode; Off and MAKO Scaler are neither)
int upscaler() { return fsr3_wanted() ? (int)ur::FSR3 : temporal_spatial() ? temporal_row() : temporal_mode(); }
bool dlss5_offered() { return dlss_nr_offered(); }   // (vk_dlss.cpp: its DLL looked for once a run)
bool dlss5_model_offered() { return dlss_nr_model_offered(); }   // (vk_dlss.cpp: an RTX 50 with both of DLSS 5's files)
/// The Output resolution's live preview under way: the game asked the renderer for it (MkwVkRenderer.
/// output_preview) and has not answered or seen it end. The rows that change the output's shape or the preview's path
/// wait for it (row_fixed)
bool preview_busy() { return output_preview_seconds() != 0; }
/// A value the renderer holds now apart from any row's lock: the output's shape and the preview's path while a
/// preview is under way, the window filter where nothing is scaled, Frame generation by with nothing to choose. The
/// appliers ask it (value_held), each with its module's own lock besides (take_setting)
bool held_now(const int* value) {
    if (preview_busy() && (value == &opts.preset || value == &opts.vsync || value == &opts.framegen || value == &opts.hdr ||
                           value == &opts.reflex || value == &opts.dlss)) return true;
    return (value == &opts.upscale && !filter_needed()) ||
           (value == &opts.framegen_by && framegen_by_fixed());   // (its line says why)
}
std::string gpu_saved_card;           // (the GPU device row's card as the options file saved it, gpu_device_id=: gpu_choice.h)

std::atomic<bool> settings_inited{false};   // (settings_init ran: a snapshot is applied to the options from then on)
/// A row's line in longshot_options.ini (and its key over the control bridge, option_get and option_set). (longshot, #1633)
// (longshot) the rows' values and the options file, kept apart between renderer_tick (the present's thread), renderer_option_set
// (the game's) and the control bridge's menu_setting and menu_setting_set (its own thread). Recursive: a setter reached from
// inside renderer_tick's frame on the same thread does not lock itself out
std::recursive_mutex settings_mu;

static bool start_pass = false;   // (settings_reg::starting: apply_first_snapshot's pass over the appliers)
/// The start pass (settings_init's): the snapshot the host handed over before the start (settings_now, settings_start; the
/// environment's values the game holds for this run are in it: LONGSHOT_SET, the game's --set) over the modules'
/// appliers, which take their held values and run no effect; settings_init's own steps follow. None when no snapshot came
/// (a renderer with no game: a test)
static void apply_first_snapshot() {
    const LsSettings &now = settings_now(), &at_start = settings_start();
    if (!now.size) return;
    start_pass = true;
    for (const settings_reg::SettingsApplier& a : settings_reg::settings_appliers()) a.apply(now, at_start);
    start_pass = false;
}
void settings_init() {
    static bool done;
    if (done) return;
    done = true;
    // (the GPU device's card the start's, by its id as the game keeps it: set_gpu_count)
    {
        const char* card = settings_start().gpu_device_id;
        gpu_saved_card.assign(card, strcspn(card, " \t\r\n"));
    }
    // (#2434: the game's settings, its snapshot's, every option's value: the start pass over the appliers. The first
    // start's defaults below go on them)
    apply_first_snapshot();
    sim_turf_init_options();   // (#2772: the turf around Link's renderer and values, settings/sim_turf.cpp)
    fsr4_set_model(opts.fsr4_model ? FSR4_MODEL_LITE : FSR4_MODEL_AUTO);
    drs_publish_snapshot();
    settings_inited.store(true, std::memory_order_release);
}


int vsync_row() { return !opts.vsync && headset::on() ? 2 : opts.vsync; }
/// (longshot) The Threaded rendering row, resolved once for the run (threaded_rendering.h): the setting as the run started
/// (settings_start: a reader can come before the device is picked, after the game's first snapshot), the physical cores among the
/// logical processors the process may run on (usable_cores: its affinity mask, a core's SMT siblings counted once; the
/// logical count where the cores cannot be read) and, for Auto, whether the mode is safe on this run. Known at the start and
/// read here: the capture off (RX_VK_CAPTURE=0: a replay behind the game is right only from the capture),
/// RX_VK_LOW_SPEC, a frame dump (RX_VK_DUMP), a benchmark replay (RX_VK_BENCH), and buffer pools with no mirrors at all
/// (pools_mirrored: an integrated GPU where !f.discrete(), or RX_VK_MIRROR=0), asked last and only when Auto would otherwise
/// pick the threads, since it reads the device. When only mirrors are absent, without_mirrors(c, cores) keeps the recorder
/// thread alone at kAutoRecorderOnlyCores (4) or more physical cores while leaving the render thread off, and turns both off
/// below that threshold. Not known at the start, so not here: one pool refused its mirror or over the
/// mirrors' budget while the game runs (that needs the run-time fallback, which is not written). On is the player's word:
/// nothing is checked for it. Each reader takes its half: render_thread_wanted, recorder_thread_wanted
static const threaded::Choice& threaded_choice() {
    static const threaded::Choice choice = [] {
        const unsigned cpus = usable_cpus(), cores = usable_cores();
        const char* capture = getenv("RX_VK_CAPTURE");
        // (vk_memory.cpp capture_on's reading: 0 none, anything else the capture)
        const char* unsafe = capture && atoi(capture) == 0 ? "RX_VK_CAPTURE" :
                             env_on("RX_VK_LOW_SPEC") ? "RX_VK_LOW_SPEC" : getenv("RX_VK_DUMP") ? "RX_VK_DUMP" :
                             getenv("RX_VK_BENCH") ? "RX_VK_BENCH" : nullptr;
        threaded::Choice c = threaded::choose(settings_start().threaded_rendering, cores, unsafe != nullptr);
        if (threaded::auto_picked(c) && !pools_mirrored()) {
            c = threaded::without_mirrors(c, cores);
            unsafe = "the buffer pools have no mirrors";
        }
        char line[256];
        threaded::describe(line, sizeof line, c, cores, cpus, unsafe);
        logf("vk: Threaded rendering: %s", line);
        return c;
    }();
    return choice;
}
bool render_thread_wanted() { return threaded_choice().render_thread; }
bool recorder_thread_wanted() { return threaded_choice().recorder_thread; }

void set_gpu_count(int count) {
    if (!gpu_saved_card.empty()) {
        const int at = gpu_choice::menu_of_card(gpu_device_cards, gpu_saved_card);
        if (at > 0 && at != opts.gpu_device)
            logf("vk: GPU device: the saved card (%s) is %d: %s now, not %d", gpu_saved_card.c_str(), at - 1,
                 gpu_device_names[at - 1].c_str(), opts.gpu_device - 1);
        else if (!at) logf("vk: GPU device: the saved card (%s) is not here: Auto for this run, kept for when it is back", gpu_saved_card.c_str());
        opts.gpu_device = at;
    }
    if (opts.gpu_device > count) opts.gpu_device = 0;
}

bool scene_rgba16f() { return host && host->scene_rgba16f && host->scene_rgba16f() != 0; }
int memory_tier_now() {
    const LsSettings& s = settings_now();
    if (s.memory_budget > 0) return s.memory_budget;
    if (s.quality_preset > 0 && s.quality_preset < kAutoPreset) return s.quality_preset;   // (a preset and memory_budget=0)
    return auto_choice.tier;
}
int upscaler_family_now() {
    static_assert(ur::FAMILY_NONE == HOS_UPSCALER_NONE && ur::FAMILY_DLSS == HOS_UPSCALER_DLSS &&
                  ur::FAMILY_FSR == HOS_UPSCALER_FSR && ur::FAMILY_XESS == HOS_UPSCALER_XESS, "upscaler_rows.h family: vk_api.h's numbers");
    return ur::family(upscaler());
}
// (longshot) what plays the controller used last, as the host wrote it back (renderer_option_set)

// ---- (longshot, #2434) the game's settings as a typed snapshot, and what the renderer alone knows ----
// (vk_api.h version 71: settings_apply, capabilities, renderer_status; game/settings_abi.h, game/settings_caps.h). The game
// owns every setting: the renderer reads the snapshot where it uses a value, and a module's applier (ON_SETTINGS) runs
// its effect or takes a value it holds: nothing saved (the game writes the file), no Quality preset made Custom (the
// game's preset set its rows already), no restart question (the game's own).
namespace settings_reg {
namespace {
std::vector<SettingsApplier>& appliers() {
    static std::vector<SettingsApplier> all;
    return all;
}
} // namespace
int add_settings_applier(const char* name, std::initializer_list<const char*> keys, SettingsApply apply) {
    appliers().push_back({name, std::vector<const char*>(keys), apply});
    return static_cast<int>(appliers().size());
}
const std::vector<SettingsApplier>& settings_appliers() { return appliers(); }
bool starting() { return start_pass; }
namespace {
std::vector<Press>& presses() {
    static std::vector<Press> all;
    return all;
}
} // namespace
int add_press(const char* key, void (*press)(), bool confirm) {
    presses().push_back({key, press, confirm});
    return static_cast<int>(presses().size());
}
std::vector<Lock>& lock_list() {
    static std::vector<Lock> all;
    return all;
}
int add_lock(const char* key, const char* (*why)()) {
    lock_list().push_back({key, why});
    return static_cast<int>(lock_list().size());
}
const std::vector<Lock>& locks() { return lock_list(); }
const Press* find_press(const char* key) {
    for (const Press& p : presses())
        if (key && !strcmp(p.key, key)) return &p;
    return nullptr;
}
} // namespace settings_reg
bool value_held(const int* value) { return held_now(value); }
// The core's settings whose effects are its own: HDR held through an Output resolution preview, the samplers made again
// for the filtering and the preset, the Button prompts' restart value when the
// host takes them live (a restart row: the start's). The HDR values it presents with are read from the snapshot
ON_SETTINGS(core, "hdr", "anisotropic_filtering",
              "quality_preset", "button_prompts") {
    take_setting(opts.hdr, now.hdr);   // (held while an Output resolution preview is under way: held_now)
    const bool aniso = take_setting(opts.anisotropy, now.anisotropic_filtering);
    const bool preset = take_setting(opts.preset, now.quality_preset);
    // (its rows, its mip trimming (memory_budget) and Auto (this PC)'s own state are the game's, engine_rules preset_lines)
    if (preset) drs_reset();
    if (aniso || preset) samplers_changed();
    // (Button prompts take a restart, unless the host has every part of the prompts live: host/prompts.c)
    const bool prompts_live = host && host->prompts_live && (host->prompts_live() & HOS_PROMPTS_LIVE_ALL) == HOS_PROMPTS_LIVE_ALL;
    take_setting(opts.prompts, prompts_live ? now.button_prompts : at_start.button_prompts);
}
namespace {
/// A snapshot of this layout: the one game/settings_abi.h was made with
bool snapshot_ok(const LsSettings* s) {
    return s && s->size == sizeof(LsSettings) && s->layout == LS_SETTINGS_LAYOUT;
}
/// A name copied into a fixed field, NUL-ended, cut at a character's end (caps_name)
void put_name(char* out, size_t cap, const std::string& name) { caps_name(out, cap, name.c_str()); }
} // namespace

namespace {
// (the game's latest snapshot and the start's: each one it hands over stays for the run, vk_api.h settings_apply)
const LsSettings no_settings{};
std::atomic<const LsSettings*> settings_now_at{nullptr}, settings_start_at{nullptr};
} // namespace
const LsSettings& settings_now() {
    const LsSettings* s = settings_now_at.load(std::memory_order_acquire);
    return s ? *s : no_settings;
}
bool settings_start_ready() { return settings_start_at.load(std::memory_order_acquire) != nullptr; }
const LsSettings& settings_start() {
    const LsSettings* s = settings_start_at.load(std::memory_order_acquire);
    return s ? *s : no_settings;
}

int apply_settings_snapshot(const LsSettings* now, const LsSettings* at_start) {
    if (!snapshot_ok(now) || !snapshot_ok(at_start)) return 0;
    settings_start_at.store(at_start, std::memory_order_release);
    settings_now_at.store(now, std::memory_order_release);
    // (one before settings_init: kept for its start pass, which reads the same pointers)
    if (!settings_inited.load(std::memory_order_acquire)) return 1;
    probe_upscalers_first();
    std::lock_guard lk(settings_mu);
    // (#2434: the modules' own appliers, which read their fields from the snapshot and run their effects themselves)
    const int prev_dlss = opts.dlss, prev_res = opts.resolution, prev_preset = opts.preset;
    for (const settings_reg::SettingsApplier& a : settings_reg::settings_appliers()) a.apply(*now, *at_start);
    if (opts.dlss != prev_dlss || opts.resolution != prev_res || opts.preset != prev_preset) {
        drs_reset();
        samplers_changed();
    }
    // (nothing goes back: the game keeps the settings and writes the file)
    return 1;
}

// ---- (longshot) the game side, through MkwVkHost (vk_api.h, version 49): its settings by key, the colour vision mode the
// menu's palette follows (settings/options.h's "the game side") ----
namespace {
/// The game side's table, or nullptr while there is none
const MkwVkHost* game_side() { return host && host->game_setting_count && host->game_setting_row ? host : nullptr; }
/// The game's setting of this key now, nullptr for none
const GameSettingRow* game_row_now(const char* key) {
    const MkwVkHost* g = game_side();
    if (!g || !key) return nullptr;
    const int n = g->game_setting_count();
    for (int i = 0; i < n; i++)
        if (const GameSettingRow* r = g->game_setting_row(i); r && r->key && !strcmp(r->key, key)) return r;
    return nullptr;
}
} // namespace
bool game_setting_value(const char* key, int* out) {
    const MkwVkHost* g = game_side();
    if (!g || !game_row_now(key)) return false;
    *out = g->game_setting_get(key);
    return true;
}
void game_setting_store(const char* key, int value) {
    if (const MkwVkHost* g = game_side(); g && g->game_setting_set) g->game_setting_set(key, value);
}
int colour_vision_mode() {
    // (the Colour vision mod's setting: its output effect corrects the picture, and the Insert menu, drawn after every
    // output effect, corrects its own palette by the same mode. No setting: the mod is off)
    int mode = 0;
    return game_setting_value("colour_vision", &mode) && mode >= 1 && mode <= 3 ? mode : 0;
}

} // namespace mkwvk

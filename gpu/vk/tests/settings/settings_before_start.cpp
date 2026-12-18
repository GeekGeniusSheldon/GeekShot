// The renderer has the game's settings before anything in mkwvk_init reads them (load_global's DLSS FG start, create_device):
// vk_main.cpp's init_body up to load_global, cut, run with the real vk_api.h on a host with settings and on one without.
#include "check.h"
#include "vk_api.h"
#include <cstdio>
#include <new>
static const LsSettings* taken_now = nullptr;
static const LsSettings* taken_start = nullptr;
static int seen = -1;   // (what load_global found: 1 the settings, 0 none)
namespace mkwvk {
const MkwVkHost* host;
static MkwVkHost host_storage;
namespace i18n { const char* (*played_language)(void); }
namespace cxx_escape {
struct Hooks { void (*log)(const char*); void (*out_of_memory)(const char*); void (*fatal)(const char*); };
Hooks g_hooks;
}
void new_refused() {}
void fatal_end(const char*) {}
void logf(const char*, ...) {}
int apply_settings_snapshot(const LsSettings* now, const LsSettings* at_start) {
    if (!now || !at_start) return 0;
    taken_now = now, taken_start = at_start;
    return 1;
}
}
static bool load_global() {
    seen = taken_now && taken_start ? 1 : 0;
    return true;
}
static const char* hos_load_error() { return ""; }
#include "cut/init_body_head.inc"

    return nullptr;
}
static LsSettings now_is, start_is;
// (#3423: the host's start snapshot is what publishes the current one on a cold start, --prepare-shaders: asked first)
static bool start_asked = false, now_before_start = false;
static const LsSettings* give_now() { if (!start_asked) now_before_start = true; return &now_is; }
static const LsSettings* give_start() { start_asked = true; return &start_is; }
static const LsSettings* give_none() { return nullptr; }
static bool profile_loaded = false, current_read_too_soon = false;
static const LsSettings* load_profile() {
    profile_loaded = true;
    return &start_is;
}
static const LsSettings* current_after_profile_load() {
    if (profile_loaded) return &now_is;
    current_read_too_soon = true;
    return nullptr;
}

TEST_CASE("renderer startup loads the profile before reading current settings") {
    MkwVkHost h{};
    h.version = MKWVK_API_VERSION;
    h.game_settings_at_start = load_profile;
    h.game_settings = current_after_profile_load;
    taken_now = taken_start = nullptr;
    seen = -1;
    profile_loaded = current_read_too_soon = false;
    init_body(&h);
    CHECK_MESSAGE(!current_read_too_soon, "current settings read before the startup profile was loaded");
    CHECK(seen == 1);
    CHECK(taken_now == &now_is);
    CHECK(taken_start == &start_is);
}
TEST_CASE("a host with the old UI frames and no pause draw markers is refused before renderer startup") {
    MkwVkHost old{};
    old.version = MKWVK_API_VERSION + 1;   // (another interface's: 104, before the pause draw markers, was one)
    mkwvk::host = nullptr;
    seen = -1;
    CHECK(init_body(&old) == nullptr);
    CHECK(mkwvk::host == nullptr);
    CHECK(seen == -1);
}
TEST_CASE("load_global finds the host's settings applied, and still runs on a host with none yet") {
    MkwVkHost h{};
    h.version = MKWVK_API_VERSION;
    h.out_of_memory = nullptr;
    h.game_settings = give_now, h.game_settings_at_start = give_start;
    init_body(&h);
    CHECK_MESSAGE(seen == 1, "load_global ran before the renderer had the game's settings");
    CHECK((taken_now == &now_is && taken_start == &start_is));
    CHECK_MESSAGE(!now_before_start, "the current snapshot was asked for before the start one: null on a cold start");
    taken_now = taken_start = nullptr, seen = -1;
    h.game_settings = give_none, h.game_settings_at_start = give_none;
    init_body(&h);
    CHECK(seen == 0);
    h.game_settings = nullptr, h.game_settings_at_start = nullptr, seen = -1;
    init_body(&h);
    CHECK(seen == 0);
}
TEST_CASE("the settings layout is FNV-1a of its text, computed by the compiler") {
    // (game/settings_abi.h: LS_SETTINGS_LAYOUT from LS_SETTINGS_LAYOUT_TEXT; host-sys's settings_abi::LAYOUT is the same
    // function of the same text, its test settings_link's the_settings_layout_is_the_hash_of_the_headers_text)
    static_assert(ls_settings_layout_hash("") == 0xcbf29ce484222325ull && ls_settings_layout_hash("a") == 0xaf63dc4c8601ec8cull,
                  "FNV-1a, 64 bits");
    static_assert(LS_SETTINGS_LAYOUT == ls_settings_layout_hash(LS_SETTINGS_LAYOUT_TEXT), "a constant");
    uint64_t h = 0xcbf29ce484222325ull;
    for (const char* c = LS_SETTINGS_LAYOUT_TEXT; *c; ++c) h = (h ^ static_cast<unsigned char>(*c)) * 0x100000001b3ull;
    CHECK(LS_SETTINGS_LAYOUT == h);
    CHECK(sizeof(LS_SETTINGS_LAYOUT_TEXT) > 1000);   // (every part's line: the real layout, not an empty text)
}

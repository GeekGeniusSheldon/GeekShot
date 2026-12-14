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
static const LsSettings* give_now() { return &now_is; }
static const LsSettings* give_start() { return &start_is; }
static const LsSettings* give_none() { return nullptr; }
TEST_CASE("a host with the old UI frames and no pause draw markers is refused before renderer startup") {
    MkwVkHost old{};
    old.version = 104;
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
#if MKWVK_API_VERSION >= 89
    h.game_settings = give_now, h.game_settings_at_start = give_start;
#endif
    init_body(&h);
    CHECK_MESSAGE(seen == 1, "load_global ran before the renderer had the game's settings");
    CHECK((taken_now == &now_is && taken_start == &start_is));
    taken_now = taken_start = nullptr, seen = -1;
#if MKWVK_API_VERSION >= 89
    h.game_settings = give_none, h.game_settings_at_start = give_none;
    init_body(&h);
    CHECK(seen == 0);
    h.game_settings = nullptr, h.game_settings_at_start = nullptr, seen = -1;
    init_body(&h);
    CHECK(seen == 0);
#endif
    static_assert(MKWVK_API_VERSION >= 89, "the host's settings come with version 89");
}

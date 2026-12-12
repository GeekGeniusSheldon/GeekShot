// SDL2 on Wayland takes libdecor from the start (display_sdl.c hos_display_init, #992: SDL2 2.32's switch to it while it
// waits for the first configure never ends on COSMIC): the hint before SDL_Init for SDL2, never for SDL3 or headless.
#include "self_run.h"
#include <cstdarg>
#include <vector>
#define HOS_APP_ID "dev.magicbean.Longshot"
enum { HOS_SDL_VIDEO = 0x20, HOS_SDL_EVENTS = 0x4000 };
static int version, inits;
static std::vector<std::string> hints;
static void hos_log(const char*, ...) {}
static int hos_sdl_load() { return version; }
static void hos_sdl_identity(const char*, const char*) {}
static void hos_sdl_hint(const char* name, const char* value) { hints.push_back(std::string(inits ? "late:" : "") + name + "=" + value); }
static int hos_sdl_init(unsigned) { return ++inits; }
static const char* hos_sdl_error() { return ""; }
static int hos_sdl_desktop_size(int* w, int* h) { *w = 2560, *h = 1440; return 1; }
static void hos_monitor_load() { if (inits != 1) std::abort(); }   // (monitors only after SDL_Init)
static void refresh_monitors() { if (inits != 1) std::abort(); }
static int hos_monitor_main_size(int* w, int* h) { if (inits != 1) std::abort(); *w = 2560, *h = 1440; return 1; }
float hos_screen_ratio;
static int hos_monitor_screen_size(int* w, int* h) { if (inits != 1) std::abort(); *w = 2560, *h = 1440; return 1; }
static int hos_posix_window[4];
static int sdl_ready;
int hos_display_owns_sdl(void) { return sdl_ready; }
#include "cut/display_init.inc"

static int run_case(const char* mode) {
    version = std::string(mode) == "sdl3" ? 3 : 2;
    hos_display_init();
    for (const std::string& h : hints) printf("%s\n", h.c_str());
    return 0;
}

TEST_CASE("the libdecor hint") {
    ScopedEnv e1("SDL_VIDEODRIVER", nullptr), e2("SDL_VIDEO_DRIVER", nullptr), e3("XDG_CURRENT_DESKTOP", nullptr),
        e4("SDL_VIDEO_WAYLAND_PREFER_LIBDECOR", nullptr);
    for (const char* mode : {"sdl2", "sdl3", "headless"}) {
        ScopedEnv h("HOS_HEADLESS", std::string(mode) == "headless" ? "1" : nullptr);
        const SelfRun r = run_self(mode);
        CAPTURE(mode);
        CAPTURE(r.out);
        CHECK(r.status == 0);
        CHECK((r.out.find("\nSDL_VIDEO_WAYLAND_PREFER_LIBDECOR=1\n") != std::string::npos ||
               r.out.rfind("SDL_VIDEO_WAYLAND_PREFER_LIBDECOR=1\n", 0) == 0) == (std::string(mode) == "sdl2"));
        CHECK(r.out.find("late:SDL_VIDEO_WAYLAND_PREFER_LIBDECOR=1") == std::string::npos);
    }
}

LS_SELF_MAIN(run_case)

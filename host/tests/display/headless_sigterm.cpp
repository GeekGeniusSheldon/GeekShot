// Runs headless_sigterm.c, each case a process of its own (hos_sdl_load loads once): headless, no SDL signal handlers
// whichever subsystem starts first; with a window, SDL's stay (its loop reads the quit event).
#include <cstring>
#include "self_run.h"
#include <unistd.h>
extern "C" int fixture_main(int argc, char** argv);
static int run_case(const char* name) {   // ("<sdl> <first>")
    std::string s = name, sdl = s.substr(0, 1), first = s.substr(2);
    char self[] = "sigterm";
    char* argv[] = {self, sdl.data(), first.data(), nullptr};
    return fixture_main(3, argv);
}

TEST_CASE("SDL's handlers, by SDL and by the first subsystem") {
    ScopedEnv hint("SDL_NO_SIGNAL_HANDLERS", nullptr);
    for (const char* sdl : {"3", "2"})
        for (const char* first : {"audio", "gamepad", "video"})
            for (bool headless : {true, false}) {
                if (!strcmp(first, "video") && headless) continue;
                CAPTURE(sdl);
                CAPTURE(first);
                CAPTURE(headless);
                ScopedEnv e("HOS_HEADLESS", headless ? "1" : nullptr);
                const SelfRun r = run_self(std::string(sdl) + " " + first);
                CHECK(r.status == 0);
                CHECK(r.out == (headless ? "no handlers\n" : "handlers\n"));
            }
}
LS_SELF_MAIN(run_case)

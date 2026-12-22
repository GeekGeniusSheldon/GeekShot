// Runs input_background.c's cases, each in a fresh process with its switches (the host caches them), and checks that
// behind another window read_input reads the pads only, gated by Controller in background (#2434).
#include "self_run.h"
#include "source_text.h"
#include "mod_toml.h"
#include <cstring>

extern "C" int input_case(const char* name);

TEST_CASE("scripted parse, routing and Npad states, each case with its switches") {
    for (const char* v : {"HOS_INPUT_SCRIPT", "HOS_INPUT_EXCLUSIVE", "HOS_INPUT_FRAME_CLOCK", "HOS_INPUT_BACKGROUND",
                          "HOS_INPUT_SCRIPT_BACKGROUND", "HOS_INPUT_LIVE", "HOS_HEADLESS", "HOS_WINDOW_NOACTIVATE",
                          "HOS_MOUSE_NATIVE"})
        REQUIRE(!std::getenv(v));   // (HOS_INPUT_* and HOS_MOUSE_* set outside would change the cases)
    const std::string scripted = " foreground script-background script-background-switch headless noactivate exclusive-foreground "
                                 "exclusive-background pads-env pads-menu pads-off frame-hold wall zero empty ";
    const char* cases[] = {"foreground", "script-background", "script-background-switch", "headless", "noactivate",
                           "live-background", "no-script-background", "exclusive-foreground", "exclusive-background", "pads-env",
                           "pads-menu", "pads-off", "frame-hold", "live-frame", "reuse-frame", "wall", "zero", "empty",
                           "hold-toggle", "hold-mouse", "hold-background", "walk-toggle", "hold-taps", "menu-side-buttons",
                           "screen-buttons", "deck-mouse", "deck-motion", "item-choice-motion", "held-input", "sprint-toggle",
                           "stick-directions", "background-stick", "background-stick-exclusive", "touch-buttons",
                           "free-camera", "popout"};
    TempDir tmp;
    for (const std::string c : cases) {
        CAPTURE(c);
        const bool clock = c == "frame-hold" || c == "live-frame" || c == "reuse-frame";
        const std::string live = tmp / (c + ".txt");
        if (c == "live-background" || c == "live-frame") write_file(live, "", 0);
        ScopedEnv script("HOS_INPUT_SCRIPT", c == "background-stick-exclusive" ? "0:RRIGHT/200"
                                             : scripted.find(" " + c + " ") != std::string::npos ? "0:A+LUP/200" : nullptr);
        ScopedEnv exclusive("HOS_INPUT_EXCLUSIVE", c.rfind("exclusive") != std::string::npos || c == "frame-hold" || c == "wall" ||
                                                   c == "zero" || c == "empty" ? "1" : nullptr);
        ScopedEnv frame("HOS_INPUT_FRAME_CLOCK", clock ? "1" : c == "zero" ? "0" : c == "empty" ? "" : nullptr);
        ScopedEnv bg("HOS_INPUT_BACKGROUND", c == "pads-env" ? "1" : c == "pads-off" ? "0" : nullptr);
        ScopedEnv sbg("HOS_INPUT_SCRIPT_BACKGROUND", c == "script-background-switch" ? "1" : nullptr);
        ScopedEnv headless("HOS_HEADLESS", c == "headless" ? "1" : nullptr);
        ScopedEnv noact("HOS_WINDOW_NOACTIVATE", c == "noactivate" ? "1" : nullptr);
        ScopedEnv livef("HOS_INPUT_LIVE", c == "live-background" || c == "live-frame" ? live.c_str() : nullptr);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

static int run_case(const char* name) { return input_case(name); }
LS_SELF_MAIN(run_case)

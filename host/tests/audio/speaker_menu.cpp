// The Insert menu's Speaker layout (Auto, Stereo, 5.1, Mono) reaches the speakers the game is told (host/nn_audio.c
// au_speakers, au_menu_output, the real ones): each case a process of its own (the answer is kept), its options file
// written as the game writes it. And the row's declaration (system/audio, #2434).
#include <cstring>
#include "self_run.h"
#include "mod_toml.h"
#include "src_rules.h"
#include <cstdarg>
using DWORD = unsigned long;
#include "host/options_path.h"
const char* hos_options_file(void) { return std::getenv("AU_INI"); }
#include "host/tests/game_options_stub.h"
static char logged[256];
static void hos_log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(logged, sizeof logged, format, args);
    va_end(args);
}
static void au_lock(void) {}
static void au_unlock(void) {}
static int device_channels, device_asked;
static int au_device_channels(void) { return device_asked++, device_channels; }
#include "cut/audio_speakers.inc"

// (saved audio_output, "-" no file, "missing" no line; the device's channels; the speakers told; whether the device was asked)
struct Case { const char* saved; int device, want, asked; const char* log; };
static const Case cases[] = {
    {"-", 6, 6, 1, "the selected/default output has 6 channels"}, {"-", 2, 2, 1, "the selected/default output has 2 channels"},
    {"0", 8, 6, 1, "the selected/default output has 8 channels"}, {"0", 2, 2, 1, "the selected/default output has 2 channels"},
    {"1", 6, 2, 0, "stereo for the game (the Insert menu's Speaker layout)"}, {"2", 2, 6, 0, "5.1 for the game (the Insert menu's Speaker layout)"},
    {"3", 6, 2, 0, "stereo for the game (the Insert menu's Speaker layout)"}, {"4", 6, 2, 0, "stereo for the game (the Insert menu's Speaker layout)"},
    {"missing", 6, 6, 1, "the selected/default output has 6 channels"}, {"-1", 6, 6, 1, "the selected/default output has 6 channels"}};

static int run_case(const char* name) {
    const Case& c = cases[std::atoi(name)];
    if (std::strcmp(c.saved, "-")) {
        FILE* f = std::fopen(std::getenv("AU_INI"), "w");
        if (!f) return 3;
        std::fprintf(f, "output_res=1\nmicrophone=1\noptions_version=3\n");
        if (std::strcmp(c.saved, "missing")) std::fprintf(f, "audio_output=%s\n", c.saved);
        std::fclose(f);
    }
    device_channels = c.device;
    const int n = au_speakers();
    if (au_speakers() != n) return 4;   // (asked once)
    return n == c.want && device_asked == c.asked && std::strstr(logged, c.log) ? 0 : 1;
}
LS_SELF_MAIN(run_case)

TEST_CASE("Auto follows the device, Stereo and Mono two speakers, 5.1 six") {
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        CAPTURE(cases[i].saved);
        CAPTURE(cases[i].device);
        TempDir dir;
        ScopedEnv ini("AU_INI", (dir / "longshot_options.ini").c_str());
        CHECK(run_self(std::to_string(i)).status == 0);
    }
}

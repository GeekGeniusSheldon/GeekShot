// The host's output size (host/nn_applet.c): output_res as a size, the numbers saved before, a size of the player's own,
// the handheld profile, a run's override, the render-target pool each makes (and the sun's shadow room, issue 2274), what
// the game saves; none chosen, hos_output_default: the game's 2560x1440, the screen's own size below it.
#define _CRT_SECURE_NO_WARNINGS
#include <cstring>
#include "self_run.h"
#include "src_rules.h"
#include <cstdint>
using DWORD = unsigned long;
constexpr int MAX_PATH = 260;
DWORD hos_game_path_a(char* path, int size) { return snprintf(path, size, "./longshot.exe"); }
const char* hos_options_file() { return getenv("LS_OPTIONS"); }
static int hos_options_line(const char* key, char* out, size_t cap) {   // (the run's value, TEST_RUN_OUTPUT_RES, over the file's)
    const size_t len = strlen(key);
    if (!strcmp(key, "output_res") && getenv("TEST_RUN_OUTPUT_RES")) return snprintf(out, cap, "%s", getenv("TEST_RUN_OUTPUT_RES")), 1;
    FILE* f = fopen(hos_options_file(), "r");
    if (!f) return 0;
    char line[80];
    int found = 0;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, key, len) && line[len] == '=') {
            snprintf(out, cap, "%s", line + len + 1);
            out[strcspn(out, "\r\n")] = 0;
            found = 1;
        }
    fclose(f);
    return found;
}
static int start_int(const char* key, int otherwise) {
    char t[80];
    return hos_options_line(key, t, sizeof t) ? atoi(t) : otherwise;
}
#define HOS_SETTING_START(field, otherwise) start_int(#field, otherwise)
void hos_log(const char*, ...) {}
constexpr int SM_CXSCREEN = 0, SM_CYSCREEN = 1;
int GetSystemMetrics(int) { return 0; }   // (no screen known: the game's 2560x1440)
volatile uint64_t hos_wide_out = 0;
#include "host/hos_wide_size.h"
#include "host/shadow_res.h"
extern "C" {
int game_shadow_res_switch(const char* t) { return !t || !*t ? 0 : !strcmp(t, "0") ? -1 : atoi(t); }
uint32_t game_shadow_res_wide(uint32_t w, uint32_t h) {   // (the Shadows mod's answers, tested in its crate)
    static const uint32_t k[][3] = {{3440, 1440, 4512}, {5120, 1440, 5120}, {7680, 2160, 5120}, {5120, 2160, 4496}, {7680, 1440, 5120}, {3840, 1080, 5120}};
    for (auto& r : k) if (r[0] == w && r[1] == h) return r[2];
    return 4096;
}
}
#include "cut/output_resolution.inc"

static int run_case(const std::string& name) {   // "mode w h pool saves"
    int mode;
    unsigned w, h;
    int pool;
    char writes[64];
    if (sscanf(name.c_str(), "%d %u %u %d %63s", &mode, &w, &h, &pool, writes) != 5) return 2;
    int bad = 0;
    auto need = [&](bool ok, int line) { if (!ok) printf("FAIL %d\n", line), bad = 1; };
    need(output_mode() == (mode != 0), __LINE__);
    need(hos_output_size(0) == w && hos_output_size(1) == h, __LINE__);
    const bool sixteen = pool + 84 <= 900;   // (512 MB at least, 900 above 4K; Highest's 4096 sun shadows' 84 MB within 900)
    need(hos_rt_pool_size(305ull << 20) == ((uint64_t)(sixteen ? pool + 84 : pool) << 20), __LINE__);
    if (w == 5120 && h == 1440) {
        need(hos_shadow_res_granted == (sixteen ? 4096u : 0u), __LINE__);
        hos_wide_out = (uint64_t)1440 << 32 | 5120;   // (32:9: 5120, 192 MB more)
        const bool room = pool + 192 <= 900;
        need(hos_rt_pool_size(305ull << 20) == ((uint64_t)(room ? pool + 192 : pool) << 20) && hos_shadow_res_granted == (room ? 5120u : 0u), __LINE__);
        hos_wide_out = (uint64_t)1440 << 32 | 3440;   // (21:9: 4512, 125 MB more)
        need(hos_rt_pool_size(305ull << 20) == ((uint64_t)(pool + 125 <= 900 ? pool + 125 : pool) << 20), __LINE__);
        hos_wide_out = 0;
        need(hos_rt_pool_size(305ull << 20) == ((uint64_t)(sixteen ? pool + 84 : pool) << 20), __LINE__);
    }
    uint32_t sw = 0, sh = 0;
    need(hos_output_parse(writes, &sw, &sh) == (mode != 0), __LINE__);
    if (mode) need(sw == w && sh == h, __LINE__);
    return bad;
}

TEST_CASE("the output size from the options file and the run") {
    const struct { const char* saved; int handheld; const char* run; int mode; unsigned w, h; int pool; const char* saves; } cases[] = {
        {"0", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},   // (the numbers saved before)
        {"1", 0, nullptr, 2, 2560, 1440, 512, "2560x1440"},
        {"2", 0, nullptr, 3, 3840, 2160, 687, "3840x2160"},
        {"3", 0, nullptr, 1, 1920, 1080, 512, "1920x1080"},
        {"4", 0, nullptr, 4, 5120, 1440, 610, "5120x1440"},
        {"5", 0, nullptr, 5, 5120, 2880, 900, "5120x2880"},   // (#1670's 5K)
        {"6", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},
        {"1", 0, "3", 1, 1920, 1080, 512, "1920x1080"},
        {"3", 1, "3", 0, 2560, 1440, 512, "2048x1152"},   // (handheld: the game's own)
        {"4", 1, nullptr, 0, 2560, 1440, 512, "2048x1152"},
        {"2048x1152", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},   // (sizes)
        {"1920x1080", 0, nullptr, 1, 1920, 1080, 512, "1920x1080"},
        {"3840x2160", 0, nullptr, 3, 3840, 2160, 687, "3840x2160"},
        {"5120X1440", 0, nullptr, 4, 5120, 1440, 610, "5120x1440"},
        {"5120x2880", 0, nullptr, 5, 5120, 2880, 900, "5120x2880"},
        {"3440x1440", 0, nullptr, 6, 3440, 1440, 512, "3440x1440"},   // (the player's own)
        {"1366x768", 0, nullptr, 6, 1360, 768, 512, "1360x768"},   // (a multiple of 8, down)
        {"5120x2160", 0, nullptr, 6, 5120, 2160, 900, "5120x2160"},
        {"0", 0, "5120x2880", 5, 5120, 2880, 900, "5120x2880"},
        {"2560x1080", 0, nullptr, 6, 2560, 1080, 512, "2560x1080"},
        {"2560x1600", 0, nullptr, 6, 2560, 1600, 512, "2560x1600"},
        {"320x200", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},   // (out of range: the game's own)
        {"9999x9999", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},
        {"7680x4320", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},   // (more than 7680x2160's pixels)
        {"6144x2560", 0, nullptr, 6, 6144, 2560, 900, "6144x2560"},
        {"7680x2160", 0, nullptr, 6, 7680, 2160, 900, "7680x2160"},
        {"640x4320", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},   // (narrower than 5:4)
        {"5760x1080", 0, nullptr, 6, 5760, 1080, 515, "5760x1080"},
        {"7680x1440", 0, nullptr, 6, 7680, 1440, 900, "7680x1440"},
        {"7688x1440", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},   // (wider than 48:9)
        {"3840 x 2160", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},   // (not a size)
        {"abc", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},
        {"5120x2880", 1, nullptr, 0, 2560, 1440, 512, "2048x1152"},
        {nullptr, 0, nullptr, 2, 2560, 1440, 512, "2560x1440"},   // (none chosen: the game's 2560x1440)
        {nullptr, 1, nullptr, 0, 2560, 1440, 512, "2048x1152"},
        {nullptr, 0, "2048x1152", 0, 2560, 1440, 512, "2048x1152"}};
    TempDir t;
    const std::string ini = t / "longshot_options.ini";
    ScopedEnv opts("LS_OPTIONS", ini.c_str()), handheld("HOS_HANDHELD", nullptr), pool("HOS_RT_POOL_MB", nullptr), shadow("HOS_SHADOW_RES", nullptr);
    for (const auto& c : cases) {
        CAPTURE(c.saved ? c.saved : "(none)");
        CAPTURE(c.run ? c.run : "(none)");
        const std::string text = (c.saved ? std::string("output_res=") + c.saved + "\n" : "") + "handheld_profile=" + std::to_string(c.handheld) + "\n";
        write_file(ini, text.data(), text.size());
        ScopedEnv run("TEST_RUN_OUTPUT_RES", c.run);
        char args[96];
        snprintf(args, sizeof args, "%d %u %u %d %s", c.mode, c.w, c.h, c.pool, c.saves);
        const SelfRun r = run_self(args);
        CHECK(r.status == 0);
        CHECK(r.out == "");
    }
}

TEST_CASE("none chosen: the game's 2560x1440, or the screen's own size where that has fewer pixels") {
    const unsigned cases[][4] = {{1280, 800, 1280, 800}, {1920, 1080, 1920, 1080}, {1366, 768, 1360, 768}, {1920, 1200, 1920, 1200},
                                 {2560, 1080, 2560, 1080}, {2048, 1152, 2048, 1152}, {2560, 1440, 2560, 1440},
                                 {3840, 2160, 2560, 1440}, {3440, 1440, 2560, 1440}, {0, 0, 2560, 1440}, {800, 1280, 2560, 1440}};
    for (const auto& c : cases) {
        uint32_t w = 1, h = 1;
        hos_output_default(c[0], c[1], &w, &h);
        CAPTURE(c[0]);
        CAPTURE(c[1]);
        CHECK(w == c[2]);
        CHECK(h == c[3]);
    }
}

TEST_CASE("only a headset's picture is narrower than 5:4 (hos_wide_shown, the widescreen mod's Picture::for_screen's twin)") {
    // (a 2560x1440 output, the Aspect ratio at the screen's shape: an eye's 0.9 and a square screen are the game's 16:9 for a
    // screen and their own shape for a headset, at the output's height; 0.5 is kept at 3:4; a 1.1 screen is 5:4 for a screen,
    // its own for a headset; 4:3 and 21:9 the same for both)
    const struct { int sw, sh, headset; unsigned w, h; } cases[] = {
        {1296, 1440, 0, 2560, 1440}, {1296, 1440, 1, 1296, 1440}, {1440, 1440, 0, 2560, 1440}, {1440, 1440, 1, 1440, 1440},
        {720, 1440, 1, 1080, 1440},  {1584, 1440, 0, 1800, 1440}, {1584, 1440, 1, 1584, 1440}, {1920, 1440, 0, 1920, 1440},
        {1920, 1440, 1, 1920, 1440}, {3440, 1440, 0, 3440, 1440}, {3440, 1440, 1, 3440, 1440}};
    for (const auto& c : cases) {
        unsigned w = 1, h = 1;
        hos_wide_shown(2560, 1440, 1, c.headset, c.sw, c.sh, 5120.0 * 2160.0, &w, &h);
        CAPTURE(c.sw);
        CAPTURE(c.headset);
        CHECK(w == c.w);
        CHECK(h == c.h);
    }
}

TEST_CASE("the renderer is told the picture made where an output is chosen, and for a headset with the game's own") {
    // (hos_wide_reported: none made, the game's own output for a screen: worked out from the screen; an output chosen, or a
    // headset's 1296x1440 eye with the game's own output on a 16:9 monitor: the picture made, not 2048x1152)
    CHECK(!hos_wide_reported(0, 0, 1296, 1440));
    CHECK(hos_wide_reported(1, 0, 3440, 1440));
    CHECK(hos_wide_reported(0, 1, 1296, 1440));
    CHECK(hos_wide_reported(1, 1, 1296, 1440));
    CHECK(!hos_wide_reported(1, 1, 0, 0));
    CHECK(!hos_wide_reported(0, 1, 0, 0));
}

LS_SELF_MAIN(run_case)

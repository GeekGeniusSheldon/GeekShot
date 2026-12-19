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
    const bool sixteen = pool + 84 <= 900;   // (512 MB at least, scaled past 4K; Highest's 4096 sun shadows' 84 MB within 900)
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
        {"5", 0, nullptr, 5, 5120, 2880, 1220, "5120x2880"},   // (#1670's 5K, #4278: scaled past 900 MB)
        {"6", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},
        {"1", 0, "3", 1, 1920, 1080, 512, "1920x1080"},
        {"3", 1, "3", 0, 2560, 1440, 512, "2048x1152"},   // (handheld: the game's own)
        {"4", 1, nullptr, 0, 2560, 1440, 512, "2048x1152"},
        {"2048x1152", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},   // (sizes)
        {"1920x1080", 0, nullptr, 1, 1920, 1080, 512, "1920x1080"},
        {"3840x2160", 0, nullptr, 3, 3840, 2160, 687, "3840x2160"},
        {"5120X1440", 0, nullptr, 4, 5120, 1440, 610, "5120x1440"},
        {"5120x2880", 0, nullptr, 5, 5120, 2880, 1220, "5120x2880"},
        {"3440x1440", 0, nullptr, 6, 3440, 1440, 512, "3440x1440"},   // (the player's own)
        {"1366x768", 0, nullptr, 6, 1360, 768, 512, "1360x768"},   // (a multiple of 8, down)
        {"5120x2160", 0, nullptr, 6, 5120, 2160, 915, "5120x2160"},
        {"0", 0, "5120x2880", 5, 5120, 2880, 1220, "5120x2880"},
        {"2560x1080", 0, nullptr, 6, 2560, 1080, 512, "2560x1080"},
        {"2560x1600", 0, nullptr, 6, 2560, 1600, 512, "2560x1600"},
        {"320x200", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},   // (out of range: the game's own)
        {"9999x9999", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},
        {"7680x4320", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},   // (more than 7680x2160's pixels)
        {"6144x2560", 0, nullptr, 6, 6144, 2560, 1302, "6144x2560"},
        {"7680x2160", 0, nullptr, 6, 7680, 2160, 1373, "7680x2160"},
        {"640x4320", 0, nullptr, 0, 2560, 1440, 512, "2048x1152"},   // (narrower than 5:4)
        {"5760x1080", 0, nullptr, 6, 5760, 1080, 515, "5760x1080"},
        {"7680x1440", 0, nullptr, 6, 7680, 1440, 915, "7680x1440"},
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

/* host/hos_wide_size.h's functions as the C calls them: game/crates/wide-size's C ABI, the one copy of the picture's
   size the host's start, the renderer and the Insert menu share (its own tests check the sizes themselves). */
TEST_CASE("the picture's size from C: the crate's exports") {
    struct Shown { unsigned ow, oh; int ultrawide; unsigned sw, sh; double max; unsigned w, h; };
    const Shown cases[] = {
        {1920, 1080, 1, 3440, 1440, 0.0, 2584, 1080},      // (2580 exactly, half way between two multiples of 8: up)
        {1920, 1080, 0, 3440, 1440, 0.0, 1920, 1080},      // (the game's 16:9)
        {2560, 1440, 1, 1920, 1080, 0.0, 2560, 1440},      // (a 16:9 screen)
        {3840, 2160, 1, 5120, 1440, 0.0, 6256, 1760},      // (32:9 kept to 5120 x 2160's pixels)
        {2560, 1440, 1, 7680, 1440, 0.0, 7680, 1440},      // (48:9: a step of 24 rows)
        {3840, 2160, 1, 7680, 1440, 8294400.0, 6528, 1224},// (HOS_WIDE_MAX_PX at 3840 x 2160's)
        {7680, 2160, 0, 0, 0, 0.0, 7680, 2160},            // (a native 32:9 output kept)
        {7680, 2160, 0, 0, 0, 8294400.0, 5400, 1520},      // (HOS_WIDE_MAX_PX caps it too)
        {2560, 1600, 0, 0, 0, 0.0, 2560, 1600},            // (16:10: its own)
    };
    for (const auto& c : cases) {
        unsigned w = 1, h = 1;
        hos_wide_shown(c.ow, c.oh, c.ultrawide, 0, c.sw, c.sh, c.max, &w, &h);
        CAPTURE(c.ow);
        CAPTURE(c.oh);
        CAPTURE(c.sw);
        CAPTURE(c.max);
        CHECK(w == c.w);
        CHECK(h == c.h);
    }
    CHECK(hos_output_size_valid(7680, 2160) == 1);
    CHECK(hos_output_size_valid(7680, 4320) == 0);
    CHECK(hos_output_size_valid(1000, 900) == 0);
    uint32_t num = 9, den = 9;
    CHECK(hos_wide_ratio_parse("21:9", &num, &den) == 1);
    CHECK((num == 7 && den == 3));
    CHECK(hos_wide_ratio_parse("2.3889", &num, &den) == 1);
    CHECK((num == 23889 && den == 10000));
    CHECK(hos_wide_ratio_parse("junk", &num, &den) == 0);
    CHECK((num == 0 && den == 0));
    CHECK(hos_wide_ratio_parse(nullptr, &num, &den) == 0);
    CHECK(hos_wide_ratio_parse("24e-1", &num, &den) == 1);
    CHECK((num == 12 && den == 5));
    /* (HOS_WIDE_MAX_PX as the start reads it: a hexadecimal number is none, where atof read 8388608) */
    CHECK(hos_wide_max_parse("8294400") == 8294400.0);
    CHECK(hos_wide_max_parse("0x800000") == 0.0);
    CHECK(hos_wide_max_parse("1e99") == 7680.0 * 2160.0);
    CHECK(hos_wide_max_parse(nullptr) == 0.0);
}

TEST_CASE("only a headset's picture is narrower than 5:4 (hos_wide_shown: game/crates/wide-size's picture with headset)") {
    // (a 2560x1440 output, the Aspect ratio at the screen's shape: an eye's 0.9 and a square screen are the game's 16:9 for a
    // screen and their own shape for a headset, at the output's height; 0.5 is kept at 3:4; a 1.1 screen is 5:4 for a screen,
    // its own for a headset; 4:3 and 21:9 the same for both)
    const struct { unsigned sw, sh; int headset; unsigned w, h; } cases[] = {
        {1296, 1440, 0, 2560, 1440}, {1296, 1440, 1, 1296, 1440}, {1440, 1440, 0, 2560, 1440}, {1440, 1440, 1, 1440, 1440},
        {720, 1440, 1, 1080, 1440},  {1584, 1440, 0, 1800, 1440}, {1584, 1440, 1, 1584, 1440}, {1920, 1440, 0, 1920, 1440},
        {1920, 1440, 1, 1920, 1440}, {3440, 1440, 0, 3440, 1440}, {3440, 1440, 1, 3440, 1440}};
    for (const auto& c : cases) {
        unsigned w = 1, h = 1;
        hos_wide_shown(2560, 1440, 1, c.headset, c.sw, c.sh, 0.0, &w, &h);   /* (0: HOS_WIDE_MAX_PX not set) */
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
    // (hos_wide_eye: only a headset's shape narrower than 5:4 takes the game's own size; 21:9 and 5:4 keep its 16:9)
    CHECK(hos_wide_eye(1, 1296, 1440));
    CHECK(hos_wide_eye(1, 1584, 1440));
    CHECK(!hos_wide_eye(1, 1800, 1440));
    CHECK(!hos_wide_eye(1, 3440, 1440));
    CHECK(!hos_wide_eye(0, 1296, 1440));
    CHECK(!hos_wide_eye(1, 0, 0));
    // (hos_wide_keeps_16_9: the game's own size on a 21:9 screen keeps its 16:9; the Handheld profile takes the shape,
    // as v4.1.0 drew it, and so does a size chosen or a headset's eye; no shape asked for: nothing to keep)
    CHECK(hos_wide_keeps_16_9(0, 0, 0, 3440, 1440));
    CHECK(!hos_wide_keeps_16_9(0, 1, 0, 3440, 1440));
    CHECK(!hos_wide_keeps_16_9(0, 1, 0, 1280, 800));
    CHECK(!hos_wide_keeps_16_9(1, 0, 0, 3440, 1440));
    CHECK(!hos_wide_keeps_16_9(0, 0, 1, 1296, 1440));
    CHECK(hos_wide_keeps_16_9(0, 0, 1, 3440, 1440));
    CHECK(!hos_wide_keeps_16_9(0, 0, 0, 0, 0));
    // (hos_wide_start_shape: the renderer's shape is the start's. HOS_ASPECT's whatever the Aspect ratio says, so a
    // headset at a 1296 x 1440 display with HOS_ASPECT=21:9 keeps the game's own 16:9, as the start does; else the
    // screen's where the Aspect ratio follows it)
    {
        unsigned w = 9, h = 9;
        CHECK(hos_wide_start_shape("21:9", 1, 1296, 1440, &w, &h) == 1);
        CHECK(w == 7u);
        CHECK(h == 3u);
        CHECK(!hos_wide_eye(1, w, h));
        CHECK(hos_wide_start_shape("0.9", 0, 3440, 1440, &w, &h) == 1);
        CHECK(w == 9u);
        CHECK(h == 10u);
        CHECK(hos_wide_eye(1, w, h));
        CHECK(hos_wide_start_shape("0", 1, 3440, 1440, &w, &h) == 0);
        CHECK(w == 0u);
        CHECK(h == 0u);
        CHECK(hos_wide_start_shape(nullptr, 1, 1296, 1440, &w, &h) == 1);
        CHECK(w == 1296u);
        CHECK(h == 1440u);
        CHECK(hos_wide_start_shape(nullptr, 0, 1296, 1440, &w, &h) == 0);
        CHECK(w == 0u);
        CHECK(hos_wide_start_shape(nullptr, 1, 0, 0, &w, &h) == 0);
        // (a shape's sides past an int, whole (BeanBot F20): 2.147483649 is 2147483649 / 10^9; 4294967295:1 the
        // widest a shape is, held to 48:9 as the start holds it: the picture of a 48:9 screen)
        CHECK(hos_wide_start_shape("2.147483649", 1, 0, 0, &w, &h) == 1);
        CHECK(w == 2147483649u);
        CHECK(h == 1000000000u);
        CHECK(hos_wide_start_shape_of(1, 4294967295u, 1u, 0, 0, 0, &w, &h) == 1);
        CHECK(w == 4294967295u);
        CHECK(h == 1u);
        {
            unsigned ww = 0, wh = 0, sw48 = 0, sh48 = 0;
            hos_wide_shown(1920, 1080, 1, 0, w, h, 0.0, &ww, &wh);
            hos_wide_shown(1920, 1080, 1, 0, 7680, 1440, 0.0, &sw48, &sh48);
            CHECK(ww == sw48);
            CHECK(wh == sh48);
            CHECK(ww > 1920u);
        }
        CHECK(hos_wide_start_shape_of(1, 0, 0, 1, 3440, 1440, &w, &h) == 0);
        // (HOS_ASPECT=16:9 with the Aspect ratio at a 21:9 monitor's shape: the start's 16:9, not the monitor's)
        unsigned pw = 0, ph = 0;
        CHECK(hos_wide_start_shape("16:9", 1, 3440, 1440, &w, &h) == 1);
        hos_wide_shown(1920, 1080, 1, 0, w, h, 0.0, &pw, &ph);
        CHECK(pw == 1920u);
        CHECK(ph == 1080u);
    }
}

LS_SELF_MAIN(run_case)

// UI's confirm and back on a controller are the buttons the Switch's A and B are bound to (vk_ui_keys.h), and held keys
// repeat; the Menu shortcut row and where the window and the hosted page take keys.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include "mod_toml.h"
#include <regex>
#include "gpu/vk/vk_ui_keys.h"
#include <cctype>
#include <initializer_list>
#include <cerrno>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif
#define NEED(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using namespace mkwvk::ui_keys;
static void expect(int a, int b, int confirm, int back, int line) {
    int c = -9, k = -9;
    confirm_back(a, b, &c, &k);
    if (c != confirm || k != back) {
        std::fprintf(stderr, "FAIL:%d A at %d, B at %d: confirm %d back %d, wanted %d and %d\n", line, a, b, c, k, confirm, back);
        std::exit(1);
    }
}
static int fixture_main(int argc, char** argv) {
    (void)argc, (void)argv;
    expect(kEast, kSouth, kEast, kSouth, __LINE__);    // (Nintendo, the default: A right, B bottom)
    expect(kSouth, kEast, kSouth, kEast, __LINE__);    // (Xbox / PC)
    expect(kWest, kNorth, kWest, kNorth, __LINE__);    // (bound by hand elsewhere on the face)
    expect(-1, -1, kSouth, kEast, __LINE__);           // (none: the bottom confirms, the right goes back)
    expect(9, 10, kSouth, kEast, __LINE__);            // (shoulders: the menu's own tabs, not usable)
    expect(kEast, -1, kEast, kSouth, __LINE__);        // (A usable alone: B the other of the two)
    expect(-1, kSouth, kSouth, kEast, __LINE__);       // (B on the default confirm: moved off it)
    expect(kNorth, kNorth, kNorth, kEast, __LINE__);   // (both on one button: B moved off it)
    for (int a = -1; a < 12; a++)
        for (int b = -1; b < 12; b++) {
            int c, k;
            confirm_back(a, b, &c, &k);
            NEED(c >= kSouth && c <= kNorth && k >= kSouth && k <= kNorth && c != k);
        }
    {
        const uint32_t cross = 1u << kSouth, circle = 1u << kEast;
        NEED(menu_face_presses(cross, kSouth, kEast, true) == cross);
        NEED(menu_face_presses(circle, kSouth, kEast, true) == circle);
        NEED(menu_face_presses(cross | circle, kSouth, kEast, true) == circle);
        NEED(menu_face_presses(cross | circle, kSouth, kEast, false) == (cross | circle));
    }
    {
        int overrides = 0;
        auto packed = [&] { ++overrides; return (4 << 13) | (1 << 12) | (kNorth << 8) | (kSouth << 4) | kEast; };
        auto nintendo = [](int b) { return b ? kSouth : kEast; };
        const auto insert = face_buttons(insert_face_route(true, true, false), packed, nintendo);
        NEED(insert.confirm == kSouth && insert.back == kEast && insert.compact == kNorth &&
              insert.face == 3 && insert.custom);
        const auto debug = face_buttons(insert_face_route(false, true, false), packed, nintendo);
        const auto placed = face_buttons(insert_face_route(false, false, false), packed, nintendo);
        const auto popout = face_buttons(insert_face_route(true, true, true), packed, nintendo);
        for (const auto& shared : {debug, placed, popout}) {
            NEED(shared.confirm == kEast && shared.back == kSouth && shared.compact == -1 &&
                  shared.face == -1 && !shared.custom);
        }
        NEED(overrides == 1);
    }
    {   // (a held key repeats: after 0.35 s, 12 a second, 30 a second once held 1.5 s)
        HeldRepeats r;
        const int64_t ms = 1000000;
        NEED(!r.tick(true, true, 1000 * ms) && !r.tick(false, true, 1349 * ms) && r.tick(false, true, 1350 * ms));
        NEED(!r.tick(false, true, 1432 * ms) && r.tick(false, true, 1433 * ms));
        NEED(r.tick(false, true, 2600 * ms) && !r.tick(false, true, 2632 * ms) && r.tick(false, true, 2633 * ms));
        NEED(!r.tick(false, false, 2700 * ms) && !r.tick(false, true, 4000 * ms));   // (let go; held with no press taken)
        NEED(!r.tick(true, false, 5000 * ms) && !r.tick(false, true, 6000 * ms));    // (tapped between two presents)
    }
    return 0;
}

static int run_case(const char* name) {
    char exe[] = "x";
    std::string n = name;
    char* argv[] = {exe, n.data(), nullptr};
    return fixture_main(n == "-" ? 1 : 2, argv);
}

TEST_CASE("A and B confirm and go back; held keys repeat") {
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; };
    const Case cases[] = {
        {"-", {}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        std::vector<std::unique_ptr<ScopedEnv>> env;
        for (auto& [k, v] : c.env) {
            CAPTURE(k);
            env.push_back(std::make_unique<ScopedEnv>(k, v));
        }
        const SelfRun r = run_self(c.name);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

TEST_CASE("the Open menu keybind and Esc's row, an older file's choices moved to them, held keys repeat, presses by their moment") {
    const std::string mods = read_repo_file("game/mods/interface/mod.toml");
    const std::string row = mod_setting(mods, "menu_shortcut");
    CHECK(toml_line(row, "type") == "\"keybind\"");
    CHECK(toml_line(row, "default") == "\"Insert\"");
    CHECK(toml_line(row, "pad") == "\"home\"");
    CHECK(toml_line(row, "presetExempt") == "true");
    CHECK(src_has(toml_line(row, "place"), "tab = \"controls_page\""));
    const std::string esc = mod_setting(mods, "menu_esc");
    CHECK(toml_line(esc, "default") == "true");
    const std::string store = read_repo_file("game/crates/longshot-game/src/options_store.rs");
    CHECK(src_has(store, "(\"menu_shortcut\", &[\"Insert or F1\", \"F1 only\", \"Insert, F1 or Esc\"]),"));
    CHECK(src_has(store, "if version.is_none_or(|v| v < 5) && old.menu == Some(0) {"));
    CHECK(std::regex_search(read_repo_file("gpu/vk/vk_ui.cpp"), std::regex(R"(take_keys\(in, keys\);\s*repeat_keys\(in, keys, front, now\);)")));
    CHECK(src_has(read_repo_file("host/display.c"), "if (first && (counts || way_out)) hos_vk_note_key_press((unsigned)wp);"));
    CHECK(src_has(read_repo_file("host/display.c"), "const int way_out = wp == VK_F1 || (int)wp == HOS_SETTING(menu_shortcut, VK_INSERT);"));
}

LS_SELF_MAIN(run_case)

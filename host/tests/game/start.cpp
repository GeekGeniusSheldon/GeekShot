// The game's side of play: it refuses a start without the builder's channel, in both starts, before the folder is laid
// out; the user folder, save folder and settings file are the builder's (its hello's); the profile's saves path.
#include "src_rules.h"
#include <regex>
#include "host/longshot_profile.h"

TEST_CASE("the profile's saves folder") {
    char saves[64];
    CHECK((longshot_profile_saves("/p/ann", '/', saves, sizeof saves) && !strcmp(saves, "/p/ann/saves")));
    CHECK((longshot_profile_saves("C:\\P\\", '\\', saves, sizeof saves) && !strcmp(saves, "C:\\P\\saves")));
    CHECK((!longshot_profile_saves(NULL, '/', saves, sizeof saves) && !longshot_profile_saves("", '/', saves, sizeof saves)));
    CHECK(!longshot_profile_saves("/a/long/profile", '/', saves, 12));
    CHECK((longshot_profile_saves("/a", '/', saves, 9) && !longshot_profile_saves("/a", '/', saves, 8)));
}

TEST_CASE("only the builder starts the game, and chooses its folders") {
    const std::string main_c = read_repo_file("host/hos_main.c");
    src_has_all(src_block(main_c, "static int started_by_builder(void) {"), {"bc_claim() == 1", "Longshot.exe"});
    const std::string call = "\n    if (!started_by_builder()) return 1;";
    REQUIRE(src_count(main_c, call) == 2);
    const size_t win = src_at(main_c, "if (!narrow_paths_ok(argc, argv)) return 1;"), first = main_c.find(call, win);
    CHECK(first < main_c.find("hos_game_layout();", win));
    const size_t linux_main = main_c.rfind("int main(int argc, char **argv) {"), second = main_c.find(call, linux_main);
    CHECK((second != std::string::npos && second < main_c.find("hos_game_layout();", linux_main)));
    const std::string nn_fs = read_repo_file("host/nn_fs.c"), choose = src_block(nn_fs, "int hos_save_dir_choose(void) {");
    src_has_all(choose, {"game_builder_said(\"saves\"", "game_builder_said(\"saves_refused\""});
    src_lacks(choose, {"LONGSHOT_PROFILE"});
    const std::string options = read_repo_file("host/options_path.c");
    src_lacks(options.substr(options.find("*/")), {"LONGSHOT_PROFILE"});   // (after its first comment)
    const std::string profile_h = read_repo_file("host/longshot_profile.h");
    const std::string crate = read_repo_file("builder/crates/launcher-profile/src/lib.rs");
    for (auto [c, rust] : {std::pair{"LONGSHOT_PROFILE", "SWITCH"}, {"LONGSHOT_PROFILE_SAVES", "SAVES"}}) {
        std::smatch m;
        REQUIRE(std::regex_search(profile_h, m, std::regex(std::string("#define ") + c + " \"([^\"]+)\"")));
        CHECK(src_has(crate, std::string("pub const ") + rust + ": &str = \"" + m[1].str() + "\";"));
    }
}

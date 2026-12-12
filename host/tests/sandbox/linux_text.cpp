// The Linux sandbox's wiring: the game side told whether a player's script may start (files and the network both, and the
// local services out of reach), its own reading of HOS_SANDBOX the host's; the sandbox before SDL's first thread, after the
// settings; the builder confines the files, the game never; its switches only from the real environment.
#include "sandbox_text.h"
#include <set>

TEST_CASE("the game side told; HOS_SANDBOX read alike") {
    const std::string main = read_repo_file("host/hos_main.c"), linux = read_repo_file("host/sandbox_linux.c");
    const char* told = "game_set_confined(hos_sandbox_lets_scripts());";
    src_has_all(main, {told, "game_set_held_why(hos_sandbox_held_why());"});
    src_has_all(linux, {"lets_scripts = sbx_lets_scripts(fs, net, abi, hidden)",
                        "const char *hos_sandbox_held_why(void) { return lets_scripts ? \"\" : held_why; }"});
    src_has_all(read_repo_file("host/sandbox_windows.c"),
                {"const char *hos_sandbox_held_why(void) {", "int hos_sandbox_lets_scripts(void) { return confined && network_closed; }"});
    src_in_order(span(main, "    hos_log(\"run_id: %s\", hos_report_run_id());", "    void hos_control_start(const char *version);"),
                 {"hos_sandbox_log();", told});
    src_in_order(main, {told, "    game_init();"});
    std::set<std::string> host_on, game_on;
    const std::string mode = repo_block("host/sandbox_plan.h", "static inline int sbx_mode_of(const char *v) {");
    const std::regex h(R"re(!strcmp\(low, "([a-z0-9]+)"\))re"), g(R"re("([a-z0-9]+)")re");
    for (std::sregex_iterator m(mode.begin(), mode.end(), h), e; m != e; ++m) host_on.insert((*m)[1]);
    const std::string confined = repo_block("game/crates/longshot-game/src/runtime.rs", "fn confined() -> bool {");
    const std::string words = span(confined, "HOS_SANDBOX", "eq_ignore_ascii_case");
    for (std::sregex_iterator m(words.begin(), words.end(), g), e; m != e; ++m) game_on.insert((*m)[1]);
    CHECK(host_on == std::set<std::string>{"1", "on", "true", "yes", "strict"});
    CHECK(game_on == host_on);
    src_has_all(confined, {"eq_ignore_ascii_case"});
    src_lacks(confined, {"trim"});
}

TEST_CASE("the order in main(), and the builder's part") {
    const std::string main = read_repo_file("host/hos_main.c");
    const std::string lm = main.substr(main.rfind("int main(int argc, char **argv) {"));
    src_lacks(main, {"hos_broker_main", "--broker", "load_longshot_env"});
    src_in_order(lm, {"user_dir_early();", "hos_sandbox_start(argc, argv) < 0"});
    src_in_order(lm, {"hos_options_choose();", "hos_sandbox_start(argc, argv) < 0"});
    src_in_order(lm, {"hos_sandbox_start(argc, argv) < 0", "hos_display_init();"});
    src_in_order(lm, {"hos_sandbox_start(argc, argv) < 0", "CreateThread("});
    const std::string own = read_repo_file("builder/crates/build-core/src/env_own.rs");
    for (const char* n : {"HOS_SANDBOX", "LONGSHOT_BUILDER_PIPES", "LONGSHOT_PADS_FD", "LONGSHOT_FILES_FD", "LONGSHOT_CRASH_BLOCK"})
        CHECK(src_has(own, std::string("\"") + n + "\","));
    const std::string linux = read_repo_file("host/sandbox_linux.c");
    src_lacks(linux + read_repo_file("builder/crates/build-core/src/sandbox_linux.rs"), {"LONGSHOT_SANDBOX_BY_BUILDER", "LONGSHOT_SANDBOX_PRIVATE"});
    src_lacks(linux, {"landlock_add_rule", "landlock_restrict_self", "unshare("});
    CHECK(at(linux, "confined_by_builder()") < linux.rfind("return builder_confined(mode, plan.abi, game, fs);"));
    CHECK(!std::filesystem::exists(repo_path("host/sandbox_private.h")));
}

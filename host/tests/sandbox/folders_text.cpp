// The confined game is granted the folders it writes and reads (docs/dev/reference/sandbox.md): every folder host/nn_fs.c
// and host/input_movie.c write in the user folder (#607's save-work/ among them) is one of files_rules' USER_SUBDIRS,
// served written by both sandboxes and in the docs' table; a launcher profile's parts are the loader's and the sandbox's.
#include "sandbox_text.h"
#include <set>

static std::set<std::string> all(const std::string& text, const std::string& re, int group = 1) {
    std::set<std::string> out;
    const std::regex r(re);
    for (std::sregex_iterator m(text.begin(), text.end(), r), end; m != end; ++m) out.insert((*m)[group]);
    return out;
}

TEST_CASE("the user folder's written folders are granted on both systems") {
    const std::string fs = read_repo_file("host/nn_fs.c");
    std::set<std::string> folders, saves;
    const std::regex mk(R"re(snprintf\(\s*\w+\s*,[^;]*?"%s\\\\([A-Za-z0-9_.-]+)[^"]*"\s*,\s*(hos_user_dir\b|hos_saves_root\(\)))re");
    for (std::sregex_iterator m(fs.begin(), fs.end(), mk), end; m != end; ++m) {
        folders.insert((*m)[1]);
        if ((*m)[2] != "hos_user_dir") saves.insert((*m)[1]);
    }
    for (auto& f : all(fs, R"re(\buser_mount\(\s*[^,;]+,\s*"([A-Za-z0-9_.-]+)"\s*\))re")) folders.insert(f);
    for (const char* f : {"save", "save-work", "cache", "temp"}) CHECK(folders.count(f));
    const auto rec = all(read_repo_file("host/input_movie.c"), R"re("%s/([A-Za-z0-9_.-]+)"\s*,\s*hos_user_dir\b)re");
    CHECK(rec.count("recordings"));
    folders.insert(rec.begin(), rec.end());
    CHECK(saves == std::set<std::string>{"save", "save-work"});
    const std::string rules = read_repo_file("builder/crates/build-core/src/files_rules.rs");
    std::smatch m;
    REQUIRE(std::regex_search(rules, m, std::regex(R"(pub const USER_SUBDIRS: \[&str; \d+\] =\s*\[([^\]]*)\])")));
    const auto listed = all(m[1].str(), R"re("([^"]+)")re");
    const std::string docs = read_repo_file("docs/dev/reference/sandbox.md");
    const std::string files = span(docs, "\n### Files\n", "\n#");
    std::string row;
    for (size_t a = files.find("\n|"); a != std::string::npos; a = files.find("\n|", a + 1)) {
        const std::string line = files.substr(a + 1, files.find('\n', a + 1) - a - 1);
        if (src_has(line, "USER_SUBDIRS")) { row = line; break; }
    }
    for (const auto& f : folders) {
        CAPTURE(f);
        CHECK(listed.count(f));
        CHECK(src_has(row, "`" + f + "/`"));
    }
    const std::string linux = read_repo_file("builder/crates/build-core/src/sandbox_linux.rs");
    const std::string plan = read_repo_file("builder/crates/build-core/src/sandbox_windows/plan.rs");
    const std::string win = plan + read_repo_file("builder/crates/build-core/src/sandbox_windows/gather.rs");
    CHECK(src_has(linux, "pub use crate::files_rules::{GAME_SUBDIRS, USER_SUBDIRS};"));
    CHECK(src_has(plan, "pub use crate::files_rules::{GAME_SUBDIRS, USER_SUBDIRS};"));
    CHECK(std::regex_search(linux, std::regex(R"(for sub in crate::files_rules::user_subdirs\(i\.modpack\.is_some\(\)\) \{\s*root\(Some\(&u\.join\(sub\)\), Access::Write,)")));
    CHECK(std::regex_search(plan, std::regex(R"(for sub in crate::files_rules::user_subdirs\(i\.modpack\.is_some\(\)\) \{\s*p\.add_in\(i, user\.as_deref\(\), sub, Access::Write, true,)")));
    src_has_all(rules, {"USER_SUBDIRS.into_iter()", "!pack || !matches!(*sub, \"save\" | \"save-work\" | \"modstore\")"});
    std::set<std::string> want = saves;   // (a profile's saves/: save/, save-work/ and the mods' modstore/)
    want.insert("modstore");
    CHECK(src_has(read_repo_file("game/crates/longshot-game/src/runtime.rs"), "saves.join(\"modstore\")"));
    CHECK(all(linux, R"re(root\(Some\(&s\.join\("([^"]+)"\)\), Access::Write,)re") == want);
    CHECK(all(plan, R"re(p\.add_in\(\s*i,\s*saves\.as_deref\(\),\s*"([^"]+)",\s*Access::Write,\s*true,)re") == want);
    for (const char* n : {"SWITCH_DIRS", "SWITCH_FILES", "SHADER_CACHE", "USER_FILES"}) {   // (one list a kind, both systems)
        CAPTURE(n);
        CHECK(src_has(rules, std::string("pub const ") + n));
        CHECK(src_has(linux, std::string("files_rules::") + n));
        CHECK(src_has(win, std::string("files_rules::") + n));
    }
    CHECK(!src_has(span(rules, "pub const USER_FILES", ";"), "\"language.txt\""));
}

TEST_CASE("a launcher profile's parts: the loader's, the sandbox's, chosen before it") {
    const std::string consts = read_repo_file("game/crates/profile-mods/src/lib.rs") + read_repo_file("builder/crates/launcher-profile/src/lib.rs");
    src_has_all(consts, {"pub const FILE: &str = \"profile.json\";", "pub const TRUST: &str = \"trust.json\";", "pub const MODS: &str = \"mods\";",
                         "pub const SETTINGS: &str = \"settings.toml\";", "pub const SETTINGS_OLD: &str = \"settings.ini\";",
                         "pub const SAVES: &str = \"saves\";"});
    const std::string linux = read_repo_file("builder/crates/build-core/src/sandbox_linux.rs");
    const std::string win = read_repo_file("builder/crates/build-core/src/sandbox_windows/gather.rs");
    for (const char* part : {"profile.json", "trust.json", "mods"}) {
        CHECK(src_has(linux, std::string("part(\"") + part + "\")"));
        CHECK(src_has(win, std::string("profile_part(&env, \"") + part + "\", &cwd)"));
    }
    src_has_all(linux, {"\"LONGSHOT_DEV_MODS\"", "\"HOS_SYSTEM_MODS_DIR\""});
    src_has_all(win, {"let dev_list = env.get(\"LONGSHOT_DEV_MODS\");", "dev_mods,", "settings.and_then(settings_folder_of)",
                      "let save_dir = saves_of(&env);", "save_dir,"});
    src_lacks(win, {"crate::settings_folder::choose(", "HOS_MODS", "-trust.json"});
    const std::string main = read_repo_file("host/hos_main.c");
    for (const std::string& body : {main.substr(main.rfind("int main(int argc, char **argv) {")), main.substr(at(main, "static int game_main("))}) {
        src_in_order(body, {"game_start_args(argc, argv)", "hos_options_choose()", "hos_sandbox_start(argc, argv)"});
        src_in_order(body, {"game_start_args(argc, argv)", "hos_sandbox_start(argc, argv)"});
        src_in_order(body, {"hos_save_dir_choose()", "hos_sandbox_start(argc, argv)"});
    }
}

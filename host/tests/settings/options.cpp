// The settings file is the builder's word alone (host/options_path.c): what its hello said, asked once and logged once,
// whatever LONGSHOT_PROFILE, --user or HOS_OPTIONS_FILE say; none said is none; the game makes, moves and copies nothing.
// The start (recover_writes) removes what a killed write left beside the settings file, language.txt and mouse_sens.txt.
#include <cstring>
#include "self_run.h"
#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#endif
namespace fs = std::filesystem;
extern "C" int options_main(void);
static int run_case(const std::string&) { return options_main(); }

static std::string run_in(const fs::path& game) {   // (the game's executable in its folder: language.txt is beside it)
    const fs::path exe = game / fs::path(ls_self_exe()).filename();
    fs::copy_file(ls_self_exe(), exe, fs::copy_options::overwrite_existing);
    std::string out;
    FILE* p = popen(("\"" + exe.string() + "\" --case run").c_str(), "r");
    REQUIRE(p);
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, p)) > 0) out.append(buf, n);
    CHECK(pclose(p) == 0);
    return out;
}
static std::string file_of(const std::string& out) {
    const size_t at = out.find("file: ");
    return at == std::string::npos ? "?" : out.substr(at + 6, out.find('\n', at) - at - 6);
}
static int count(const std::string& s, const std::string& n) {
    int c = 0;
    for (size_t at = s.find(n); at != std::string::npos; at = s.find(n, at + 1)) c++;
    return c;
}

TEST_CASE("the builder's file, asked once; none said is none; nothing made, moved or copied") {
    TempDir t;
    const fs::path g = t.path / "a" / "game", prof = t.path / "profiles" / "ann";
    fs::create_directories(g), fs::create_directories(prof);
    for (auto [p, text] : {std::pair{g / "longshot_options.ini", "dlss=1\n"}, {g / "settings.toml", "[graphics]\n"}, {prof / "settings.ini", "dlss=3\n"}})
        write_file(p.string(), text, std::strlen(text));
    const std::string said = (t.path / "chosen" / "settings.toml").string(), own = (t.path / "own.ini").string();
    {
        ScopedEnv a("T_SAID", said.c_str()), b("LONGSHOT_PROFILE", prof.string().c_str()), c("HOS_OPTIONS_FILE", own.c_str());
        const std::string out = run_in(g);
        CHECK(file_of(out) == said);
        CHECK(count(out, "asked: 1") == 1);
        CHECK(count(out, "options: the settings file is " + said) == 1);
    }
    ScopedEnv b("LONGSHOT_PROFILE", prof.string().c_str()), a("T_SAID", nullptr);
    const std::string out = run_in(g);
    CHECK(file_of(out).empty());
    CHECK(count(out, "options: the settings file is none") == 1);
    CHECK(!fs::exists(g / "settings"));
    CHECK(!fs::exists(prof / "settings"));
    CHECK(fs::exists(g / "settings.toml"));
    CHECK(fs::exists(prof / "settings.ini"));
    CHECK(!fs::exists(t.path / "chosen"));
}

TEST_CASE("the start removes what a killed write left, and only beside the settings it reads") {
    TempDir t;
    const fs::path g = t.path / "r" / "game", user = t.path / "r" / "user-folder", prof = t.path / "r" / "profile";
    fs::create_directories(g), fs::create_directories(user), fs::create_directories(prof / "settings");
    const fs::path own = t.path / "r" / "own.ini";   // (a file no run reads: HOS_OPTIONS_FILE named one)
    const std::pair<fs::path, std::string> files[] = {{prof / "settings" / "settings.toml", "dlss = 4\n"}, {user / "mouse_sens.txt", "2\n"},
                                                      {g / "language.txt", "language=de\n"}, {own, "dlss=2\n"}};
    for (const auto& [f, text] : files) {
        write_file(f.string(), text.data(), text.size());
        write_file(f.string() + ".hosnew", "half", 4);
    }
    const std::string said = files[0].first.string();
    ScopedEnv a("T_SAID", said.c_str()), b("T_USER", user.string().c_str()), c("T_RECOVER", "1"), d("HOS_OPTIONS_FILE", own.string().c_str());
    run_in(g);
    for (int i = 0; i < 3; i++) {
        CAPTURE(files[i].first.string());
        CHECK(!fs::exists(files[i].first.string() + ".hosnew"));
        CHECK(read_file(files[i].first.string()) == files[i].second);
    }
    CHECK(fs::exists(own.string() + ".hosnew"));
    CHECK(read_file(own.string()) == "dlss=2\n");
}

LS_SELF_MAIN(run_case)

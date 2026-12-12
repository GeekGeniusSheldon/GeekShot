// The game's language is the player's, kept with their settings (game_language=), never language.txt an update wrote:
// the host's choice (lang_host.c) and the renderer's (lang_menu.cpp, MENU), each run a fresh process over authored
// files. (A player's report: "after an update the game is in English again".)
#include "self_run.h"
#include "source_text.h"
#include <cstring>
#include <memory>
extern "C" int fixture_main(void);
static int run_case(const char*) { return fixture_main(); }

struct Lang {
    TempDir t;
    std::string exe = t / "longshot", options = t / "settings.ini", txt = t / "language.txt";
    Lang() { write_file(exe, "", 0); }
    // (the line `key: ` of a run with these settings (nullptr: no file) and language.txt's language)
    std::string run(const char* settings, const char* txt_lang, const char* key, std::vector<std::pair<const char*, const char*>> env = {}) {
        if (txt_lang) {
            const std::string text = "# The game's language.\n\n" + std::string(txt_lang) + "\n\n# en-US    English (US)\n";
            write_file(txt, text.data(), text.size());
        }
        std::filesystem::remove(options);
        if (settings) write_file(options, settings, strlen(settings));
        ScopedEnv a("T_EXE", exe.c_str()), b("T_OPTIONS", options.c_str()), c("HOS_LANGUAGE", nullptr), d("T_PLAYED", nullptr);
        std::vector<std::unique_ptr<ScopedEnv>> more;
        for (auto [k, v] : env) more.push_back(std::make_unique<ScopedEnv>(k, v));
        const SelfRun r = run_self("x");
        CHECK_MESSAGE(r.status == 0, r.out);
        last = r.out;
        const size_t at = r.out.find(std::string(key) + ": ");
        return at == std::string::npos ? "(none)" : r.out.substr(at + strlen(key) + 2, r.out.find('\n', at) - at - strlen(key) - 2);
    }
    std::string last;
};

#if !MENU
TEST_CASE("what the game shows (host/nn_applet.c)") {
    Lang l;
    CHECK(l.run("fps=60\ngame_language=zh-Hans\nvsync=1\n", "en-US", "language") == "zh-Hans");   // (over what an update wrote)
    CHECK(src_has(l.last, "game_language"));
    CHECK(l.run("game_language=zh-hant\r\n", "en-US", "language") == "zh-Hant");
    std::filesystem::remove(l.txt);
    CHECK(l.run(nullptr, nullptr, "language") == "en-US");
    CHECK(!std::filesystem::exists(l.txt));   // (none written at the start)
    CHECK(l.run("fps=60\n", "fr", "language") == "fr");
    CHECK(l.run(nullptr, "fr", "language") == "fr");
    CHECK(l.run("game_language=xx\n", "de", "language") == "de");   // (a code the game lacks: passed over)
    CHECK(l.run("game_language=zh-Hans\n", "en-US", "language", {{"HOS_LANGUAGE", "ja"}}) == "ja");
    CHECK(l.run("game_language=en-US-x-retold\n", "de", "language") == "en-US");   // (a mod's: played in its base)
    CHECK((l.run("game_language=en-US-x-retold\n", "de", "id") == "en-US-x-retold" && src_has(l.last, "a mod's")));
    CHECK(l.run("game_language=SV\n", "en-US", "language") == "en-GB");
    CHECK((l.run("game_language=fr-x-gone\n", "de", "language") == "fr" && l.run("game_language=fr-x-gone\n", "de", "id") == "fr"));
    CHECK((l.run("game_language=de\n", "en-US", "language", {{"HOS_LANGUAGE", "sv"}}) == "en-GB" &&
           l.run("game_language=de\n", "en-US", "id", {{"HOS_LANGUAGE", "sv"}}) == "sv"));
    CHECK(l.run("game_language=ja\n", "en-US", "id") == "ja");
}

#else
TEST_CASE("the language the renderer words its texts in (gpu/vk/vk_lang.cpp)") {
    Lang l;
    CHECK(l.run("game_language=zh-Hans\n", "en-US", "started") == "zh-Hans");
    CHECK(l.run("fps=60\n", "fr", "started") == "fr");
    CHECK(l.run("game_language=zh-Hans\n", "en-US", "started", {{"HOS_LANGUAGE", "ko"}}) == "ko");
    CHECK(l.run("game_language=ja\n", "en-US", "started", {{"HOS_LANGUAGE", "fr-x-retold"}}) == "fr");
    CHECK(l.run("game_language=fr-CA-x-retold\n", "de", "started", {{"T_PLAYED", "fr-CA"}}) == "fr-CA");
    CHECK(l.run("game_language=ja\n", "de", "started", {{"T_PLAYED", "en-GB"}}) == "en-GB");
}
#endif
LS_SELF_MAIN(run_case)

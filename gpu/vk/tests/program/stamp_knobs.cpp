// Every switch the translation reads (the recompiler's RX_VK_ names, vk_shader.cpp's own) is in translator_stamp's prefixes,
// so changing one translates the cached programs again; removed (GONE) switches are passed over and never listed.
#include "check.h"
#include "source_text.h"
#include <filesystem>
#include <map>
#include <regex>

TEST_CASE("the translator's switches are in the program cache's stamp") {
    const std::string shader = read_repo_file("gpu/vk/vk_shader.cpp");
    const std::string stamp = src_block(shader, "uint64_t translator_stamp(");
    const std::string loop = stamp.substr(src_at(stamp, "_environ"));
    const std::string list = loop.substr(0, src_at(loop, "add(*e"));
    std::vector<std::string> prefixes;
    const std::regex quoted(R"x("([A-Z0-9_]+)")x");
    for (std::sregex_iterator i(list.begin(), list.end(), quoted), e; i != e; ++i) prefixes.push_back((*i)[1]);
    REQUIRE(std::find(prefixes.begin(), prefixes.end(), "EDEN_") != prefixes.end());
    CHECK((src_has(list, "switches::find_gone(") && src_has(list, "continue;")));
    std::map<std::string, std::string> names;   // name: where it is read
    const std::regex read(R"x((?:getenv|env_on)\("(RX_VK_[A-Z0-9_]+)"\))x");
    for (const auto& f : std::filesystem::recursive_directory_iterator(repo_path("gpu/vk/eden/shader_recompiler"))) {
        const auto ext = f.path().extension();
        if (ext != ".cpp" && ext != ".h") continue;
        const std::string text = read_file(f.path().string());
        for (std::sregex_iterator i(text.begin(), text.end(), read), e; i != e; ++i) names.emplace((*i)[1], f.path().string());
    }
    for (const char* n : {"RX_VK_ALL_GLOBAL_PROGS", "RX_VK_MESH_NOCULL"}) {   // (what vk_shader.cpp gives the translator)
        CHECK_MESSAGE((src_has(shader, std::string("getenv(\"") + n + "\")") || src_has(shader, std::string("env_on(\"") + n + "\")")), n);
        names.emplace(n, "gpu/vk/vk_shader.cpp");
    }
    CHECK(names.size() >= 10);
    const std::map<std::string, int> log_only{{"RX_VK_LOG_BRX", 0}, {"RX_VK_PTR_DIAG", 0}};   // (only log: change no program)
    for (const auto& [name, where] : names) {
        if (log_only.count(name)) continue;
        bool in = false;
        for (const auto& p : prefixes) in |= name.rfind(p, 0) == 0;
        CHECK_MESSAGE(in, name, " (", where, ") changes the translation but not translator_stamp");
    }
    for (const auto& [name, _] : log_only) CHECK_MESSAGE(names.count(name), "no longer read: ", name);
    const std::string def = read_repo_file("gpu/vk/switches.def");
    for (const auto& p : prefixes) CHECK_MESSAGE(!src_has(def, "GONE(" + p + ","), "a removed switch listed: ", p);
}

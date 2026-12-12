// host/sandbox_linux.c over a stand-in kernel (apply_c.c): the builder confines the game, which adds no Landlock rule, takes
// the builder's word only with the kernel's, closes the network with seccomp (not again after a restart), holds a player's
// script below ABI 9 unless the private folders show, and refuses HOS_SANDBOX=strict when its files were not confined.
#include "self_run.h"
#include <map>
#include <memory>
#include <sstream>
namespace fs = std::filesystem;
extern "C" int apply_main(int argc, char** argv);
extern char** environ;
static int run_case(const std::string& user) {
    std::string a0 = "longshot", a1 = "--user", a2 = user;
    char* argv[] = {a0.data(), a1.data(), a2.data(), nullptr};
    return apply_main(user.empty() ? 1 : 3, argv);
}

using Out = std::multimap<std::string, std::string>;
static Out apply(const fs::path& tmp, int abi, const char* sandbox, std::map<std::string, std::string> extra) {
    const fs::path home = tmp / "home", user = home / ".local/share/longshot", game = tmp / "game", run = tmp / "run";
    const fs::path profile = home / ".local/share/longshot-launcher/profiles/ana";
    for (const fs::path& d : {user / "launcher/work", profile / "settings", profile / "mods/heart", home / ".cache/longshot/mesa", game / "bin",
                              game / "cache", game / "logs", game / "romfs", run})
        fs::create_directories(d);
    for (const auto& [p, text] : std::map<fs::path, std::string>{{user / "launcher/settings.json", "{}"},
             {profile / "settings/settings.toml", "[\"system/graphics\"]\n"}, {profile / "trust.json", "{\n  \"mods\": []\n}\n"},
             {profile / "mods/heart/mod.json", "{\"id\": \"a/heart\", \"name\": \"Heart\", \"runtime\": \"js\"}"},
             {game / "image.bin", "x"}, {game / "bin/longshot", "x"}, {run / "wayland-0", ""}, {run / "bus", ""}})
        write_file(p.string(), text.data(), text.size());
    std::vector<std::string> gone;   // (the run's environment: none of the switches the parent has)
    for (char** e = environ; *e; e++) {
        const std::string kv = *e, k = kv.substr(0, kv.find('='));
        for (const char* p : {"HOS_", "RX_", "LONGSHOT_", "XDG_", "VK_", "LD_", "MESA_", "__GL_", "WAYLAND", "PULSE", "PIPEWIRE", "DBUS_", "T_", "XR_"})
            if (k.rfind(p, 0) == 0) gone.push_back(k);
    }
    std::vector<std::unique_ptr<ScopedEnv>> env;
    for (auto& k : gone) env.push_back(std::make_unique<ScopedEnv>(k.c_str(), nullptr));
    extra.insert({{"HOME", home.string()}, {"XDG_RUNTIME_DIR", run.string()}, {"WAYLAND_DISPLAY", "wayland-0"},
                  {"T_EXE", (game / "bin/longshot").string()}, {"T_GAME", game.string()}, {"T_OPTIONS", (profile / "settings/settings.toml").string()},
                  {"T_ABI", std::to_string(abi)}, {"LONGSHOT_PROFILE", profile.string()}, {"MESA_SHADER_CACHE_DIR", (home / ".cache/longshot/mesa").string()}});
    if (sandbox) extra["HOS_SANDBOX"] = sandbox;
    for (auto& [k, v] : extra) env.push_back(std::make_unique<ScopedEnv>(k.c_str(), v.c_str()));
    const SelfRun r = run_self(user.string());
    REQUIRE(r.status == 0);
    Out out;
    std::istringstream in(r.out);
    for (std::string line; std::getline(in, line);) {
        const size_t sp = line.find(' ');
        out.insert({line.substr(0, sp), sp == std::string::npos ? "" : line.substr(sp + 1)});
    }
    return out;
}
static std::string one(const Out& o, const std::string& k) { auto it = o.find(k); return it == o.end() ? "?" : it->second; }
static bool said(const Out& o, const std::string& what) {
    for (auto [a, b] = o.equal_range("said"); a != b; ++a) if ((a->second.find(what) != std::string::npos)) return true;
    return false;
}

TEST_CASE("the game's side of the Linux sandbox") {
    TempDir t;
    int n = 0;
    auto fresh = [&] { return t.path / ("case" + std::to_string(n++)); };
    const std::map<std::string, std::string> by = {{"T_SAID_LANDLOCK", "9"}, {"T_BUILDER_CONFINED", "1"}};
    Out o = apply(fresh(), 9, "1", by);   // ABI 9 confined by the builder: seccomp alone, scripts let
    CHECK((!o.count("rule") && !o.count("ruleset") && !o.count("restrict")));
    CHECK(one(o, "result") == "0 confined 1");
    CHECK(one(o, "scripts") == "1");
    CHECK(o.count("seccomp"));
    CHECK(said(o, "confined by the builder (Landlock ABI 9)"));
    for (const char* v : {(const char*)nullptr, "0"}) {   // off, the default: no note
        o = apply(fresh(), 9, v, {});
        CHECK(one(o, "result") == "0 confined 0");
        CHECK(one(o, "note") == "");
        CHECK(said(o, "sandbox: off"));
    }
    o = apply(fresh(), 9, "1", {{"T_SAID_LANDLOCK", "9"}});   // the builder's word without the kernel's: never taken
    CHECK(one(o, "result") == "0 confined 0");
    CHECK(one(o, "scripts") == "0");
    CHECK(!o.count("restrict"));
    CHECK(one(o, "note").rfind("Sandbox: not confined whole", 0) == 0);
    o = apply(fresh(), 9, "1", {});
    CHECK((one(o, "result") == "0 confined 0" && !o.count("rule")));
    CHECK(apply(fresh(), 9, "strict", {}).find("result")->second.rfind("-1", 0) == 0);
    auto below = by;
    below["T_SAID_PRIVATE"] = "6 1", below["T_SAID_LANDLOCK"] = "8";
    o = apply(fresh(), 8, "1", below);   // ABI 8 without the private folders: held, with the builder's reason
    CHECK(one(o, "result") == "0 confined 1");
    CHECK(one(o, "scripts") == "0");
    CHECK(!one(o, "held").empty());
    const fs::path tmp = fresh();
    fs::create_directories(tmp);
    std::string info;
    int i = 0;
    for (const std::string d : {std::string("/run"), std::string("/tmp"), (tmp / "run").string()})
        info += std::to_string(30 + i) + " 1 0:" + std::to_string(40 + i) + " / " + d + " rw - tmpfs longshot-private rw\n", i++;
    write_file((tmp / "mountinfo").string(), info.data(), info.size());
    below["T_SAID_PRIVATE"] = "0 0", below["T_MOUNTINFO"] = (tmp / "mountinfo").string();
    o = apply(tmp, 8, "1", below);   // the private folders as the kernel shows them: scripts let
    CHECK(one(o, "scripts") == "1");
    CHECK(said(o, "private folders hold"));
    auto restart = by;
    restart["T_KERNEL_CONFINED"] = "1";
    o = apply(fresh(), 9, "1", restart);   // a restart: the filter of the run before kept
    CHECK(one(o, "result") == "0 confined 1");
    CHECK(!o.count("seccomp"));
    CHECK(apply(fresh(), 0, "strict", {}).find("result")->second.rfind("-1", 0) == 0);   // strict without Landlock
}

LS_SELF_MAIN(run_case)

// Steam's Fossilize layer and its NVIDIA GLCache overrides are dropped on Windows before Vulkan loads (host/steam_shader_env.h,
// hos_main.c win_steam_driver_env_choose); a player's own cache settings, or a warm Steam cache, are kept.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "self_run.h"
#include "src_rules.h"
#include "host/steam_shader_env.h"
#include <filesystem>
#include <memory>
#include <map>
#include <sstream>

static const char* kVars[] = {"DISABLE_VK_LAYER_VALVE_steam_fossilize_1", "ENABLE_VK_LAYER_VALVE_steam_fossilize_1",
                              "__GL_SHADER_DISK_CACHE_PATH", "__GL_SHADER_DISK_CACHE_APP_NAME",
                              "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME", "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2"};

#ifdef _WIN32
static char driver_env_said[1024];
#include "cut/win_steam_env.inc"
static int run_case(const char*) {   // (the choice, then each variable as the CRT and Win32 see it)
    win_steam_driver_env_choose();
    for (const char* name : kVars) {
        const char* crt = getenv(name);
        char w[512];
        const DWORD n = GetEnvironmentVariableA(name, w, sizeof w);
        printf("CRT_%s=%s\nWIN_%s=%s\n", name, crt ? crt : "(unset)", name, n ? w : "(unset)");
    }
    printf("SAID=%s\n", driver_env_said);
    return 0;
}
#else
static int run_case(const char*) { return 0; }
#endif

TEST_CASE("the classification of each variable") {
    struct { const char *app, *game, *fossil, *path, *name, *ro, *ro2; int f, p, n, r, r2; } cases[] = {
        {"3383754356", nullptr, "1", "C:\\Program Files (x86)\\Steam\\steamapps\\shadercache\\3383754356\\nvidiav1",
         "steamapp_shader_cache0", "steamapp_merged_shader_cache", "steamapp_merged_2", 1, 1, 1, 1, 1},
        {"3383754356", nullptr, "1", "D:\\MyNvCache", "steamapp_shader_cache0", "my_ro_cache", nullptr, 1, 0, 1, 0, 0},
        {nullptr, "12345", nullptr, "D:\\SteamLibrary\\steamapps\\ShaderCache\\12345\\nvidiav1", "my_custom_app", nullptr, nullptr, 0, 1, 0, 0, 0},
        {"3383754356", nullptr, "1", nullptr, nullptr, nullptr, nullptr, 1, 0, 0, 0, 0},
        {"3383754356", nullptr, "0", nullptr, nullptr, nullptr, nullptr, 0, 0, 0, 0, 0},
        {"3383754356", nullptr, "", nullptr, nullptr, nullptr, nullptr, 0, 0, 0, 0, 0},
        {nullptr, nullptr, nullptr, nullptr, nullptr, "SteamApp_merged_shader_cache", nullptr, 0, 0, 0, 1, 0},
        {nullptr, nullptr, nullptr, "D:\\MyNvCache", "my_custom_cache", "my_ro_cache", "my_ro2", 0, 0, 0, 0, 0},
        {nullptr, nullptr, nullptr, "D:\\ShaderCache\\nv", nullptr, nullptr, nullptr, 0, 0, 0, 0, 0},
        {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0, 0, 0, 0, 0}};
    int i = 0;
    for (auto c : cases) {
        CAPTURE(i++);
        const SteamShaderEnvPlan p = steam_shader_env_classify(c.app, c.game, c.fossil, c.path, c.name, c.ro, c.ro2);
        CHECK(p.drop_fossilize == c.f);
        CHECK(p.drop_nv_path == c.p);
        CHECK(p.drop_nv_app_name == c.n);
        CHECK(p.drop_nv_ro_app_name == c.r);
        CHECK(p.drop_nv_ro_app_name_2 == c.r2);
        CHECK(steam_shader_env_has_nv_drops(&p) == (c.p || c.n || c.r || c.r2));
    }
}

TEST_CASE("Windows' main drops them after hos_profiling_env, before the options and Vulkan") {
    const std::string src = read_repo_file("host/hos_main.c");
    CHECK(src_has(src, "#include \"steam_shader_env.h\""));
    const size_t a = src_at(src, "int main(int argc, char **argv) {");
    src_in_order(src.substr(a, src_at(src, "hos_options_choose();", a) - a), {"hos_profiling_env();", "win_steam_driver_env_choose();"});
    src_has_all(src_block(src, "static void win_steam_driver_env_choose(void) {"), {"driver_env_said", "_putenv"});
    CHECK(src_has(src, "SetEnvironmentVariableA"));
}

#ifdef _WIN32
namespace fs = std::filesystem;
static std::map<std::string, std::string> run_with(std::initializer_list<std::pair<const char*, std::string>> set) {
    std::vector<std::unique_ptr<ScopedEnv>> env;
    for (const char* n : kVars) env.push_back(std::make_unique<ScopedEnv>(n, nullptr));
    for (const char* n : {"SteamAppId", "SteamGameId"}) env.push_back(std::make_unique<ScopedEnv>(n, nullptr));
    for (auto& [n, v] : set) env.push_back(std::make_unique<ScopedEnv>(n, v.c_str()));
    const SelfRun r = run_self("x");
    REQUIRE(r.status == 0);
    std::map<std::string, std::string> got;
    std::istringstream in(r.out);
    for (std::string line; std::getline(in, line);) got[line.substr(0, line.find('='))] = line.substr(line.find('=') + 1);
    return got;
}
static void both(const std::map<std::string, std::string>& got, const char* var, const std::string& want) {
    for (const char* side : {"CRT_", "WIN_"}) {
        CAPTURE(side);
        CAPTURE(var);
        CHECK(got.at(std::string(side) + var) == want);
    }
}

TEST_CASE("the choice against real environment variables") {
    TempDir tmp;
    ScopedEnv local("LOCALAPPDATA", (tmp / "local").c_str());
    const std::string unset = "(unset)", steam = tmp / "empty/shadercache/3383754356/nvidiav1", player = tmp / "player/nvcache";
    auto got = run_with({{"SteamAppId", "3383754356"}, {"ENABLE_VK_LAYER_VALVE_steam_fossilize_1", "1"}, {"__GL_SHADER_DISK_CACHE_PATH", steam},
                         {"__GL_SHADER_DISK_CACHE_APP_NAME", "steamapp_shader_cache0"},
                         {"__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME", "steamapp_merged_shader_cache"},
                         {"__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2", "steamapp_merged_2"}});
    both(got, kVars[0], "1");
    for (int i = 1; i < 6; i++) both(got, kVars[i], unset);
    CHECK((src_has(got["SAID"], "Fossilize") && src_has(got["SAID"], "dropped")));
    got = run_with({{"SteamAppId", "3383754356"}, {"ENABLE_VK_LAYER_VALVE_steam_fossilize_1", "1"}, {"__GL_SHADER_DISK_CACHE_PATH", player},
                    {"__GL_SHADER_DISK_CACHE_APP_NAME", "steamapp_shader_cache0"}, {"__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME", "player_ro_cache"}});
    both(got, kVars[2], player), both(got, kVars[3], unset), both(got, kVars[4], "player_ro_cache");
    got = run_with({{"SteamGameId", "3383754356"}, {"__GL_SHADER_DISK_CACHE_PATH", steam}, {"__GL_SHADER_DISK_CACHE_APP_NAME", "player_custom_app"}});
    both(got, kVars[2], unset), both(got, kVars[3], "player_custom_app");
    CHECK((src_has(got["SAID"], "GLCache") && !src_has(got["SAID"], "Fossilize")));
    got = run_with({{"__GL_SHADER_DISK_CACHE_PATH", player}, {"__GL_SHADER_DISK_CACHE_APP_NAME", "custom_app"}});
    both(got, kVars[2], player), both(got, kVars[3], "custom_app"), both(got, kVars[0], unset);
    CHECK(got["SAID"].empty());
    got = run_with({{"SteamAppId", "3383754356"}, {"ENABLE_VK_LAYER_VALVE_steam_fossilize_1", "1"}});
    CHECK((got["WIN_" + std::string(kVars[0])] == "1" && got["WIN_" + std::string(kVars[1])] == unset));
    CHECK((src_has(got["SAID"], "Fossilize") && !src_has(got["SAID"], "GLCache")));

    // (a warm Steam cache, with no prepared default one, keeps the whole override set; a partial one does not hide it)
    const fs::path dir = tmp / "steamapps/shadercache/123/nvidiav1";
    fs::create_directories(dir / "GLCache");
    const fs::path cache = dir / "GLCache/steamapp_shader_cache0.bin";
    { std::ofstream f(cache, std::ios::binary); }
    fs::resize_file(cache, 512ull << 20);
    auto warm = [&] {
        return run_with({{"SteamAppId", "123"}, {"ENABLE_VK_LAYER_VALVE_steam_fossilize_1", "1"}, {"__GL_SHADER_DISK_CACHE_PATH", dir.string()},
                         {"__GL_SHADER_DISK_CACHE_APP_NAME", "steamapp_shader_cache0"},
                         {"__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME", "steamapp_merged_shader_cache"}});
    };
    got = warm();
    both(got, kVars[2], dir.string()), both(got, kVars[3], "steamapp_shader_cache0"), both(got, kVars[4], "steamapp_merged_shader_cache");
    both(got, kVars[0], "1");
    fs::create_directories(dir / "GLCache/nested");
    fs::rename(cache, dir / "GLCache/nested/entry.bin");
    CHECK(warm()["WIN___GL_SHADER_DISK_CACHE_PATH"] == dir.string());
    fs::rename(dir / "GLCache/nested/entry.bin", cache);
    const fs::path def = tmp / "local/NVIDIA/GLCache";
    fs::create_directories(def);
    { std::ofstream f(def / "prepared.bin", std::ios::binary); }
    fs::resize_file(def / "prepared.bin", 512ull << 20);
    write_file(cache.string(), "partial", 7);
    both(warm(), kVars[2], unset);
    fs::remove(def / "prepared.bin"), fs::remove(cache);
    CHECK(warm()["WIN___GL_SHADER_DISK_CACHE_PATH"] == unset);

    // (an app name alone: the default folder's file of that name; each read-only name a cache of its own)
    write_file((def / "steamapp_shader_cache0.bin").string(), "warm", 4);
    CHECK(run_with({{"__GL_SHADER_DISK_CACHE_APP_NAME", "steamapp_shader_cache0"}})["WIN___GL_SHADER_DISK_CACHE_APP_NAME"] == "steamapp_shader_cache0");
    fs::remove(def / "steamapp_shader_cache0.bin");
    CHECK(run_with({{"__GL_SHADER_DISK_CACHE_APP_NAME", "steamapp_shader_cache0"}})["WIN___GL_SHADER_DISK_CACHE_APP_NAME"] == unset);
    for (const char* var : {kVars[4], kVars[5]}) {
        write_file((def / "steamapp_b.bin").string(), "warm", 4);
        both(run_with({{var, "steamapp_a;steamapp_b"}}), var, "steamapp_a;steamapp_b");
        fs::remove(def / "steamapp_b.bin");
        CHECK(run_with({{var, "steamapp_a;steamapp_b"}})["WIN_" + std::string(var)] == unset);
    }
}
#endif

LS_SELF_MAIN(run_case)

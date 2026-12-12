// The Linux main's driver environment before Vulkan loads (host/hos_main.c): NVIDIA's shader cache folder made (the driver
// keeps no cache without it), both drivers' cache limits raised (a value the player set kept), and Game Mode's
// RADV_FORCE_VRS_CONFIG_FILE dropped (it rekeys every RADV pipeline) unless RX_VK_HALF_RATE_SHADING=1, and said.
#include "src_rules.h"
#include <cerrno>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
#include <regex>
static char driver_env_said[1024];
#include "cut/driver_env.inc"

static std::string err_of(void (*fn)()) {   // (what fn says on stderr)
    TempDir t;
    fflush(stderr);
    const int saved = dup(2);
    REQUIRE(freopen((t / "err").c_str(), "w", stderr));
    fn();
    fflush(stderr);
    dup2(saved, 2), close(saved);
    return read_file(t / "err");
}
static std::string env(const char* n) { const char* v = getenv(n); return v ? v : "(unset)"; }

TEST_CASE("the Linux main sets them up before the window may load Vulkan; game_main says what it did") {
    const std::string src = read_repo_file("host/hos_main.c"), linux_main = src.substr(src.rfind("int main(int argc, char **argv) {"));
    for (const char* call : {"driver_cache_folder();", "driver_cache_room();", "driver_env_choose();"})
        src_in_order(linux_main, {call, "hos_display_init()"});
    src_in_order(src_block(src, "static int game_main(int argc, char **argv) {"), {"hos_log(\"run_id: %s\"", "driver_env_log();"});
}

TEST_CASE("NVIDIA's shader cache folder is made") {
    TempDir t;
    write_file(t / "file", "x", 1);
    const struct { std::string value, made; bool complains; } cases[] = {
        {t / "a/b/c", t / "a/b/c", false}, {t / "a/b/c", t / "a/b/c", false}, {t / "d/e/", t / "d/e", false},
        {t / "f//g", t / "f/g", false}, {t / "file/h", "", true}, {t / "file", "", true}, {"", "", false}};
    for (const auto& c : cases) {
        CAPTURE(c.value);
        ScopedEnv e("__GL_SHADER_DISK_CACHE_PATH", c.value.c_str());
        CHECK(src_has(err_of(driver_cache_folder), "cannot make") == c.complains);
        if (!c.made.empty()) CHECK(std::filesystem::is_directory(c.made));
    }
    ScopedEnv e("__GL_SHADER_DISK_CACHE_PATH", nullptr);
    driver_cache_folder();
}

TEST_CASE("the caches get room for a full preparation, unless the player set them") {
    {
        ScopedEnv a("__GL_SHADER_DISK_CACHE_SIZE", nullptr), b("MESA_SHADER_CACHE_MAX_SIZE", nullptr);
        driver_cache_room();
        CHECK(std::stoll(env("__GL_SHADER_DISK_CACHE_SIZE")) >= (4ll << 30));
        CHECK(env("MESA_SHADER_CACHE_MAX_SIZE") != "(unset)");
    }
    ScopedEnv a("__GL_SHADER_DISK_CACHE_SIZE", "7"), b("MESA_SHADER_CACHE_MAX_SIZE", "8");
    driver_cache_room();
    CHECK((env("__GL_SHADER_DISK_CACHE_SIZE") == "7" && env("MESA_SHADER_CACHE_MAX_SIZE") == "8"));
}

TEST_CASE("Game Mode's RADV_FORCE_VRS_CONFIG_FILE") {
    TempDir t;
    const std::string vrs = t / "radv_vrs.HZwZkLhg", empty = t / "radv_vrs.empty";
    write_file(vrs, "1x1", 3), write_file(empty, "", 0);
    ScopedEnv cache("MESA_SHADER_CACHE_DIR", "/steam/shadercache/1"), hand("RADV_FORCE_VRS", "2x2");
    auto run = [&](const char* file, const char* keep) {
        ScopedEnv f("RADV_FORCE_VRS_CONFIG_FILE", file), k("RX_VK_HALF_RATE_SHADING", keep), s("LONGSHOT_DRIVER_ENV_SET", nullptr);
        driver_env_said[0] = 0;
        const std::string err = err_of(driver_env_choose);
        CHECK((env("MESA_SHADER_CACHE_DIR") == "/steam/shadercache/1" && env("RADV_FORCE_VRS") == "2x2"));
        return std::tuple{env("RADV_FORCE_VRS_CONFIG_FILE"), env("LONGSHOT_DRIVER_ENV_SET"), std::string(driver_env_said), err};
    };
    for (auto [file, keep] : {std::pair{vrs.c_str(), (const char*)nullptr}, {vrs.c_str(), "0"}, {empty.c_str(), nullptr}}) {
        CAPTURE(file);
        auto [left, set, said, err] = run(file, keep);
        CHECK((left == "(unset)" && set == "RADV_FORCE_VRS_CONFIG_FILE"));
        CHECK((src_has(said, "dropped") && src_has(said, "RX_VK_HALF_RATE_SHADING=1") && src_has(err, "dropped")));
    }
    auto [left, set, said, err] = run(vrs.c_str(), "1");
    CHECK((left == vrs && set == "(unset)" && src_has(said, "kept")));
    const std::string gone = t / "gone";
    for (const char* file : {gone.c_str(), "", (const char*)nullptr}) {   // (RADV reads no file: nothing changes or is said)
        auto [l, s, sd, e] = run(file, nullptr);
        CHECK((l == (file ? file : "(unset)") && s == "(unset)" && sd.empty() && e.empty()));
    }
}

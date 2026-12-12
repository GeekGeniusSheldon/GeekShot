// Where DLSS 5's model is looked for (vk_dlss.cpp nr_runtime over runtime_dirs, cut), in real folders: NGX's folders in
// its order (RX_VK_DLSS_DIR, the game's ngx folder, LOCALAPPDATA's Longshot/ngx), only a file with something in it. On
// Linux the native NGX finds its own runtime: nothing is looked for.
#include "check.h"
#include "std_all.h"
#include <filesystem>
#include <fstream>
namespace fs = std::filesystem;
fs::path game, local, envdir;
#ifdef _WIN32
fs::path env_path(const wchar_t* name) {
    const std::wstring n(name);
    return n == L"RX_VK_DLSS_DIR" ? envdir : n == L"LOCALAPPDATA" ? local : fs::path();
}
#else
fs::path env_path(const char* name) {
    const std::string n(name);
    return n == "RX_VK_DLSS_DIR" ? envdir : n == "XDG_DATA_HOME" ? local : fs::path();
}
#endif
fs::path game_dir() { return game; }
#include "cut/dlss_runtime_dirs.inc"
#include "cut/dlss_nr_runtime.inc"
void put(const fs::path& p, size_t bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << std::string(bytes, 'x');
}
TEST_CASE("DLSS 5's model looked for where NGX looks, a file with something in it") {
    TempDir tmp;
    const fs::path root = tmp.path;
    game = root / "game", local = root / "local";
    put(game / "ngx" / "nvngx_dlss.dll", 10);   // (DLSS's own runtime: not the model)
    const fs::path in_game = game / "ngx" / "nvngx_dlssnr.dll", in_user = local / "Longshot" / "ngx" / "nvngx_dlssnr.dll";
#ifdef _WIN32
    CHECK((nr_runtime().empty()));   // (no DLL: no rows, no message)
    put(in_game, 0);
    CHECK((nr_runtime().empty()));   // (an empty file is not the model)
    fs::remove(in_game);
    fs::create_directories(in_game);
    CHECK((nr_runtime().empty()));   // (nor a folder of that name)
    fs::remove(in_game);
    put(in_user, 5);
    CHECK((nr_runtime() == in_user));   // (the user folder, which a Launcher update leaves alone)
    put(in_game, 5);
    CHECK((nr_runtime() == in_game));   // (the game's ngx folder before it, as NGX searches)
    envdir = root / "env";
    put(envdir / "nvngx_dlssnr.dll", 5);
    CHECK((nr_runtime() == envdir / "nvngx_dlssnr.dll"));   // (RX_VK_DLSS_DIR first)
    game = "relative";
    CHECK((nr_runtime().empty()));   // (no game folder known: NGX does not start either, ngx_init)
    game.clear();
    CHECK((nr_runtime().empty()));
#else
    put(in_game, 5);
    CHECK((nr_runtime().empty()));   // (Linux: RX_VK_DLSS_NR_LINUX, and the native NGX's own search)
#endif
}

// Where DLSS 5's community FP16 file is looked for and how it is checked (vk_dlss.cpp nr_fp16_runtime over runtime_dirs,
// cut): <ngx folder>/fp16/nvngx_dlssnr.dll in NGX's folders in its order; empty files and folders are not it; another
// size not read; a hash off the allow-list said and passed over; the file taken held open against writes. Windows only.
#include "check.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "std_all.h"
#include <filesystem>
#include <fstream>
#include "gpu/vk/dlss_nr_model.h"
namespace fs = std::filesystem;
namespace mkwvk {
fs::path game, local, envdir;
fs::path env_path(const wchar_t* name) {
    const std::wstring n(name);
    return n == L"RX_VK_DLSS_DIR" ? envdir : n == L"LOCALAPPDATA" ? local : fs::path();
}
fs::path game_dir() { return game; }
std::string shown(const fs::path& p) { return p.string(); }
std::string logged;
void logf(const char* fmt, ...) {
    char b[2048];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    logged += b, logged += "\n";
}
std::string known;   // (the SHA-256 and size the test's own "known" file has, standing for the FP16 file Longshot knows)
uint64_t known_size = 0;
bool test_known(const std::string& hex) { return hex == known; }
bool test_size_known(uint64_t size) { return size == known_size; }
#include "cut/dlss_runtime_dirs.inc"
#include "cut/dlss_nr_fp16_runtime.inc"
} // namespace mkwvk
using namespace mkwvk;
std::string sha(const std::string& s) { dlss_nr::Sha256 h; h.update(s.data(), s.size()); return h.hex(); }
void put(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << bytes;
}
bool writable(const fs::path& p) {
    const HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}
/// A fresh set of folders for one case (a file taken stays open for the run, so each case has its own)
void fresh(const fs::path& root, const char* name) {
    game = root / name / "game", local = root / name / "local", envdir = root / name / "env";
    logged.clear();
}
TEST_CASE("the FP16 file: looked for in NGX's folders in order, only the known one taken, and held for the run") {
    TempDir tmp;
    const fs::path root = tmp.path;
    // (a file of several 4 MB reads and a part: the hash is fed as it is read)
    std::string model(9u << 20, '\0');
    for (size_t i = 0; i < model.size(); i++) model[i] = char((i * 131 + i / 4096) & 0xff);
    known = sha(model), known_size = model.size();
    const auto fp16 = [](const fs::path& ngx) { return ngx / "fp16" / "nvngx_dlssnr.dll"; };
    fresh(root, "none");   // (no file, or NVIDIA's beside the folder only: no FP16 file)
    put(game / "ngx" / "nvngx_dlssnr.dll", "NVIDIA's file");
    CHECK((nr_fp16_runtime().empty()));
    fresh(root, "empty");   // (an empty file, a folder of that name: not it)
    put(fp16(game / "ngx"), "");
    fs::create_directories(fp16(local / "Longshot" / "ngx"));
    CHECK((nr_fp16_runtime().empty()));
    fresh(root, "size");   // (another size: said, and not read)
    put(fp16(game / "ngx"), model + "x");
    CHECK((nr_fp16_runtime().empty()));
    CHECK((logged.find("is not the known FP16 file (9437185 bytes)") != std::string::npos));
    CHECK((logged.find("SHA-256") == std::string::npos));
    fresh(root, "other");   // (the size, not the hash: said and not used)
    std::string other = model;
    other[12345] ^= 1;
    put(fp16(game / "ngx"), other);
    CHECK((nr_fp16_runtime().empty()));
    CHECK((logged.find("is not the known FP16 file (SHA-256 " + sha(other).substr(0, 16)) != std::string::npos));
    fresh(root, "game");   // (the known file in the game's ngx folder: taken, and nobody may write, rename or delete it now)
    put(fp16(game / "ngx"), model);
    HANDLE held = INVALID_HANDLE_VALUE;
    const fs::path found = nr_fp16_runtime(&held);
    CHECK((found == fp16(game / "ngx") && held != INVALID_HANDLE_VALUE));
    CHECK((logged.find("the known file") != std::string::npos));
    CHECK((!writable(found)));
    CHECK((!MoveFileW(found.c_str(), (found.wstring() + L".moved").c_str()) && !DeleteFileW(found.c_str())));
    CHECK((std::ifstream(found, std::ios::binary).good()));   // (read it may be: Windows' loader reads it)
    CloseHandle(held);   // (the handle given back is the one that holds it)
    CHECK((writable(found)));
    fresh(root, "order");   // (RX_VK_DLSS_DIR's other file is passed over; LOCALAPPDATA's known one taken)
    put(fp16(envdir), "not the model");
    put(fp16(local / "Longshot" / "ngx"), model);
    CHECK((nr_fp16_runtime() == fp16(local / "Longshot" / "ngx")));
    CHECK((logged.find("is not the known FP16 file") != std::string::npos));
    fresh(root, "first");   // (known files in all three: RX_VK_DLSS_DIR's first, as NGX searches)
    for (const fs::path& d : {envdir, game / "ngx", local / "Longshot" / "ngx"}) put(fp16(d), model);
    CHECK((nr_fp16_runtime() == fp16(envdir)));
    CHECK((writable(fp16(game / "ngx")) && writable(fp16(local / "Longshot" / "ngx"))));   // (only the one taken is held)
    game = fs::path("relative");   // (no game folder: nothing)
    CHECK((nr_fp16_runtime().empty()));
}

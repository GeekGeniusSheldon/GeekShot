// The screenshots' PNG writer on Windows (vk_replay.cpp crc32, write_png_file, write_png, cut) with the real file system:
// a full shot (write_png, no staged path: the mod API's gfx.screenshot) lands at a UTF-8 path whose folder the ANSI code
// page cannot name, whole. Runs on Windows only: on Linux a path is bytes and the narrow calls already take UTF-8.
// RX_VK_SHOTS' unset and empty values are checked each in a process of its own (self_run_all.h): an empty value is in
// the process block, which this process's C runtime does not see, and shot_directory() reads the variable once.
#define _CRT_SECURE_NO_WARNINGS
#include "check.h"
#include "self_run_all.h"
#include "std_all.h"
#include <cerrno>
#include <exception>
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "gpu/vk/vk_paths.h"
#endif

void logf(const char*, ...) {}

#include "cut/png_writer.inc"
#ifdef _WIN32
#include "cut/shot_directory.inc"
#endif

static std::string utf8(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    return std::string(bytes.begin(), bytes.end());
}

// (closed before the next write: a handle left open on the destination stops its replacement on Windows)
static std::vector<uint8_t> read_bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

TEST_CASE("a full shot is written at a UTF-8 path outside the ANSI code page") {
    TempDir tmp;
    const auto folder = tmp.path / std::filesystem::path(u8"capture-\uD64D\uAE38\uB3D9");
    std::filesystem::create_directory(folder);
    const auto target = folder / "capture.png";
    std::vector<uint8_t> rgba(4 * 4 * 4);
    for (size_t i = 0; i < rgba.size(); i += 4) rgba[i] = uint8_t(i), rgba[i + 1] = 73, rgba[i + 2] = 211, rgba[i + 3] = 255;
    CHECK(write_png(utf8(target).c_str(), rgba.data(), 4, 4));
    CHECK(std::filesystem::exists(target));
    const std::vector<uint8_t> written = read_bytes(target);
    CHECK(written.size() > 8);
    CHECK((written.size() >= 8 && written[0] == 0x89 && written[1] == 'P' && written[2] == 'N' && written[3] == 'G'));
    // (a second shot to the same destination replaces it: MOVEFILE_REPLACE_EXISTING, kept)
    CHECK(write_png(utf8(target).c_str(), rgba.data(), 2, 2));
    const std::vector<uint8_t> replaced = read_bytes(target);
    // (the second picture's own header: IHDR's width and height, big-endian at bytes 16 and 20, are 2)
    CHECK((replaced.size() > 24 && replaced[0] == 0x89 && replaced[12] == 'I' && replaced[19] == 2 && replaced[23] == 2));
    CHECK(replaced != written);
}

#ifdef _WIN32
// (RX_VK_SHOTS as a process starts with it: unset is no folder; an empty one is an empty folder, not unset)
static int run_case(const std::string& name) {
    const auto dir = mkwvk::env_path("RX_VK_SHOTS");
    if (name == "unset") return !dir.has_value() && !shot_directory() ? 0 : 1;
    if (name == "empty") return dir.has_value() && dir->empty() && shot_directory() && !*shot_directory() ? 0 : 1;
    return 2;
}

TEST_CASE("a capture folder named in the environment is read as UTF-8, whatever the ANSI code page") {
    TempDir tmp;
    const std::filesystem::path folder = tmp.path / std::filesystem::path(L"capture-\uD64D\uAE38\uB3D9");
    std::filesystem::create_directory(folder);
    // (unset and empty, each a process with its own environment block: what Windows keeps is wide text, which a
    // process without the UTF-8 manifest gets back from getenv in its ANSI code page, so the shot landed somewhere
    // else, or nowhere)
    for (const SelfCase& c : {SelfCase{"unset", {"RX_VK_SHOTS"}}, SelfCase{"empty", {"RX_VK_SHOTS="}}}) {
        const SelfRun r = run_self_env(c);
        CAPTURE(c.name);
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
    // (the folder's own name: set wide, as Windows keeps it, and read back by shot_directory as UTF-8)
    const wchar_t* old = _wgetenv(L"RX_VK_SHOTS");
    const std::wstring saved = old ? old : L"";
    const bool had = old != nullptr;
    _wputenv_s(L"RX_VK_SHOTS", folder.c_str());
    const char* dir = shot_directory();
    REQUIRE(dir != nullptr);
    const std::string target = std::string(dir) + "/capture.png";
    std::vector<uint8_t> rgba(4 * 4 * 4, 255);
    CHECK(write_png(target.c_str(), rgba.data(), 2, 2));
    CHECK(std::filesystem::exists(folder / "capture.png"));
    // (the variable's old value back: an empty one is the block's, which _wputenv_s cannot set)
    _wputenv_s(L"RX_VK_SHOTS", had ? saved.c_str() : L"");
    if (had && saved.empty()) SetEnvironmentVariableW(L"RX_VK_SHOTS", L"");
}
#endif
LS_SELF_MAIN(run_case)

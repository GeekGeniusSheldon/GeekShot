// The confined Windows game finds DLSS's runtimes in the player's own %LOCALAPPDATA%\\Longshot\\ngx (the builder names it in
// LONGSHOT_SANDBOX_NGX): vk_dlss.cpp runtime_dirs and vk_dlssg.cpp dlss_runtime_folders, cut, their Windows side.
#include "check.h"
#include "std_all.h"
#include <filesystem>
namespace fs = std::filesystem;
static std::map<std::wstring, std::wstring> env;
static const wchar_t* test_wgetenv(const wchar_t* n) { return env.count(n) ? env[n].c_str() : nullptr; }
static fs::path env_path(const wchar_t* n) { const wchar_t* e = test_wgetenv(n); return e && *e ? fs::path(e) : fs::path(); }
#define _WIN32 1
#define _wgetenv test_wgetenv
#include "cut/dlss_runtime_dirs.inc"
#include "cut/dlssg_runtime_folders.inc"
static std::string joined(const fs::path& p) {   // (the lists join with Windows' separator, kept as a character here)
    std::string s = p.string();
    for (char& c : s) if (c == '\\') c = '/';
    return s;
}
template <class T> static bool holds(const std::vector<T>& v, const std::string& want) {
    for (const auto& d : v)
        if (joined(fs::path(d)) == want) return true;
    return false;
}
TEST_CASE("NGX's and Streamline's folders hold the player's own ngx folder, confined (LONGSHOT_SANDBOX_NGX) and not") {
    env = {{L"LOCALAPPDATA", L"/AC"}, {L"LONGSHOT_SANDBOX_NGX", L"/real/Longshot/ngx"}};
    CHECK(holds(runtime_dirs(fs::path("/game")), "/real/Longshot/ngx"));
    CHECK(holds(dlss_runtime_folders(L"/game"), "/real/Longshot/ngx"));
    env = {{L"LOCALAPPDATA", L"/home"}};
    CHECK(holds(runtime_dirs(fs::path("/game")), "/home/Longshot/ngx"));
    CHECK(holds(dlss_runtime_folders(L"/game"), "/home/Longshot/ngx"));
}

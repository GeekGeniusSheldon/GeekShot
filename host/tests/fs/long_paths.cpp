// Windows: the confined game's file layer (host/hos_file_windows.c whole_utf8) hands the builder a path under the
// extended-length prefix (Rust's past MAX_PATH) in its plain form, as a drive's or a share's; devices, pipes and the
// console are never the builder's. (A profile past 260 characters read nothing: "Access is denied".)
#include "check.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define SBXW_PATH_MAX 1024
#include "cut/fs_whole_utf8.inc"

TEST_CASE("each path form") {
    const std::pair<const wchar_t*, const char*> cases[] = {
        {L"\\\\?\\C:\\Long\\profile\\settings\\settings.toml", "C:\\Long\\profile\\settings\\settings.toml"},
        {L"\\\\?\\UNC\\nas\\games\\profile\\profile.json", "\\\\nas\\games\\profile\\profile.json"},
        {L"C:\\Long\\profile\\profile.json", "C:\\Long\\profile\\profile.json"},
        {L"\\\\nas\\games\\profile\\profile.json", "\\\\nas\\games\\profile\\profile.json"},
        {L"\\\\.\\pipe\\longshot", nullptr}, {L"\\\\?\\Volume{1234}\\x", nullptr}, {L"CONOUT$", nullptr}};
    for (auto [w, want] : cases) {
        CAPTURE(want);
        char out[SBXW_PATH_MAX * 4] = {};
        const int ok = whole_utf8(w, out, sizeof out);
        CHECK(ok == (want != nullptr));
        if (want && ok) CHECK(std::string(out) == want);
    }
}

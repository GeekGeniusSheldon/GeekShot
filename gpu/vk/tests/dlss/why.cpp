// Why the Insert menu says DLSS does not run (vk_dlss.cpp ngx_init_locked and vk_dlss.h's DlssWhy, cut; the lines from
// api services/renderer_reasons.rs): a player's RTX 3080 was told it needs an RTX GPU whatever NGX answered. The line for
// each way NGX's start goes, with DLSS's runtime there and not; NGX saying the system is unsupported is the GPU's line.
#include "check.h"
#include "std_all.h"
#include <filesystem>
#include <fstream>
#include <string_view>
#include "gpu/vk/dlss_checks.h"
#include <regex>
using namespace mkwvk;
namespace fs = std::filesystem;
#include "cut/dlss_why_enum.inc"
std::atomic<int> g_why{-1};
// ---- a stand-in NGX (the results' values are nvsdk_ngx_defs.h's)
enum NVSDK_NGX_Result : unsigned {
    NVSDK_NGX_Result_Success = 1, NVSDK_NGX_Result_FAIL_FeatureNotSupported = 0xBAD00001u,
    NVSDK_NGX_Result_FAIL_PlatformError = 0xBAD00002u, NVSDK_NGX_Result_FAIL_FeatureNotFound = 0xBAD00004u,
    NVSDK_NGX_Result_FAIL_OutOfDate = 0xBAD0000Cu
};
bool NVSDK_NGX_FAILED(NVSDK_NGX_Result r) { return ((unsigned)r & 0xFFF00000u) == 0xBAD00000u; }
struct NVSDK_NGX_Parameter {};
struct NVSDK_NGX_FeatureCommonInfo {
    struct { const wchar_t** Path; unsigned Length; } PathListInfo;
    struct { void (*LoggingCallback)(); int MinimumLoggingLevel; bool DisableOtherLoggingSinks; } LoggingInfo;
};
enum { NVSDK_NGX_LOGGING_LEVEL_OFF, NVSDK_NGX_LOGGING_LEVEL_ON, NVSDK_NGX_ENGINE_TYPE_CUSTOM };
#define NVSDK_NGX_Parameter_SuperSampling_Available "available"
#define NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver "needs_driver"
#define NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor "major"
#define NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor "minor"
#define NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult "init"
NVSDK_NGX_Result start_answer, caps_answer;
int available, needs_driver_now;
unsigned init_answer;
NVSDK_NGX_Parameter block_of_ngx;
NVSDK_NGX_Result NVSDK_NGX_VULKAN_Init_with_ProjectID(const char*, int, const char*, const wchar_t*, void*, void*, void*,
                                                      void*, void*, NVSDK_NGX_FeatureCommonInfo*) { return start_answer; }
NVSDK_NGX_Result NVSDK_NGX_VULKAN_GetCapabilityParameters(NVSDK_NGX_Parameter** p) { return *p = &block_of_ngx, caps_answer; }
NVSDK_NGX_Result NVSDK_NGX_VULKAN_AllocateParameters(NVSDK_NGX_Parameter** p) {
    return *p = &block_of_ngx, NVSDK_NGX_Result_Success;
}
void NVSDK_NGX_Parameter_GetI(NVSDK_NGX_Parameter*, const char* key, int* v) {
    *v = !strcmp(key, "available") ? available : !strcmp(key, "needs_driver") ? needs_driver_now : (int)init_answer;
}
void NVSDK_NGX_Parameter_GetUI(NVSDK_NGX_Parameter*, const char*, unsigned* v) { *v = 0; }
// ---- the renderer's
struct State { bool ngx_tried = false, ngx_ok = false; NVSDK_NGX_Parameter *caps = nullptr, *params = nullptr; };
State the_state;
State& st() { return the_state; }
struct { void *instance = nullptr, *physical = nullptr, *device = nullptr; } dev;
void* instance_proc() { return nullptr; }
void* vkGetDeviceProcAddr = nullptr;
void ngx_log() {}
// (NGX's own lines, kept for the log of a start that failed: what ngx_init_locked sets and calls of them)
std::mutex g_ngx_log_mu;
bool g_ngx_live = false;
void ngx_log_failed(const char*) {}
void ngx_log_started() {}
bool streamline = false;
bool dlssg_loaded() { return streamline; }
int env_switch(const char*) { return -1; }
fs::path game_folder;
fs::path game_dir() { return game_folder; }
std::string shown(const fs::path& p) { return p.string(); }
std::wstring wide(const fs::path& p) { return p.wstring(); }
std::vector<fs::path> runtime_dirs(const fs::path& game) { return {game / "ngx"}; }
std::string said;
template <class... A> void logf(const char* f, A... a) {
    char b[2048];
    snprintf(b, sizeof b, f, a...);
    said = b;
}
#ifdef _WIN32
constexpr const char* kRuntime = "nvngx_dlss.dll";
constexpr const fs::path::value_type* kRuntimeName = L"nvngx_dlss.dll";
#else
constexpr const char* kRuntime = "libnvidia-ngx-dlss.so";
constexpr const fs::path::value_type* kRuntimeName = "libnvidia-ngx-dlss.so";
#endif
constexpr const char* kProjectId = "test";
#include "cut/dlss_ngx_init.inc"
// (the renderer says "dlss:<DlssWhy>"; the game holds each code's text: api services/renderer_reasons.rs)
std::map<int, std::string> reasons() {
    std::map<int, std::string> out;
    const std::string rs = read_repo_file("game/crates/api/src/services/renderer_reasons.rs");
    const std::regex pair("\\(\\s*\"dlss:(\\d+)\",\\s*\"((?:[^\"\\\\]|\\\\.)*)\",?\\s*\\)");
    for (auto it = std::sregex_iterator(rs.begin(), rs.end(), pair); it != std::sregex_iterator(); ++it) {
        std::string text, raw = (*it)[2];
        for (size_t i = 0; i < raw.size(); i++) text += raw[i] == '\\' && i + 1 < raw.size() ? raw[++i] : raw[i];
        out[std::stoi((*it)[1])] = text;
    }
    return out;
}
const char* dlss_why_text(int why) {
    static const std::map<int, std::string> lines = reasons();
    const auto at = lines.find(why);
    return at == lines.end() ? nullptr : at->second.c_str();
}

/// The line the menu shows ("" when DLSS runs)
std::string line() {
    the_state = State{}, g_why = -1;
    said.clear();
    ngx_init_locked();
    const char* t = dlss_why_text(g_why.load());
    return t ? t : "";
}
void need(const char* what, const std::string& got, const char* want) {
    CAPTURE(what);
    CAPTURE(got);
    CAPTURE(want);
    CHECK_FALSE((got.find(want) == std::string::npos || (!*want && !got.empty())));
}
TEST_CASE("why DLSS does not run: each answer of NGX's has its own line") {
    REQUIRE(!reasons().empty());   // (renderer_reasons.rs has DLSS's lines)
    TempDir tmp;
    game_folder = fs::absolute(tmp / "game");
    fs::create_directories(game_folder);
    const char *rtx = "need an NVIDIA RTX GPU", *files = "runtime was not found", *driver = "need a newer NVIDIA driver",
               *start = "NGX could not start DLSS";
    const NVSDK_NGX_Result ok = NVSDK_NGX_Result_Success, platform = NVSDK_NGX_Result_FAIL_PlatformError;
    for (const bool there : {false, true}) {
        // (with no runtime there is no ngx folder at all, as in the sandbox, where the game cannot make it)
        fs::remove_all(game_folder / "ngx");
        std::error_code ec;
        if (there) {
            fs::create_directories(game_folder / "ngx", ec);
            std::ofstream(game_folder / "ngx" / kRuntime) << "x";
        }
        caps_answer = ok, available = 1, needs_driver_now = 0, init_answer = 1, streamline = false;
        start_answer = platform;
        need(there ? "NGX's start failed, the runtime there" : "NGX's start failed, no runtime", line(), there ? start : files);
        CHECK_MESSAGE(said.find("0xbad00002") != std::string::npos, "the log does not hold NGX's answer");
        start_answer = NVSDK_NGX_Result_FAIL_FeatureNotSupported;
        need("NGX: not supported here", line(), rtx);
        start_answer = NVSDK_NGX_Result_FAIL_OutOfDate;
        need("NGX: the driver is older than it needs", line(), driver);
        start_answer = ok, caps_answer = platform;
        need(there ? "no capabilities, the runtime there" : "no capabilities, no runtime", line(), there ? start : files);
        caps_answer = ok, available = 0, init_answer = (unsigned)NVSDK_NGX_Result_FAIL_FeatureNotSupported;
        need(there ? "not available: not supported" : "not available, no runtime", line(), there ? rtx : files);
        init_answer = (unsigned)NVSDK_NGX_Result_FAIL_FeatureNotFound;
        // (0xbad00004: the runtime is there and NGX did not load it, as with the sandbox before #3061)
        need(there ? "not available: NGX did not load the runtime" : "not found, no runtime", line(), there ? start : files);
        streamline = true;
        need("not found, under Streamline", line(), files);
        streamline = false, needs_driver_now = 1;
        need("not available: an older driver", line(), driver);
        needs_driver_now = 0, available = 1;
        need("DLSS runs", line(), "");
    }
    // (a name that only starts as the runtime's, or a folder of its name, is not the runtime; a version after it is, on Linux)
    const auto only = [&](const std::string& name, bool folder) {
        fs::remove_all(game_folder / "ngx");
        fs::create_directories(folder ? game_folder / "ngx" / name : game_folder / "ngx");
        if (!folder) std::ofstream(game_folder / "ngx" / name) << "x";
        available = 0, init_answer = (unsigned)NVSDK_NGX_Result_FAIL_FeatureNotFound;
        return line();
    };
    const std::string runtime = kRuntime;
    for (const char* more : {".bak", ".old", ".310.bak", "x"}) need(more, only(runtime + more, false), files);
    need("a folder", only(runtime, true), files);
    need("the runtime's own name", only(runtime, false), start);
#ifdef _WIN32
    need("the name in capitals", only("NVNGX_DLSS.DLL", false), start);
    need("Windows: a version after it", only(runtime + ".310", false), files);
#else
    need("a version", only(runtime + ".310.9.16", false), start);
    need("one number", only(runtime + ".1", false), start);
    for (const char* more : {".", ".310.", "..1"}) need(more, only(runtime + more, false), files);
#endif
}

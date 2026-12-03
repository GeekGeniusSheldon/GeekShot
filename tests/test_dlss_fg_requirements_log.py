"""NGX's own lines when it does not say which device extensions DLSS Frame Generation needs (gpu/vk/vk_dlss.cpp
dlss_fg_device_extensions), game-free.

A player's RTX 3060 Ti in the Windows sandbox had no DLSS, and the one NVIDIA line of the launcher's log (it stops at
the start-up screen, before DLSS's own start) was "NGX did not say which device extensions it needs (0xbad00001)". 0xbad00001
is NVIDIA's NGX saying the feature is not supported, which it answers both for a GPU frame generation does not run on (an
RTX 30) and when it could not learn the GPU's architecture (NvAPI): the line could not tell them apart, as NGX's own lines
were not asked for. Checked here: NGX is given the log's callback for that query, and when the query fails the lines NGX
said are written to the log under it.

dlss_fg_device_extensions and the log's NGX lines (ngx_log, ngx_log_failed) are cut from the source and compiled with a
stand-in NGX that says a line through the callback it is given.

    python -I -B tests/test_dlss_fg_requirements_log.py [--cxx g++]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import between, block   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

HEAD = r"""
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>
namespace fs = std::filesystem;
#define NVSDK_CONV
// ---- a stand-in Vulkan and NGX (the results' values are nvsdk_ngx_defs.h's)
struct VkExtensionProperties { char extensionName[256]; uint32_t specVersion; };
#define VK_NVX_BINARY_IMPORT_EXTENSION_NAME "VK_NVX_binary_import"
#define VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME "VK_NVX_image_view_handle"
enum NVSDK_NGX_Result : unsigned {
    NVSDK_NGX_Result_Success = 1, NVSDK_NGX_Result_FAIL_FeatureNotSupported = 0xBAD00001u
};
bool NVSDK_NGX_FAILED(NVSDK_NGX_Result r) { return ((unsigned)r & 0xFFF00000u) == 0xBAD00000u; }
enum NVSDK_NGX_Logging_Level { NVSDK_NGX_LOGGING_LEVEL_OFF, NVSDK_NGX_LOGGING_LEVEL_ON };
enum NVSDK_NGX_Feature { NVSDK_NGX_Feature_FrameGeneration = 11 };
typedef void (*NVSDK_NGX_AppLogCallback)(const char*, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature);
struct NVSDK_NGX_FeatureCommonInfo {
    struct { const wchar_t* const* Path; unsigned Length; } PathListInfo;
    void* InternalData;
    struct { NVSDK_NGX_AppLogCallback LoggingCallback; NVSDK_NGX_Logging_Level MinimumLoggingLevel;
             bool DisableOtherLoggingSinks; } LoggingInfo;
};
enum { NVSDK_NGX_Version_API = 0x15, NVSDK_NGX_Application_Identifier_Type_Project_Id = 1, NVSDK_NGX_ENGINE_TYPE_CUSTOM = 1 };
struct NVSDK_NGX_FeatureDiscoveryInfo {
    unsigned SDKVersion; NVSDK_NGX_Feature FeatureID;
    struct { int IdentifierType;
             union { struct { const char* ProjectId; int EngineType; const char* EngineVersion; } ProjectDesc; } v; } Identifier;
    const wchar_t* ApplicationDataPath; const NVSDK_NGX_FeatureCommonInfo* FeatureInfo;
};
NVSDK_NGX_Result answer;
NVSDK_NGX_Result NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(void*, void*, const NVSDK_NGX_FeatureDiscoveryInfo* d,
                                                                         uint32_t* n, VkExtensionProperties** props) {
    // (NGX says why through the callback it was given, if any: "unsupported hw detected" is _nvngx.dll's own line)
    if (d->FeatureInfo && d->FeatureInfo->LoggingInfo.LoggingCallback)
        d->FeatureInfo->LoggingInfo.LoggingCallback("error: unsupported hw detected\n", NVSDK_NGX_LOGGING_LEVEL_ON,
                                                    NVSDK_NGX_Feature_FrameGeneration);
    *n = 0, *props = nullptr;
    return answer;
}
// ---- the renderer's
struct { void *instance = (void*)1, *physical = (void*)1; } dev;
bool fg_possible() { return true; }
fs::path game_dir() { return fs::current_path(); }
std::wstring wide(const fs::path& p) { return p.wstring(); }
std::vector<fs::path> runtime_dirs(const fs::path& game) { return {game / "ngx"}; }
constexpr const char* kProjectId = "test";
std::string said;
template <class... A> void logf(const char* f, A... a) {
    char b[2048];
    snprintf(b, sizeof b, f, a...);
    said += b, said += "\n";
}
@LOG@
@FG@
"""

MAIN = r"""
int main() {
    int bad = 0;
    std::vector<VkExtensionProperties> all(2);
    strcpy(all[0].extensionName, VK_NVX_BINARY_IMPORT_EXTENSION_NAME);
    strcpy(all[1].extensionName, VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME);
    std::vector<const char*> want;
    answer = NVSDK_NGX_Result_FAIL_FeatureNotSupported;
    dlss_fg_device_extensions(want, all);
    if (said.find("0xbad00001") == std::string::npos) printf("FAIL: the log does not hold NGX's answer:\n%s", said.c_str()), bad++;
    if (said.find("ngx: error: unsupported hw detected") == std::string::npos)
        printf("FAIL: the query failed and the log does not hold NGX's own line:\n%s", said.c_str()), bad++;
    // (a query that succeeds writes none of NGX's lines: they stay kept, for a later start that fails)
    said.clear();
    answer = NVSDK_NGX_Result_Success;
    dlss_fg_device_extensions(want, all);
    if (said.find("ngx: ") != std::string::npos) printf("FAIL: NGX's lines written though the query succeeded:\n%s", said.c_str()), bad++;
    if (!bad) puts("DLSS Frame Gen's requirements: a failed query logs NGX's own lines");
    return bad != 0;
}
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cxx", default="g++")
    a = ap.parse_args()
    dlss = (VK / "vk_dlss.cpp").read_text(encoding="utf-8")
    log = between(dlss, "constexpr size_t kNgxKept", "namespace fs = std::filesystem;")
    fg = block(dlss, "void dlss_fg_device_extensions(std::vector<const char*>& want,")
    with tempfile.TemporaryDirectory(prefix="dlss-fg-log-") as tmp:
        src, exe = Path(tmp) / "fglog.cpp", Path(tmp) / "fglog.exe"
        src.write_text(HEAD.replace("@LOG@", log).replace("@FG@", fg) + MAIN, encoding="utf-8")
        # (one image, -static on Windows: the compiler's own runtime is not beside the test)
        cmd = [a.cxx, "-std=c++20", "-O0", "-w", str(src), "-o", str(exe)]
        subprocess.run(cmd + (["-static"] if sys.platform == "win32" else []), check=True)
        return subprocess.run([str(exe)], cwd=tmp).returncode


if __name__ == "__main__":
    sys.exit(main())

// When NGX does not say which device extensions DLSS Frame Generation needs (vk_dlss.cpp dlss_fg_device_extensions, cut),
// its own lines are written to the log under the failure: 0xbad00001 alone could not tell an RTX 30 from NvAPI failing
// to learn the GPU's architecture. A stand-in NGX says a line through the callback it is given.
#include "check.h"
#include "std_all.h"
#include <filesystem>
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
#include "cut/dlss_ngx_log.inc"
#include "cut/dlss_fg_device_extensions.inc"

TEST_CASE("a failed DLSS FG requirements query logs NGX's own lines") {
    std::vector<VkExtensionProperties> all(2);
    strcpy(all[0].extensionName, VK_NVX_BINARY_IMPORT_EXTENSION_NAME);
    strcpy(all[1].extensionName, VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME);
    std::vector<const char*> want;
    answer = NVSDK_NGX_Result_FAIL_FeatureNotSupported;
    dlss_fg_device_extensions(want, all);
    CAPTURE(said);
    CHECK_MESSAGE(said.find("0xbad00001") != std::string::npos, "the log does not hold NGX's answer");
    CHECK_MESSAGE(said.find("ngx: error: unsupported hw detected") != std::string::npos,
                  "the query failed and the log does not hold NGX's own line");
    // (a query that succeeds writes none of NGX's lines: they stay kept, for a later start that fails)
    said.clear();
    answer = NVSDK_NGX_Result_Success;
    dlss_fg_device_extensions(want, all);
    CHECK_MESSAGE(said.find("ngx: ") == std::string::npos, "NGX's lines written though the query succeeded");
}

// load_global (vk_main.cpp, cut, its Windows side over Win32 stand-ins with an NVIDIA DriverStore package not in use)
// leaves the choice of driver to the system's loader: no VK_ICD_FILENAMES or the like set (the loader would then list no
// GPU when that file is not the driver in use: #821, #1312, since #637), and vulkan-1.dll from System32 only.
#include "check.h"
#include "std_all.h"
#ifndef _WIN32
#define _WIN32 1   // (the function's Windows branch, on any OS: the Win32 calls are the stand-ins below)
#endif
typedef void* HANDLE;
typedef void* HMODULE;
typedef unsigned long DWORD;
typedef int BOOL;
typedef void (*FARPROC)(void);
#define MAX_PATH 260
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
struct WIN32_FIND_DATAA { DWORD dwFileAttributes; char cFileName[MAX_PATH]; };
static const char* const kStore[] = {"nv_dispi.inf_amd64_0a1b2c3d4e5f6a7b", "nvhda.inf_amd64_1122334455667788"};
static size_t g_next;
static std::vector<std::string> g_env_set;   // (every NAME=VALUE the code set)
static std::string g_loaded;
static DWORD g_load_flags;
HANDLE FindFirstFileA(const char*, WIN32_FIND_DATAA* fd) {
    g_next = 0;
    fd->dwFileAttributes = FILE_ATTRIBUTE_DIRECTORY;
    std::snprintf(fd->cFileName, MAX_PATH, "%s", kStore[g_next++]);
    return (HANDLE)(intptr_t)1;
}
BOOL FindNextFileA(HANDLE, WIN32_FIND_DATAA* fd) {
    if (g_next >= sizeof kStore / sizeof *kStore) return 0;
    fd->dwFileAttributes = FILE_ATTRIBUTE_DIRECTORY;
    std::snprintf(fd->cFileName, MAX_PATH, "%s", kStore[g_next++]);
    return 1;
}
BOOL FindClose(HANDLE) { return 1; }
DWORD GetFileAttributesA(const char* path) {   // (every package's nv-vk64.json is there)
    return std::strstr(path, "nv-vk64.json") ? 0x20 : INVALID_FILE_ATTRIBUTES;
}
BOOL SetEnvironmentVariableA(const char* name, const char* value) {
    g_env_set.push_back(std::string(name) + "=" + (value ? value : ""));
    return 1;
}
HMODULE LoadLibraryExA(const char* name, HANDLE, DWORD flags) {
    g_loaded = name;
    g_load_flags = flags;
    return (HMODULE)(intptr_t)1;
}
typedef void (*PFN_vkVoidFunction)(void);
typedef PFN_vkVoidFunction (*PFN_vkGetInstanceProcAddr)(void*, const char*);
typedef PFN_vkVoidFunction PFN_vkCreateInstance;
#define VKX_GLOBAL(X) X(vkCreateInstance)
static void fake_create_instance(void) {}
namespace mkwvk { static PFN_vkGetInstanceProcAddr dlssg_load() { return nullptr; } }
static PFN_vkVoidFunction fake_gipa(void*, const char* name) {
    return std::strcmp(name, "vkCreateInstance") ? nullptr : fake_create_instance;
}
FARPROC GetProcAddress(HMODULE, const char* name) {
    return std::strcmp(name, "vkGetInstanceProcAddr") ? nullptr : (FARPROC)fake_gipa;
}
static PFN_vkGetInstanceProcAddr get_instance_proc;
PFN_vkCreateInstance vkCreateInstance;
struct Host { uintptr_t (*vulkan_loader_proc)(); };
namespace mkwvk { const Host* host = nullptr; }
#include "cut/driver_choice_load_global.inc"

TEST_CASE("no Vulkan driver variable set; vulkan-1.dll from System32") {
    const char* const vars[] = {"VK_ICD_FILENAMES", "VK_DRIVER_FILES", "VK_ADD_DRIVER_FILES", "VK_LOADER_DRIVERS_SELECT",
                                "VK_LOADER_DRIVERS_DISABLE"};
    ScopedEnv a(vars[0], nullptr), b(vars[1], nullptr), c(vars[2], nullptr), d(vars[3], nullptr), e(vars[4], nullptr);
    REQUIRE(load_global());
    for (const char* v : vars) {
        CAPTURE(v);
        CHECK(!std::getenv(v));
        for (const std::string& s : g_env_set) CHECK(s.rfind(std::string(v) + "=", 0) != 0);
    }
    CHECK(g_loaded == "vulkan-1.dll");
    CHECK((g_load_flags & LOAD_LIBRARY_SEARCH_SYSTEM32));
}

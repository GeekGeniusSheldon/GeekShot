// load_global (vk_main.cpp, Windows side): Vulkan is loaded through the executable's resolver; an old host without one
// falls back to System32's vulkan-1.dll; a resolver that fails is not bypassed; NVIDIA Streamline's loader, once started,
// is the only one asked.
#include "check.h"
#include "std_all.h"
#define _WIN32 1
using HMODULE = void*;
using PFN_vkGetInstanceProcAddr = void* (*)(void*, const char*);
using PFN_vkCreateInstance = void (*)();
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x800
#define VKX_GLOBAL(X) X(vkCreateInstance)
static int direct_loads, host_resolves, streamline_loads;
static bool streamline_starts;
static void direct_create() {}
static void wrapped_create() {}
static void streamline_create() {}
static void* direct_gipa(void*, const char*) { return reinterpret_cast<void*>(&direct_create); }
static void* wrapped_gipa(void*, const char*) { return reinterpret_cast<void*>(&wrapped_create); }
static void* streamline_gipa(void*, const char*) { return reinterpret_cast<void*>(&streamline_create); }
static HMODULE LoadLibraryExA(const char*, void*, unsigned flags) {
    if (flags != LOAD_LIBRARY_SEARCH_SYSTEM32) return nullptr;
    return ++direct_loads, reinterpret_cast<HMODULE>(1);
}
static void* GetProcAddress(HMODULE, const char* name) {
    return std::strcmp(name, "vkGetInstanceProcAddr") ? nullptr : reinterpret_cast<void*>(&direct_gipa);
}
struct Host { uintptr_t (*vulkan_loader_proc)(); };
static uintptr_t resolve() { return ++host_resolves, reinterpret_cast<uintptr_t>(&wrapped_gipa); }
static uintptr_t fail_resolve() { return 0; }
namespace mkwvk {
[[maybe_unused]] static const Host* host;
static PFN_vkGetInstanceProcAddr dlssg_load() { return ++streamline_loads, streamline_starts ? &streamline_gipa : nullptr; }
}
static PFN_vkGetInstanceProcAddr get_instance_proc;
static PFN_vkCreateInstance vkCreateInstance;
#include "cut/device_load_global.inc"

TEST_CASE("the executable's resolver, the old host's fallback, a failed resolve, Streamline's loader") {
    Host h{resolve};
    mkwvk::host = &h;
    CHECK(load_global());
    CHECK((vkCreateInstance == wrapped_create && host_resolves == 1 && direct_loads == 0));
    h.vulkan_loader_proc = nullptr;
    CHECK(load_global());
    CHECK((vkCreateInstance == direct_create && direct_loads == 1));
    h.vulkan_loader_proc = fail_resolve;
    CHECK(!load_global());
    CHECK(direct_loads == 1);
    h.vulkan_loader_proc = resolve;
    streamline_starts = true;
    CHECK(streamline_loads == 3);   // (asked first each time, null so far)
    CHECK(load_global());
    CHECK((vkCreateInstance == streamline_create && host_resolves == 1 && direct_loads == 1));
}

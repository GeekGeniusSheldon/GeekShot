// A renderer and a game side whose UI output differs in size are refused at mkwvk_init, before any UI call.
//
// ui_present (MkwVkHost, vk_api.h) takes the renderer's MkwUiInput and fills its MkwUiOutput (ui_draw.h) before the
// renderer reads the frame's MKW_UI_VERSION. MkwUiOutput grew from 104 to 112 bytes with its `moves` (MKW_UI_VERSION 20): a
// renderer of the build before beside a newer game would hand game_ui_present a 104-byte output on its stack, and the
// game side would write 112. Only the load's version check stands between them, so the change came with a note in vk_api.h (the version is a hash
// of that header's tree, which ui_draw.h is not in). vk_main.cpp's init_body (up to its load_global) and host/rx_backend.c's load_vulkan are cut out and run: a host or a
// renderer of another version is refused, one of its own version is taken.
#include "check.h"
#include "ui_draw.h"
#include "vk_api.h"
#include <cstdio>
#include <cstring>
#include <new>
static constexpr unsigned OLD_PEER = MKWVK_API_VERSION + 1;   // (any other version: the version is a hash, 0 here without the builder; a peer of the build before differs)
static_assert(sizeof(MkwUiOutput) == 112,
              "MkwUiOutput changed size: say so in a comment in vk_api.h (ui_draw.h is no header it includes, so the version hash misses it)");
static int seen = -1;   // (what load_global found: 1 reached)
namespace mkwvk {
const MkwVkHost* host;
static MkwVkHost host_storage;
namespace i18n { const char* (*played_language)(void); }
namespace cxx_escape {
struct Hooks { void (*log)(const char*); void (*out_of_memory)(const char*); void (*fatal)(const char*); };
Hooks g_hooks;
}
void new_refused() {}
void fatal_end(const char*) {}
void logf(const char*, ...) {}
int apply_settings_snapshot(const LsSettings*, const LsSettings*) { return 1; }
}
static bool load_global() { return seen = 1, true; }
static const char* hos_load_error() { return ""; }
typedef unsigned long DWORD;
typedef void* HMODULE;
typedef void* PVOID;
#define MAX_PATH 260
static DWORD GetModuleFileNameA(void*, char* to, DWORD) {
    static const char exe[] = "C:\\game\\longshot.exe";
    std::memcpy(to, exe, sizeof exe);
    return sizeof exe - 1;
}
static int library;
static HMODULE LoadLibraryA(const char*) { return &library; }
static DWORD GetLastError(void) { return 0; }
static void hos_log(const char*, ...) {}
static void hos_start_mark(const char*) {}
static void* InterlockedExchangePointer(PVOID* at, void* v) { void* was = *at; *at = v; return was; }
static MkwVkRenderer peer;   // (what the library's mkwvk_init answers)
static const MkwVkRenderer* peer_init(const MkwVkHost*) { return &peer; }
static void* GetProcAddress(HMODULE, const char* name) {
    return std::strcmp(name, "mkwvk_init") ? nullptr : reinterpret_cast<void*>(peer_init);
}
static HMODULE vk_module;
static void* texture_decoder;
static void *headset_pad_fn, *headset_rumble_fn;
static MkwVkHost vk_host;
#include "cut/load_vulkan.inc"
#include "cut/init_body_version.inc"

    return nullptr;
}

TEST_CASE("a renderer or a host whose MkwUiOutput is 104 bytes (another version) is refused at the load") {
    (void)vk_module, (void)GetLastError;
    MkwVkHost h{};
    h.version = OLD_PEER;
    init_body(&h);
    CHECK_MESSAGE((seen == -1 && !mkwvk::host), "the renderer took a host of another version");
    h.version = MKWVK_API_VERSION;
    init_body(&h);
    CHECK_MESSAGE(seen != -1, "a host of the renderer's own version was refused: the cut stops too early");
    peer.version = OLD_PEER;
    CHECK_MESSAGE(!load_vulkan("longshot_vk.dll"), "the host took a renderer of another version");
    peer.version = MKWVK_API_VERSION;
    CHECK_MESSAGE(load_vulkan("longshot_vk.dll") == &peer, "the host refused a renderer of its own version");
}

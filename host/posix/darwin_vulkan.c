/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Public contracts: dyld(3), dlopen(3), and wiki.libsdl.org/SDL2 (or SDL3)/SDL_Vulkan_LoadLibrary,
   SDL_Vulkan_GetVkGetInstanceProcAddr, SDL_Vulkan_GetInstanceExtensions. No SDL call on the renderer thread.
   The Vulkan loader's VK_DRIVER_FILES: github.com/KhronosGroup/Vulkan-Loader docs/LoaderInterfaceArchitecture.md and
   LoaderDriverInterface.md (a manifest's relative library_path is relative to the manifest's folder). */
#if defined(__APPLE__)
#include "darwin_vulkan.h"
#include "darwin_process.h"
#include "darwin_metal_cache.h"
#include <dlfcn.h>
#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/sysctl.h>

void hos_log(const char *format, ...);

int hos_darwin_vulkan_candidate(unsigned index, const char *configured, const char *exe, char *out, size_t cap) {
    const char *name = NULL;
    if (configured && *configured) {
        if (!index) name = configured;
        else index--;
    }
    int n;
    if (name) n = snprintf(out, cap, "%s", name);
    else {
        const char *slash = exe && exe[0] == '/' ? strrchr(exe, '/') : NULL;
        if (slash && index < 2) {
            name = index ? "libMoltenVK.dylib" : "libvulkan.1.dylib";
            n = snprintf(out, cap, "%.*s%s", (int)(slash + 1 - exe), exe, name);
        } else {
            if (slash) index -= 2;
            if (index) return 0;
            n = snprintf(out, cap, "%s", "libvulkan.1.dylib");
        }
    }
    return n >= 0 && (size_t)n < cap ? 1 : -1;
}

int hos_darwin_vulkan_beside(const char *exe, const char *name, char *out, size_t cap) {
    const char *slash = exe && exe[0] == '/' ? strrchr(exe, '/') : NULL;
    if (!slash) return 0;
    const int n = snprintf(out, cap, "%.*s%s", (int)(slash + 1 - exe), exe, name);
    return n >= 0 && (size_t)n < cap ? 1 : -1;
}

int hos_darwin_vulkan_driver(const char *requested, const char *user_files, int arm64, int os_major, int has_kosmickrisp,
                             int has_moltenvk, const char **why) {
    /* MoltenVK unless RX_VK_DRIVER=kosmickrisp: on KosmicKrisp start #20 compiled 244 of the 38,809 pipelines in 14 minutes,
       where MoltenVK's whole precompile took 626 s (#19). KosmicKrisp needs Metal 4: Apple silicon and macOS 26 or later
       (LunarG SDK 1.4.363 getting started); no x86_64 slice. That range only words the log here; it chooses nothing */
    const int kosmickrisp_runs = arm64 && os_major >= 26;
    if (requested && *requested) {
        if (!strcmp(requested, "kosmickrisp") && has_kosmickrisp) {
            *why = kosmickrisp_runs ? "RX_VK_DRIVER=kosmickrisp" : "RX_VK_DRIVER=kosmickrisp, outside its Apple silicon and macOS 26";
            return HOS_DARWIN_VK_KOSMICKRISP;
        }
        if (!strcmp(requested, "moltenvk") && has_moltenvk) {
            *why = "RX_VK_DRIVER=moltenvk";
            return HOS_DARWIN_VK_MOLTENVK;
        }
    }
    if (user_files && *user_files) {
        *why = "VK_DRIVER_FILES or VK_ICD_FILENAMES is set";
        return HOS_DARWIN_VK_LOADER;
    }
    if (has_moltenvk) {
        *why = "default; RX_VK_DRIVER=kosmickrisp to measure KosmicKrisp";
        return HOS_DARWIN_VK_MOLTENVK;
    }
    if (has_kosmickrisp) {   /* (never the loader's search of system folders while a packaged driver is there) */
        *why = kosmickrisp_runs ? "the only packaged driver" : "the only packaged driver, outside its Apple silicon and macOS 26";
        return HOS_DARWIN_VK_KOSMICKRISP;
    }
    *why = "no driver manifest beside the executable";
    return HOS_DARWIN_VK_LOADER;
}

/* The executable's own path, links resolved (the packaged layout keeps its libraries and manifests beside it):
   darwin_process.c's, empty when it is not known */
static void executable_path(char exe[PATH_MAX]) {
    if (darwin_executable_path(exe, PATH_MAX) != 0) exe[0] = 0;
}

/* Before the loader is loaded, and so before it reads VK_DRIVER_FILES: the packaged driver's manifest, never a system one */
static pthread_once_t driver_once = PTHREAD_ONCE_INIT;
static void choose_driver(void) {
    char exe[PATH_MAX] = "", manifest[2][PATH_MAX];
    executable_path(exe);
    int packaged[2];
    const char *const names[2] = {HOS_DARWIN_VK_KOSMICKRISP_ICD, HOS_DARWIN_VK_MOLTENVK_ICD};
    for (int i = 0; i < 2; i++) {
        struct stat st;
        packaged[i] = hos_darwin_vulkan_beside(exe, names[i], manifest[i], sizeof manifest[i]) == 1 &&
                      stat(manifest[i], &st) == 0 && S_ISREG(st.st_mode);
    }
    char version[32] = "";
    size_t size = sizeof version;
    if (sysctlbyname("kern.osproductversion", version, &size, NULL, 0) != 0) version[0] = 0;
#if defined(__arm64__) || defined(__aarch64__)
    const int arm64 = 1;
#else
    const int arm64 = 0;
#endif
    const char *files = getenv("VK_DRIVER_FILES");
    if (!files || !*files) files = getenv("VK_ICD_FILENAMES");
    const char *requested = getenv("RX_VK_DRIVER");
    const char *why = "";
    const int driver = hos_darwin_vulkan_driver(requested, files, arm64, atoi(version), packaged[0], packaged[1], &why);
    if (requested && *requested && strncmp(why, "RX_VK_DRIVER=", 13) != 0)
        hos_log("vk: RX_VK_DRIVER=%s not used: kosmickrisp or moltenvk, with its manifest beside the executable", requested);
    if (driver == HOS_DARWIN_VK_LOADER) {
        hos_log("vk: Vulkan driver: none chosen here (%s)", why);
        return;
    }
    const char *chosen = manifest[driver == HOS_DARWIN_VK_KOSMICKRISP ? 0 : 1];
    /* Once, before any Vulkan library is loaded; the loader reads it when it looks for drivers */
    if (setenv("VK_DRIVER_FILES", chosen, 1) != 0) {
        hos_log("vk: cannot set VK_DRIVER_FILES to %s", chosen);
        return;
    }
    hos_log("vk: Vulkan driver: %s (%s): VK_DRIVER_FILES=%s", driver == HOS_DARWIN_VK_KOSMICKRISP ? "KosmicKrisp" : "MoltenVK", why,
            chosen);
}
void hos_darwin_vulkan_choose_driver(void) {
    pthread_once(&driver_once, choose_driver);
}

/* RX_VK_METAL_CACHE_DIR (darwin_metal_cache.h): asked once by main(), after longshot_env.txt (which may set it) and before SDL,
   the Vulkan library or any other thread; checked by the renderer once its device is made (MkwVkHost.metal_cache_check), on a
   thread started after the ask */
static DarwinMetalCacheAsked metal_cache_asked;
void hos_darwin_metal_cache_ask(void) { metal_cache_asked = darwin_metal_cache_ask(darwin_metal_cache_system(), hos_log); }
void hos_darwin_metal_cache_check(void) { darwin_metal_cache_check(&metal_cache_asked, hos_log); }

static pthread_once_t library_once = PTHREAD_ONCE_INIT;
static void *library;
static char library_path[PATH_MAX];
static void choose_library(void) {
    char exe[PATH_MAX] = "";
    executable_path(exe);
    const char *configured = getenv("RX_VK_LIBRARY");
    hos_darwin_vulkan_choose_driver();   /* (main() made it already, before any other thread: setenv) */
    for (unsigned i = 0;; i++) {
        char path[PATH_MAX];
        const int candidate = hos_darwin_vulkan_candidate(i, configured, exe, path, sizeof path);
        if (!candidate) break;
        if (candidate < 0) { hos_log("vk: Vulkan library candidate %u is too long", i); continue; }
        void *m = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (!m) { hos_log("vk: cannot load Vulkan library %s: %s", path, dlerror()); continue; }
        void *proc = dlsym(m, "vkGetInstanceProcAddr");
        if (!proc) {
            hos_log("vk: Vulkan library %s is missing vkGetInstanceProcAddr", path);
            dlclose(m);
            continue;
        }
        Dl_info info;
        const char *loaded = dladdr(proc, &info) && info.dli_fname ? info.dli_fname : path;
        if (strlen(loaded) >= sizeof library_path) {
            hos_log("vk: loaded Vulkan library path is too long");
            dlclose(m);
            continue;
        }
        memcpy(library_path, loaded, strlen(loaded) + 1);
        library = m;
        hos_log("vk: Vulkan library: %s", library_path);
        return;
    }
    hos_log("vk: no Vulkan library: set RX_VK_LIBRARY to a loader or MoltenVK dylib for this architecture");
}
void *hos_darwin_vulkan_library(void) {
    pthread_once(&library_once, choose_library);
    return library;
}

static void *sdl;
static int sdl_version, sdl_vulkan_loaded;
static uint32_t extension_count;
static const char *const *extension_names;
void hos_darwin_vulkan_sdl(void *module, int version) {
    sdl = module;
    sdl_version = version;
}
static const char *sdl_error(void) {
    const char *(*error)(void) = sdl ? (const char *(*)(void))dlsym(sdl, "SDL_GetError") : NULL;
    return error ? error() : "SDL is not loaded";
}
int hos_darwin_vulkan_prepare(void) {
    if (sdl_vulkan_loaded) return 1;
    void *m = hos_darwin_vulkan_library();
    if (!m || !sdl) return 0;
    void *load = dlsym(sdl, "SDL_Vulkan_LoadLibrary");
    void *get_proc = dlsym(sdl, "SDL_Vulkan_GetVkGetInstanceProcAddr");
    void *unload = dlsym(sdl, "SDL_Vulkan_UnloadLibrary");
    if (!load || !get_proc || !unload) {
        hos_log("vk: SDL%d is missing Vulkan loader entrypoints", sdl_version);
        return 0;
    }
    const int ok = sdl_version == 3 ? ((bool (*)(const char *))load)(library_path)
                                    : ((int (*)(const char *))load)(library_path) == 0;
    if (!ok) {
        hos_log("vk: SDL%d cannot load Vulkan library %s: %s", sdl_version, library_path, sdl_error());
        return 0;
    }
    typedef void (*Proc)(void);
    void *proc = sdl_version == 3 ? (void *)((Proc (*)(void))get_proc)() : ((void *(*)(void))get_proc)();
    if (proc != dlsym(m, "vkGetInstanceProcAddr")) {
        hos_log("vk: SDL%d and the renderer selected different Vulkan loaders", sdl_version);
        ((void (*)(void))unload)();
        return 0;
    }
    sdl_vulkan_loaded = 1;   /* paired process-lifetime ownership with hos_sdl.c's SDL module */
    return 1;
}
int hos_darwin_vulkan_capture(void *window) {
    if (!window || !sdl_vulkan_loaded) return 0;
    void *query = dlsym(sdl, "SDL_Vulkan_GetInstanceExtensions");
    if (!query) {
        hos_log("vk: SDL%d is missing SDL_Vulkan_GetInstanceExtensions", sdl_version);
        return 0;
    }
    uint32_t n = 0;
    const char *const *names = NULL;
    const char **allocated = NULL;
    if (sdl_version == 3) names = ((const char *const *(*)(uint32_t *))query)(&n);
    else {
        int (*get)(void *, unsigned *, const char **) = (int (*)(void *, unsigned *, const char **))query;
        if (get(window, &n, NULL) && n) {
            allocated = calloc(n, sizeof *allocated);
            if (allocated && get(window, &n, allocated)) names = allocated;
        }
    }
    if (!names || !n) {
        free(allocated);
        hos_log("vk: SDL%d Vulkan instance extensions unavailable: %s", sdl_version, sdl_error());
        return 0;
    }
    /* SDL owns the strings (and SDL3's array); its module is never unloaded. Publish before the renderer thread. */
    extension_names = names;
    extension_count = n;
    return 1;
}
int hos_darwin_vulkan_extensions(uint32_t *count, const char *const **names) {
    *count = extension_count;
    *names = extension_names;
    return extension_count != 0;   /* (headless, --prepare-shaders: no window was made, so no list: 0, as MkwVkHost says) */
}
#endif

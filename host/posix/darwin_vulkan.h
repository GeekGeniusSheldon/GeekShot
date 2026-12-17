/* SPDX-License-Identifier: GPL-3.0-or-later */
/* macOS Vulkan library ownership and SDL's main-thread startup. */
#pragma once
#if defined(__APPLE__)
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* Pure name translation: no search or dlopen. Kept inline because win32_posix.c is also in the renderer. */
static inline int hos_darwin_library_path(const char *name, char *out, size_t cap) {
    if (!name || strlen(name) >= cap) return 0;
    memcpy(out, name, strlen(name) + 1);
    for (char *p = out; *p; p++) if (*p == '\\') *p = '/';
    char *slash = strrchr(out, '/');
    char *base = slash ? slash + 1 : out;
    const char *mapped = NULL;
    static const char *const map[][2] = {{"sdl3.dll", "libSDL3.0.dylib"}, {"sdl2.dll", "libSDL2-2.0.0.dylib"},
                                       {"vulkan-1.dll", "libvulkan.1.dylib"}};
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (!strcasecmp(base, map[i][0])) { mapped = map[i][1]; break; }
    if (mapped) {
        const size_t left = cap - (size_t)(base - out);
        if (strlen(mapped) >= left) return 0;
        memcpy(base, mapped, strlen(mapped) + 1);
    } else {
        const size_t n = strlen(out);
        if (n > 4 && !strcasecmp(out + n - 4, ".dll")) {
            if (!slash || n + 3 > cap) return 0;   /* no Windows system DLLs; .dylib needs two more bytes */
            memcpy(out + n - 4, ".dylib", 7);
        }
    }
    return 1;
}

/* The packaged drivers' loader manifests, beside the executable (the builder writes them when it packages the loader: build-compile icd_manifest). With the
   loader packaged, the one chosen is VK_DRIVER_FILES, so the loader never looks for a system driver. */
#define HOS_DARWIN_VK_KOSMICKRISP_ICD "vulkan_kosmickrisp_icd.json"
#define HOS_DARWIN_VK_MOLTENVK_ICD "vulkan_moltenvk_icd.json"
enum { HOS_DARWIN_VK_LOADER = 0, HOS_DARWIN_VK_KOSMICKRISP = 1, HOS_DARWIN_VK_MOLTENVK = 2 };

#ifdef __cplusplus
extern "C" {
#endif
/* Pure candidate order, using an executable path supplied by the caller. 1: candidate, 0: end, -1: too long. */
int hos_darwin_vulkan_candidate(unsigned index, const char *configured, const char *exe, char *out, size_t cap);
/* Pure: name's path beside an absolute executable path. 1: written, 0: no absolute executable path, -1: too long. */
int hos_darwin_vulkan_beside(const char *exe, const char *name, char *out, size_t cap);
/* Pure: the packaged driver VK_DRIVER_FILES names, or HOS_DARWIN_VK_LOADER to leave the loader's own search as it is.
   requested: RX_VK_DRIVER (kosmickrisp or moltenvk; another value, or a driver not packaged, is not used). user_files:
   VK_DRIVER_FILES or VK_ICD_FILENAMES as the caller found them (set: the loader's choice, unless RX_VK_DRIVER chose).
   Otherwise MoltenVK on every macOS; KosmicKrisp only when it is the only packaged driver. arm64: the process runs arm64
   code (a Rosetta process is x86_64). os_major: macOS's major version (kern.osproductversion). Those two only word *why
   (KosmicKrisp's Apple silicon and macOS 26). has_*: that driver's manifest is beside the executable. *why: what decided,
   for the log. */
int hos_darwin_vulkan_driver(const char *requested, const char *user_files, int arm64, int os_major, int has_kosmickrisp,
                             int has_moltenvk, const char **why);
/* Once: points VK_DRIVER_FILES at the packaged driver hos_darwin_vulkan_driver chose (setenv), logged. main() calls it after
   longshot_env.txt and before any other thread; the library's first load calls it too, so it is never later than that */
void hos_darwin_vulkan_choose_driver(void);
/* Once, from main() right after the driver's choice: RX_VK_METAL_CACHE_DIR handed to Metal before SDL, the Vulkan library or
   any other thread can use Metal (host/posix/darwin_metal_cache.h), logged */
void hos_darwin_metal_cache_ask(void);
/* The renderer's thread, once its device is made (MkwVkHost.metal_cache_check): logs whether Metal took that folder */
void hos_darwin_metal_cache_check(void);
/* One library, retained for the process lifetime: SDL and the renderer must never use different loaders. */
void *hos_darwin_vulkan_library(void);
void hos_darwin_vulkan_sdl(void *module, int version);
int hos_darwin_vulkan_prepare(void);               /* main thread, after video init and before a Vulkan window */
int hos_darwin_vulkan_capture(void *window);        /* main thread, after the window; no surface is created */
int hos_darwin_vulkan_extensions(uint32_t *count, const char *const **names); /* cached only; 0 names when headless */
#ifdef __cplusplus
}
#endif
#endif

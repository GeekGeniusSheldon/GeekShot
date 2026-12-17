/* SPDX-License-Identifier: GPL-3.0-or-later */
/* (longshot) macOS: Metal's shader cache in a folder the caller chooses (RX_VK_METAL_CACHE_DIR). The host asks for it at its
   start (host/hos_main.c main, through host/posix/darwin_vulkan.c) and the renderer has it checked once its device is made
   (MkwVkHost.metal_cache_check). The process's calls are passed in, so tests/test_metal_cache_dir.py runs this with made-up
   Metal and CoreFoundation calls.

   MoltenVK compiles every pipeline with Metal, and Metal keeps what it compiled in a file cache of its own: by default
   confstr(_CS_DARWIN_USER_CACHE_DIR)[/<bundle id>]/com.apple.metal, under /var/folders. A sandbox that keeps the game's
   files in one folder (tools/ls-run.py) denies that folder, so every start compiled all of its pipelines again, and more
   slowly: on an M4 Max (macOS 26.7.1 25G241, MoltenVK 1.4.2) a synthetic compute pipeline took about 400 ms with the cache
   denied and 213 ms with a writable empty folder, and 2.6 ms in a second process once the folder held it.

   Metal.framework exports MTLSetShaderCachePath(NSString *) and MTLGetShaderCachePath() (SPI: the SDK's Metal.tbd lists
   them, WebKit's MetalSPI.h declares the first; no public header). Metal takes the folder exactly as given for its
   function, library and front-end caches, creates only one level below it, and fixes it the first time it needs it: a
   later call is silently ignored. The renderer is not the first: with a window, Metal had chosen its folder before the
   renderer's thread started (start #35: SDL's window and the Vulkan library are made on the main thread first). So the
   host asks before anything else runs, before SDL or the Vulkan library is loaded and before any other thread, and the
   check after the device says whether Metal took it. Everything is looked up with dlopen/dlsym and the NSString is a
   CFString (toll-free bridged): no link to Metal or CoreFoundation, no Objective-C. Anything missing or refused is logged
   and the start goes on as without the switch; unset, nothing is loaded, called or logged. */
#pragma once

#include <stdint.h>
#include <string.h>
#if defined(__APPLE__)
#include <dlfcn.h>
#include <stdlib.h>
#include <sys/stat.h>
#endif

#define DARWIN_METAL_CACHE_SWITCH "RX_VK_METAL_CACHE_DIR"
#define DARWIN_METAL_CACHE_METAL "/System/Library/Frameworks/Metal.framework/Metal"
#define DARWIN_METAL_CACHE_CF "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation"
enum { DARWIN_METAL_CACHE_MAX_PATH = 1023 };   /* (Metal's own limit: a folder of 1024 bytes with its terminator) */
#define DARWIN_METAL_CACHE_UTF8 0x08000100u     /* (kCFStringEncodingUTF8) */

typedef void (*DarwinMetalCacheLog)(const char *fmt, ...);
/* (the C signatures, with CFStringRef/CFAllocatorRef as pointers: MTLSetShaderCachePath(NSString*), MTLGetShaderCachePath(),
   CFStringCreateWithFileSystemRepresentation, CFStringGetCString (Boolean, CFIndex, CFStringEncoding), CFRelease) */
typedef void (*DarwinMetalCacheSet)(const void *path);
typedef const void *(*DarwinMetalCacheGet)(void);
typedef const void *(*DarwinMetalCacheMake)(const void *allocator, const char *path);
typedef unsigned char (*DarwinMetalCacheText)(const void *string, char *buffer, long size, uint32_t encoding);
typedef void (*DarwinMetalCacheRelease)(const void *object);

/* The process's calls, made up by the test */
typedef struct DarwinMetalCacheCalls {
    const char *(*env)(const char *name);
    int (*is_dir)(const char *path);
    void *(*open)(const char *path);                    /* (dlopen; never closed: Metal stays loaded for MoltenVK) */
    void *(*symbol)(void *library, const char *name);   /* (dlsym) */
} DarwinMetalCacheCalls;

/* What darwin_metal_cache_ask did, for darwin_metal_cache_check */
typedef struct DarwinMetalCacheAsked {
    int asked;
    char dir[DARWIN_METAL_CACHE_MAX_PATH + 1];
    DarwinMetalCacheGet get;
    DarwinMetalCacheText text;
} DarwinMetalCacheAsked;

/* Before anything uses Metal: asks Metal for the switch's folder */
static inline DarwinMetalCacheAsked darwin_metal_cache_ask(DarwinMetalCacheCalls c, DarwinMetalCacheLog log) {
    DarwinMetalCacheAsked a;
    memset(&a, 0, sizeof a);
    const char *dir = c.env(DARWIN_METAL_CACHE_SWITCH);
    if (!dir || !*dir) return a;   /* (unset or empty: nothing is loaded, called or logged, as without the switch) */
    const char *why = NULL;
    if (dir[0] != '/' || strlen(dir) > DARWIN_METAL_CACHE_MAX_PATH) why = "is not an absolute path of at most 1023 bytes";
    else if (!c.is_dir(dir)) why = "is not an existing folder (whoever sets the switch makes it)";
    void *metal = NULL, *cf = NULL;
    DarwinMetalCacheSet set = NULL;
    DarwinMetalCacheGet get = NULL;
    DarwinMetalCacheMake make = NULL;
    DarwinMetalCacheText text = NULL;
    DarwinMetalCacheRelease release = NULL;
    if (!why) {
        metal = c.open(DARWIN_METAL_CACHE_METAL);
        cf = metal ? c.open(DARWIN_METAL_CACHE_CF) : NULL;
        if (!metal || !cf) why = metal ? "cannot load CoreFoundation" : "cannot load Metal";
    }
    if (!why) {
        set = (DarwinMetalCacheSet)c.symbol(metal, "MTLSetShaderCachePath");
        get = (DarwinMetalCacheGet)c.symbol(metal, "MTLGetShaderCachePath");
        make = (DarwinMetalCacheMake)c.symbol(cf, "CFStringCreateWithFileSystemRepresentation");
        text = (DarwinMetalCacheText)c.symbol(cf, "CFStringGetCString");
        release = (DarwinMetalCacheRelease)c.symbol(cf, "CFRelease");
        if (!set || !get) why = "this macOS's Metal has no MTLSetShaderCachePath or MTLGetShaderCachePath";
        else if (!make || !text || !release) why = "this macOS's CoreFoundation lacks a string call";
    }
    const void *path = why ? NULL : make(NULL, dir);
    if (!why && !path) why = "cannot be made a CFString";
    if (why) {
        log("vk: %s NOT applied: %s %s; Metal's shader cache stays where Metal puts it", DARWIN_METAL_CACHE_SWITCH, dir, why);
        return a;
    }
    set(path);   /* (Metal copies the bytes) */
    release(path);
    log("vk: Metal shader cache: asked for %s (%s, before the Vulkan library is loaded)", dir, DARWIN_METAL_CACHE_SWITCH);
    a.asked = 1, a.get = get, a.text = text;
    memcpy(a.dir, dir, strlen(dir) + 1);
    return a;
}

/* After the device is made (Metal has fixed its folder by then): says whether Metal took the switch's folder */
static inline int darwin_metal_cache_check(const DarwinMetalCacheAsked *a, DarwinMetalCacheLog log) {
    if (!a->asked) return 0;
    const void *s = a->get();   /* (Metal's own string: not released) */
    char used[DARWIN_METAL_CACHE_MAX_PATH + 2];
    memset(used, 0, sizeof used);
    const int got = s && a->text(s, used, (long)sizeof used, DARWIN_METAL_CACHE_UTF8);
    if (got && !strcmp(a->dir, used)) {
        log("vk: Metal shader cache: %s (MTLGetShaderCachePath, as %s asked)", used, DARWIN_METAL_CACHE_SWITCH);
        return 1;
    }
    log("vk: %s NOT applied: Metal's shader cache is %s, not %s (Metal chose its folder before the switch was applied): this "
        "start compiles without it",
        DARWIN_METAL_CACHE_SWITCH, got ? used : "(none)", a->dir);
    return 0;
}

#if defined(__APPLE__)
static inline const char *darwin_metal_cache_env(const char *name) { return getenv(name); }
static inline int darwin_metal_cache_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}
static inline void *darwin_metal_cache_open(const char *path) { return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
static inline void *darwin_metal_cache_symbol(void *library, const char *name) { return dlsym(library, name); }
static inline DarwinMetalCacheCalls darwin_metal_cache_system(void) {
    DarwinMetalCacheCalls c = {darwin_metal_cache_env, darwin_metal_cache_is_dir, darwin_metal_cache_open, darwin_metal_cache_symbol};
    return c;
}
#endif

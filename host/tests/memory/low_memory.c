/* Low physical RAM warns on Linux even when swap makes the commit limit large (host/hos_main.c memory_notice, cut):
   7639 MiB RAM + 32767 MiB swap, the boundaries, units, a failed query, headless; an AMD APU's own video memory counts
   (fake /sys/class/drm and driver query). TEST_WINDOWS_POLICY builds Windows' RAM + page-file rule here. */
#define _CRT_SECURE_NO_WARNINGS
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "longshot_env.h"
#include "ls_paths.h"
#include <stdint.h>
#include <stddef.h>
#if defined(__linux__) && !defined(_WIN32)
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#ifdef _WIN32
#define TEST_NATIVE_WINDOWS
#endif
#if defined(TEST_WINDOWS_POLICY) && !defined(_WIN32)
#define _WIN32 1
#endif
static unsigned long long ram_mb = 7639, swap_mb = 32767;
static int query_failed, boxes;
#ifndef _WIN32
static unsigned mem_unit = 1;
static int sdl_loads;
#endif
static char last_log[1024], box_text[1024];
#ifdef _WIN32
typedef union {
    unsigned long dwLength;
    struct { unsigned long long ullTotalPhys, ullTotalPageFile; } sizes;
} MEMORYSTATUSEX;
#define ullTotalPhys sizes.ullTotalPhys
#define ullTotalPageFile sizes.ullTotalPageFile
static int GlobalMemoryStatusEx(MEMORYSTATUSEX *m) {
    m->ullTotalPhys = ram_mb << 20;
    m->ullTotalPageFile = (ram_mb + swap_mb) << 20;
    return !query_failed;
}
#else
struct sysinfo { unsigned long totalram, totalswap; unsigned mem_unit; };
static int sysinfo(struct sysinfo *m) {
    m->totalram = (ram_mb << 20) / mem_unit;
    m->totalswap = (swap_mb << 20) / mem_unit;
    m->mem_unit = mem_unit;
    return query_failed;
}
#endif
/* A fake /sys/class/drm and /dev/dri (a folder each) and a fake driver query: the production code reads them through these.
   (relative to the build folder, which main makes the current one: the production code pastes them into literals) */
#define HOS_DRM_SYSFS "low_memory_sysfs_" LOW_MEMORY_TAG
#define HOS_DRM_DEV "low_memory_dev_" LOW_MEMORY_TAG
#define HOS_DRM_IOCTL fake_ioctl
#if defined(__linux__) && !defined(_WIN32)
static int fake_apu, fake_ioctl_fails, ioctls;
__attribute__((unused)) static int fake_ioctl(int fd, unsigned long request, void *arg) {
    (void)request;
    ++ioctls;
    if (fake_ioctl_fails) return -1;
    struct { uint64_t pointer; uint32_t size, query; } *req = arg;
    char link[64], target[512] = "";
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    if (readlink(link, target, sizeof target - 1) < 0) return -1;
    memset((void *)(uintptr_t)req->pointer, 0, req->size);
    /* the first card is the APU when fake_apu is set; the second is always a discrete card */
    if (fake_apu && strstr(target, "renderD128") && req->query == 0x16 && req->size >= 144)
        *(uint64_t *)((char *)(uintptr_t)req->pointer + 136) = 1;
    return 0;
}
/* The fake cards, made and removed with file calls, never a shell: the temporary folder's name is not trusted. */
static const char *const fake_nodes[] = {"renderD128", "renderD129"};
static int fake_path(char *out, size_t cap, const char *root, const char *node, const char *sub) {
    const int n = sub ? snprintf(out, cap, "%s/%s/%s", root, node, sub) : snprintf(out, cap, "%s/%s", root, node);
    return n > 0 && (size_t)n < cap;
}
static int put_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    const int ok = fputs(text, f) >= 0;
    return fclose(f) == 0 && ok;
}
static int make_dir(const char *path) { return !mkdir(path, 0700) || errno == EEXIST; }
static void remove_cards(void) {
    char path[4096];
    for (size_t i = 0; i < sizeof fake_nodes / sizeof *fake_nodes; ++i) {
        if (fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[i], "device/vendor")) unlink(path);
        if (fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[i], "device/mem_info_vram_total")) unlink(path);
        if (fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[i], "device")) rmdir(path);
        if (fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[i], NULL)) rmdir(path);
        if (fake_path(path, sizeof path, HOS_DRM_DEV, fake_nodes[i], NULL)) unlink(path);
    }
}
static int make_card(size_t which, const char *vendor, unsigned long long vram_bytes) {
    char path[4096], text[64];
    if (!fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[which], NULL) || !make_dir(path)) return 0;
    if (!fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[which], "device") || !make_dir(path)) return 0;
    snprintf(text, sizeof text, "%s\n", vendor);
    if (!fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[which], "device/vendor") || !put_file(path, text)) return 0;
    snprintf(text, sizeof text, "%llu\n", vram_bytes);
    if (!fake_path(path, sizeof path, HOS_DRM_SYSFS, fake_nodes[which], "device/mem_info_vram_total") || !put_file(path, text)) return 0;
    return fake_path(path, sizeof path, HOS_DRM_DEV, fake_nodes[which], NULL) && put_file(path, "");
}
#endif
#define MB_OK 0
#define MB_ICONWARNING 0x30
static void hos_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, a);
    va_end(a);
}
static int MessageBoxA(void *w, const char *text, const char *caption, unsigned type) {
    (void)w, (void)caption, (void)type;
    snprintf(box_text, sizeof box_text, "%s", text);
    return ++boxes;
}
#ifndef _WIN32
int hos_sdl_load(void) { ++sdl_loads; return 0; }
#endif
static void headless(const char *value) {
#ifdef TEST_NATIVE_WINDOWS
    _putenv_s("HOS_HEADLESS", value);
#else
    setenv("HOS_HEADLESS", value, 1);
#endif
}
#define CHECK(c, why) do { if (!(c)) return printf("FAIL: %s\n", why), 1; } while (0)
#include "cut/low_memory_notice.inc"
#if defined(__linux__) && !defined(_WIN32) && __has_include(<libdrm/amdgpu_drm.h>)   /* (the hand-written driver query is the kernel's) */
#include <libdrm/amdgpu_drm.h>
_Static_assert(HOS_AMDGPU_FLAGS_AT == offsetof(struct drm_amdgpu_info_device, ids_flags), "ids_flags moved");
_Static_assert(sizeof(struct hos_amdgpu_info) == sizeof(struct drm_amdgpu_info), "the query's size changed");
_Static_assert(HOS_AMDGPU_DEV_INFO_QUERY == AMDGPU_INFO_DEV_INFO, "the device-info query changed");
_Static_assert(HOS_AMDGPU_FUSION == AMDGPU_IDS_FLAGS_FUSION, "the APU flag changed");
_Static_assert(HOS_AMDGPU_INFO_REQUEST == DRM_IOCTL_AMDGPU_INFO, "the info ioctl changed");
#endif
int main(void) {
#if defined(__linux__) && !defined(_WIN32)
    if (chdir(LS_BUILD) != 0) return 2;
#endif
    static const unsigned long long cases[][2] = {
        {7639, 32767}, {8192, 0}, {8192, 2047}, {8192, 2048},
        {10239, 0}, {10239, 32768}, {10240, 0}, {16384, 0}, {98304, 32768}};
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        char text[512] = "";
        ram_mb = cases[i][0], swap_mb = cases[i][1];
#if defined(__linux__) && !defined(_WIN32)
        const int expected = ram_mb < 10240;
#else
        const int expected = ram_mb + swap_mb < 10240;
#endif
        int got = memory_notice_text(ram_mb, swap_mb, text, sizeof text);
        CHECK(got == expected, "wrong warning decision (swap must not hide low RAM on Linux)");
        if (got) {
#if defined(__linux__) && !defined(_WIN32)
            CHECK(strstr(text, "The game starts anyway."), "Linux warning does not explain that startup continues");
            CHECK(strstr(text, "unresponsive") && strstr(text, "not a replacement for RAM"), "missing paging caution");
            CHECK(strstr(text, "16 GB") && strstr(text, "13 GiB"), "missing RAM guidance");
#else
            CHECK(strstr(text, "It starts now anyway."), "legacy warning does not explain that startup continues");
            CHECK(strstr(text, "the page file on Windows") && strstr(text, "two together"), "missing commit-limit guidance");
            CHECK(!strstr(text, "unresponsive") && !strstr(text, "not a replacement for RAM") &&
                  !strstr(text, "13 GiB"), "Linux-only guidance in the legacy warning");
#endif
        } else {
            CHECK(!text[0], "a no-warning case wrote warning text");
        }
        for (int quiet = 0; quiet < 2; ++quiet) {
            boxes = 0; last_log[0] = box_text[0] = 0;
#ifndef _WIN32
            sdl_loads = 0;
#endif
            headless(quiet ? "1" : "0");
            memory_notice();
            CHECK(boxes == (expected && !quiet), "wrong message-box count");
            CHECK((strstr(last_log, "LOW MEMORY") != NULL) == expected, "wrong boot log decision");
            CHECK(strstr(last_log, "MB of memory") && strstr(last_log, "MB of swap"), "missing exact boot counts");
            if (boxes) CHECK(!strcmp(box_text, text), "message differs from the warning text");
#ifndef _WIN32
            CHECK(sdl_loads == boxes, "SDL loaded without showing a warning");
#endif
        }
    }

#if defined(__linux__) && !defined(_WIN32)
    /* An APU's own video memory counts toward the floor: 7639 MiB of RAM, and what each fake card keeps for itself. */
    static const struct { const char *name; const char *vendor; unsigned long long vram_mb; int apu, ioctl_fails, second; int warn;
                          const char *why; } gpus[] = {
        {"none", 0, 0, 0, 0, 0, 1, "no card at all: the RAM alone decides"},
        {"BC-250 8 GiB", "0x1002", 8192, 1, 0, 0, 0, "an APU keeping 8 GiB for itself: 7.5 + 8 GiB is enough"},
        {"APU 2601 MiB", "0x1002", 2601, 1, 0, 0, 0, "exactly the floor (7639 + 2601 = 10240)"},
        {"APU 2600 MiB", "0x1002", 2600, 1, 0, 0, 1, "one MiB under the floor"},
        {"APU 512 MiB", "0x1002", 512, 1, 0, 0, 1, "a small carve-out leaves the PC short"},
        {"discrete 16 GiB", "0x1002", 16384, 0, 0, 0, 1, "a discrete card's video memory is not system memory"},
        {"other vendor", "0x10de", 16384, 1, 0, 0, 1, "only AMD's amdgpu is read"},
        {"query fails", "0x1002", 8192, 1, 1, 0, 1, "a failed driver query keeps the warning"},
        {"APU and discrete", "0x1002", 512, 1, 0, 1, 1, "a discrete card beside an APU adds nothing"},
    };
    for (size_t i = 0; i < sizeof gpus / sizeof *gpus; ++i) {
        remove_cards();
        CHECK(make_dir(HOS_DRM_SYSFS) && make_dir(HOS_DRM_DEV), "could not make the fake folders");
        if (gpus[i].vendor) {
            for (size_t card = 0; card < 1 + (size_t)gpus[i].second; ++card)
                CHECK(make_card(card, card ? "0x1002" : gpus[i].vendor, (card ? 16384ull : gpus[i].vram_mb) << 20), "could not make a fake card");
        }
        ram_mb = 7639, swap_mb = 0;
        fake_apu = gpus[i].apu, fake_ioctl_fails = gpus[i].ioctl_fails, ioctls = 0;
        headless("0"); boxes = 0; last_log[0] = box_text[0] = 0; sdl_loads = 0;
        memory_notice();
        CHECK(boxes == gpus[i].warn, gpus[i].why);
        CHECK((strstr(last_log, "LOW MEMORY") != NULL) == gpus[i].warn, "wrong boot log decision with a GPU's own memory");
        if (!strcmp(gpus[i].name, "BC-250 8 GiB")) {
            char want[64];
            snprintf(want, sizeof want, "%llu MB", gpus[i].vram_mb);
            CHECK(strstr(last_log, "7639 MB of memory") && strstr(last_log, want), "the boot log does not say what was counted");
        }
        if (gpus[i].warn && gpus[i].apu && !gpus[i].ioctl_fails && gpus[i].vendor && !strcmp(gpus[i].vendor, "0x1002"))
            CHECK(strstr(box_text, "keeps for itself"), "the warning does not say it counted the GPU's own memory");
    }
#endif
    ram_mb = 7639, swap_mb = 32767;
#ifndef _WIN32
    mem_unit = 4096;
#endif
    headless("1"); memory_notice();
    CHECK(strstr(last_log, "7639 MB of memory, 32767 MB of swap"), "memory-query units changed");
    query_failed = 1; last_log[0] = 0; boxes = 0;
    memory_notice();
    CHECK(!last_log[0] && !boxes, "failed memory query invents a warning");
    return 0;
}

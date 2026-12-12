/* host/hos_sdl.c hos_sdl_monitor_list over stand-in SDL2/SDL3 calls: UTF-8 names, backend-qualified ids, and no id for
   two screens of one name. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
#define HOS_MONITOR_CURRENT 1
#define HOS_MONITOR_PRIMARY 2
typedef struct { char id[512], name[256]; int width, height, flags; } MkwVkMonitor;
static int version = 3, duplicates, frees;
static const char *backend = "wayland";
static uint32_t ids[] = {7, 9};
static const char *labels[] = {"Display \xc3\xa9 model", "Another model"};
static struct { void *GetDisplays, *GetNumVideoDisplays, *GetCurrentVideoDriver, *GetPrimaryDisplay, *GetDisplayName, *GetDesktopDisplayMode; } f;
#define CALL(type, fn) ((type)f.fn)
static uint32_t *get_displays(int *n) { *n = 2; return ids; }
static int get_count(void) { return 2; }
static const char *get_backend(void) { return backend; }
static uint32_t get_primary(void) { return 7; }
static const char *get_name(uint32_t id) { return labels[(version == 3 ? id == 9 : id == 1) && !duplicates]; }
static uint32_t hos_sdl_window_display(void *w) { (void)w; return version == 3 ? 9 : 1; }
static void hos_sdl_free(void *p) { CHECK(p == ids); frees++; }
static int hos_monitor_copy_id(char *dst, size_t cap, const char *src) {
    size_t n = strlen(src);
    if (n >= cap) return 0;
    memcpy(dst, src, n + 1);
    return 1;
}
static const void *get_mode3(uint32_t id) { (void)id; static struct { uint32_t a, b; int w, h; float scale; } mode = {0, 0, 1920, 1080, 1}; return &mode; }
static int get_mode2(int id, void *ptr) {
    (void)id;
    struct { uint32_t format; int w, h, refresh; void *data; } mode = {0, 1920, 1080, 60, NULL};
    memcpy(ptr, &mode, sizeof mode);
    return 0;
}
#include "cut/sdl_monitor_list.inc"

int main(void) {
    f.GetDisplays = (void *)get_displays, f.GetNumVideoDisplays = (void *)get_count, f.GetCurrentVideoDriver = (void *)get_backend;
    f.GetPrimaryDisplay = (void *)get_primary, f.GetDisplayName = (void *)get_name, f.GetDesktopDisplayMode = (void *)get_mode3;
    MkwVkMonitor out[2];
    uint32_t tokens[2];
    CHECK(hos_sdl_monitor_list((void *)1, out, tokens, 2) == 2);
    CHECK(!strcmp(out[0].name, "Display \xc3\xa9 model") && !strcmp(out[0].id, "sdl3:wayland:Display \xc3\xa9 model"));
    CHECK(tokens[0] == 7 && tokens[1] == 9 && out[1].flags == HOS_MONITOR_CURRENT && frees == 1);
    duplicates = 1;
    CHECK(hos_sdl_monitor_list(NULL, out, tokens, 2) == 2);
    CHECK(!strcmp(out[0].name, out[1].name) && !out[0].id[0] && !out[1].id[0]);
    duplicates = 0, version = 2, backend = "x11", f.GetDesktopDisplayMode = (void *)get_mode2;
    CHECK(hos_sdl_monitor_list((void *)1, out, tokens, 2) == 2);
    CHECK(!strcmp(out[0].name, "Display \xc3\xa9 model") && !strcmp(out[0].id, "sdl2:x11:Display \xc3\xa9 model"));
    CHECK(tokens[0] == 0 && tokens[1] == 1 && out[0].flags == HOS_MONITOR_PRIMARY && frees == 2);
    return LS_DONE();
}

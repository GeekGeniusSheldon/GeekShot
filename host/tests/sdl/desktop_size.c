/* host/hos_sdl.c hos_sdl_desktop_size: unknown with no SDL loaded (a windowless start, #2566), SDL3's mode in pixels
   (screen units times density), SDL2's as given. */
#include <stdint.h>
#include <string.h>
#include "c_check.h"
static int version;
static struct { void *GetPrimaryDisplay, *GetDesktopDisplayMode; } f;
#define CALL(type, fn) ((type)f.fn)
static uint8_t sdl3_mode[32];
static uint32_t sdl3_primary(void) { return 1; }
static const uint8_t *sdl3_desktop(uint32_t id) { return id == 1 ? sdl3_mode : NULL; }
static const uint8_t *sdl3_none(uint32_t id) { (void)id; return NULL; }
struct sdl2_mode { uint32_t format; int w, h, refresh_rate; void *driverdata; };
static int sdl2_desktop(int index, void *out) {
    struct sdl2_mode *m = out;
    if (index != 0) return -1;
    m->w = 2560, m->h = 1080;
    return 0;
}
static int sdl2_fail(int index, void *out) { (void)index, (void)out; return -1; }
#include "cut/sdl_desktop_size.inc"

int main(void) {
    int w = -1, h = -1;
    CHECK(hos_sdl_desktop_size(&w, &h) == 0 && w == -1 && h == -1);
    version = 3, f.GetPrimaryDisplay = (void *)sdl3_primary, f.GetDesktopDisplayMode = (void *)sdl3_desktop;
    const int sw = 1536, sh = 864;
    const float density = 1.25f;
    memcpy(sdl3_mode + 8, &sw, 4), memcpy(sdl3_mode + 12, &sh, 4), memcpy(sdl3_mode + 16, &density, 4);
    CHECK(hos_sdl_desktop_size(&w, &h) == 1 && w == 1920 && h == 1080);
    f.GetDesktopDisplayMode = (void *)sdl3_none, w = h = -1;
    CHECK(hos_sdl_desktop_size(&w, &h) == 0 && w == -1);
    version = 2, f.GetDesktopDisplayMode = (void *)sdl2_desktop;
    CHECK(hos_sdl_desktop_size(&w, &h) == 1 && w == 2560 && h == 1080);
    f.GetDesktopDisplayMode = (void *)sdl2_fail, w = h = -1;
    CHECK(hos_sdl_desktop_size(&w, &h) == 0 && w == -1);
    return LS_DONE();
}

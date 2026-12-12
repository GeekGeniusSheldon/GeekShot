/* host/pad_sdl.c pads_start: the builder's pads whenever it serves the slot (confined or not, on each system), else SDL's
   own start, its result returned; no WGI hint either way. Built as Windows (TEST_WINDOWS=1) and as not. */
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
/* (after the system's headers, which on Windows refuse a build without _WIN32) */
#if TEST_WINDOWS
#ifndef _WIN32
#define _WIN32
#endif
#else
#undef _WIN32
#endif
#define HOS_SDL_GAMEPAD 0x2000
int confined, remote, initialized, wgi, calls, init_ok = 1;
int hos_sandbox_confined(void) { return confined; }
int game_builder_pads_remote(void) { return remote; }
void hos_sdl_hint(const char *key, const char *value) {
    if (strcmp(key, "SDL_JOYSTICK_WGI")) return;
    CHECK(!initialized && !strcmp(value, "1"));
    wgi = 1, calls++;
}
int hos_sdl_init(unsigned flags) {
    CHECK(flags == HOS_SDL_GAMEPAD && !remote && !wgi);
    initialized = 1;
    return init_ok;
}
int env_on(const char *key) { (void)key; return 0; }
int hos_sdl_knows_steam_pads(void) { return 0; }
int steam_pads_without_valve(const char *in, char *out, size_t cap) { (void)in, (void)out, (void)cap; return 0; }
int hos_sdl_hint_override(const char *key, const char *value) { (void)key, (void)value; return 0; }
const char *hos_sdl_error(void) { return "fixture error"; }
void hos_log(const char *fmt, ...) { (void)fmt; }
#include "cut/pads_start.inc"

int main(void) {
    for (confined = 0; confined <= 1; confined++)
        for (remote = 0; remote <= 1; remote++)
            for (init_ok = 0; init_ok <= 1; init_ok++) {
                initialized = wgi = calls = 0;
                CHECK(pads_start() == (remote ? 1 : init_ok));
                CHECK(initialized == !remote && !calls);
            }
    return LS_DONE();
}

/* A headless run leaves SIGINT and SIGTERM to the system (host/hos_sdl.c hos_sdl_load, hos_sdl_init): SDL's handlers off
   before its first subsystem starts (a `timeout 150` smoke run rendered on for 83 minutes), over a stand-in SDL3 and SDL2.
   fixture_main(<sdl 3|2>, <audio|gamepad|video>): "handlers" or "no handlers". */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "longshot_env.h"

typedef void *HMODULE;
typedef long LONG;
static LONG InterlockedCompareExchange(volatile LONG *p, LONG value, LONG compare) {
    const LONG old = *p;
    if (old == compare) *p = value;
    return old;
}
static LONG InterlockedExchange(volatile LONG *p, LONG value) { const LONG old = *p; *p = value; return old; }
typedef struct { int held; } SRWLOCK;   /* (hos_sdl_init's lock: one thread here) */
#define SRWLOCK_INIT {0}
static void AcquireSRWLockExclusive(SRWLOCK *l) { l->held = 1; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { l->held = 0; }
static void Sleep(unsigned ms) { (void)ms; }
static void hos_log(const char *fmt, ...) { (void)fmt; }

static int version;   /* 3, 2, or 0 none (as in hos_sdl.c) */
static struct { void *InitSubSystem, *SetHint, *GetError; } f;
#define CALL(type, fn) ((type)f.fn)

/* ---- the stand-in SDL: its hints, and its signal handlers installed when its events first start ---- */
enum { AUDIO = 0x10, VIDEO = 0x20, GAMEPAD = 0x2000, EVENTS = 0x4000 };
static int sdl_have;   /* the SDL "on the system": 3 or 2 */
static char no_signal_hint[8];
static int events_started, handlers_installed;
static void sdl_set_hint(const char *name, const char *value) {
    if (!strcmp(name, "SDL_NO_SIGNAL_HANDLERS")) snprintf(no_signal_hint, sizeof no_signal_hint, "%s", value ? value : "");
}
static void sdl_init(uint32_t flags) {
    /* (both: sound, video and the controllers imply the events; the events' start reads the hint, once) */
    if ((flags & (AUDIO | VIDEO | GAMEPAD | EVENTS)) && !events_started) {
        events_started = 1;
        handlers_installed = strcmp(no_signal_hint, "1") != 0;
    }
}
static _Bool set_hint3(const char *name, const char *value) { sdl_set_hint(name, value); return 1; }
static int set_hint2(const char *name, const char *value) { sdl_set_hint(name, value); return 1; }
static _Bool init3(uint32_t flags) { sdl_init(flags); return 1; }
static int init2(uint32_t flags) { sdl_init(flags); return 0; }

static HMODULE load_one(const char *dll) {
    static int handle;
    if (sdl_have == 3 && !strcmp(dll, "SDL3.dll")) return &handle;
    if (sdl_have == 2 && !strcmp(dll, "SDL2.dll")) return &handle;
    return NULL;
}
static int get_all(HMODULE m, int three) {
    (void)m;
    f.InitSubSystem = three ? (void *)init3 : (void *)init2;
    f.SetHint = three ? (void *)set_hint3 : (void *)set_hint2;
    return 1;
}

#include "cut/sdl_load_init.inc"

int fixture_main(int argc, char **argv) {
    if (argc != 3) return 2;
    sdl_have = atoi(argv[1]);
    const uint32_t first = !strcmp(argv[2], "audio") ? AUDIO : !strcmp(argv[2], "gamepad") ? GAMEPAD : VIDEO | EVENTS;
    if (!hos_sdl_init(first)) { puts("not started"); return 1; }
    if (version != sdl_have) { printf("SDL%d loaded, not SDL%d\n", version, sdl_have); return 1; }
    puts(handlers_installed ? "handlers" : "no handlers");
    return 0;
}

/* host/hos_sdl.c's events (cut): hos_sdl_push_key's event read back by hos_sdl_poll_event through a stand-in queue of
   one event, as SDL3 and SDL2 lay it out: the bridge's key comes back marked, the keyboard's not. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <windows.h>
#include "host/hos_sdl.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
static int version;
static struct { void *WaitEventTimeout, *PollEvent, *PushEvent, *GetVersion; } f;   /* (GetVersion: left null, a wheel's point is not asked for) */
#define CALL(type, fn) ((type)f.fn)
static uint8_t queued[128];
static int has;
static _Bool push3(void *e) { memcpy(queued, e, sizeof queued), has = 1; return 1; }
static int push2(void *e) { memcpy(queued, e, sizeof queued), has = 1; return 1; }
static _Bool poll3(void *e) { if (!has) return 0; memcpy(e, queued, sizeof queued), has = 0; return 1; }
static int poll2(void *e) { return poll3(e); }
static _Bool wait3(void *e, int32_t ms) { (void)ms; return poll3(e); }
#include "cut/kpq_sdl_events.inc"
int main(void) {
    (void)wait3;
    for (int v = 3; v >= 2; v--) {
        version = v;
        f.PushEvent = v == 3 ? (void *)push3 : (void *)push2;
        f.PollEvent = v == 3 ? (void *)poll3 : (void *)poll2;
        f.WaitEventTimeout = (void *)wait3;
        HosSdlEvent e;
        CHECK(hos_sdl_push_key(73, 1) && hos_sdl_poll_event(&e));
        CHECK(e.type == HOS_SDL_EV_KEY_DOWN && e.scancode == 73 && !e.repeat && e.bridge == 1);
        /* the keyboard's own key down: the same event, unmarked */
        const uint32_t down = 0x300;
        memset(queued, 0, sizeof queued), memcpy(queued, &down, 4), has = 1;
        if (v == 3) memcpy(queued + 24, &(int32_t){73}, 4), queued[36] = 1;
        else memcpy(queued + 16, &(int32_t){73}, 4), queued[12] = 1;
        CHECK(hos_sdl_poll_event(&e) && e.type == HOS_SDL_EV_KEY_DOWN && e.scancode == 73 && e.bridge == 0);
        CHECK(hos_sdl_push_key(73, 0) && hos_sdl_poll_event(&e) && e.type != HOS_SDL_EV_KEY_DOWN);   /* (the let go) */
    }
    return 0;
}

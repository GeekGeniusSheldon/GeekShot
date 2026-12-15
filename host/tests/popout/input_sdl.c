/* host/posix/display_sdl.c's pop-out keys from SDL2's and SDL3's event bytes (host/hos_sdl.c read_event): fresh presses
   and marked repeats (model_keys.h); a gone pop-out's focus, leave and close events stay out of the game window's; its
   own window's resize is its size (pop_size_now's bookkeeping is ui_pop_size's check). */
#define _GNU_SOURCE
#include <stdint.h>
#include <string.h>
#include "c_check.h"
#include "gpu/vk/vk_api.h"
#include "cut/popout_vk.inc"
#include "host/hos_sdl.h"
#include "cut/popout_sdl_top.inc"
 PopTop;
#include "cut/ui_pop_size.inc"   /* (ui_renderer's cut, not in CUTS: its mutants are that check's to catch) */
#include "cut/popout_sdl_pop.inc"
 Pop;
#include "model_keys.h"
static MkwVkPopout read_pop(Pop *p) {
    MkwVkPopout got = {0};
    MkwVkPopout *g = &got;
#include "cut/popout_sdl_drain.inc"
    return got;
}
static Pop pops[POP_MAX];
void hos_sdl_text_input(void *window, int on) { (void)window, (void)on; }
char *hos_sdl_clipboard(void) { return NULL; }
void hos_sdl_free(void *p) { (void)p; }
void *window = &pop_lock;
static uint32_t game_id = 3;
uint32_t hos_sdl_window_id(void *w) { return w == window ? game_id : 0; }
static int size_w = 640, size_h = 360;   /* (the pop-out's system window, as SDL says it is; another's none) */
void hos_sdl_window_size(void *w, int *pw, int *ph) {
    const int its = w == pops[2].w;
    *pw = its ? size_w : 0, *ph = its ? size_h : 0;
}
static uint32_t GetTickCount(void) { return 5000; }
static void pop_focus_publish(void) {}
static void hos_background_focus_changed(void) {}
static uint32_t sdl_button_bit(int b) { return 1u << (b - 1); }
static void pop_text_utf8(Pop *p, const char *utf8, int first_line) { (void)p, (void)utf8, (void)first_line; }
static void pop_expose(Pop *p) { (void)p; }
#include "cut/popout_sdl_keys.inc"
static int version;
static struct { void *GetVersion; } f;   /* (no SDL2 version to ask: a wheel's point is SDL3's) */
#define CALL(type, fn) ((type)f.fn)
#include "cut/popout_sdl_decoder.inc"
#include "cut/popout_sdl_event.inc"
static void key(int vk, int repeat) {
    int32_t scancode = 0, keycode = 0;
    switch (vk) {
    case VK_DOWN: scancode = 81, keycode = 0x40000051; break;
    case VK_RETURN: scancode = 40, keycode = 13; break;
    case VK_F2: scancode = 59, keycode = 0x4000003b; break;
    case VK_PRIOR: scancode = 75, keycode = 0x4000004b; break;
    case VK_NEXT: scancode = 78, keycode = 0x4000004e; break;
    default: CHECK(!"a key the check maps"); return;
    }
    uint8_t raw[128] = {0};
    const uint32_t type = 0x300, id = 7;
    memcpy(raw, &type, 4);
    if (version == 3) {
        memcpy(raw + 16, &id, 4), memcpy(raw + 24, &scancode, 4), memcpy(raw + 28, &keycode, 4);
        raw[36] = 1, raw[37] = (uint8_t)repeat;
    } else {
        memcpy(raw + 8, &id, 4), memcpy(raw + 16, &scancode, 4), memcpy(raw + 20, &keycode, 4);
        raw[12] = 1, raw[13] = (uint8_t)repeat;
    }
    HosSdlEvent e;
    read_event(raw, &e);
    CHECK(e.type == HOS_SDL_EV_KEY_DOWN && e.window == id && e.repeat == repeat);
    CHECK(popout_event(&e) == 1);
}
static int routed(uint32_t sdl3_type, uint8_t sdl2_event, uint32_t id) {
    const uint32_t type = version == 2 && sdl2_event ? 0x200 : sdl3_type;
    uint8_t raw[128] = {0};
    memcpy(raw, &type, 4);
    memcpy(raw + (version == 3 ? 16 : 8), &id, 4);
    if (version == 2) raw[12] = sdl2_event;
    HosSdlEvent e;
    read_event(raw, &e);
    return popout_event(&e);
}
int main(void) {
    Pop *p = &pops[2];
    p->w = &pops, p->id = 7;
    for (version = 2; version <= 3; version++) {
        check_keys(p);
        static const uint32_t sdl3[] = {0x20f, 0x20d, 0x210};   /* (focus lost, leave, close) */
        static const uint8_t sdl2[] = {13, 11, 14};
        game_id = 3;
        for (int i = 0; i < 3; i++) CHECK(routed(sdl3[i], sdl2[i], 9) == 1 && routed(sdl3[i], sdl2[i], 3) == 0);
        CHECK(routed(0x100, 0, 0) == 0);   /* (quit: the game's) */
        /* (a resize: the pop-out's own is the player's size, read from its own window; the game window's is not) */
        const uint32_t gen = p->sz.gen;
        size_w = 700 + version, size_h = 400;
        CHECK(routed(0x207, 6, 3) == 0 && p->sz.gen == gen);
        CHECK(routed(0x207, 6, 7) == 1 && p->sz.gen == gen + 1);
        CHECK(p->sz.units_w == size_w && p->sz.units_h == size_h);
        CHECK(p->sz.user[0] == (float)size_w && p->sz.user[1] == (float)size_h);   /* (no scale read yet: px) */
        game_id = 0;   /* (its own window id unknown: an unknown window's event is the game's) */
        CHECK(routed(0x20f, 13, 9) == 0);
    }
    return LS_DONE();
}

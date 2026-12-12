/* host/display.c's pop-out WM_KEYDOWN: fresh presses and marked repeats (model_keys.h). */
#include <stdint.h>
#include <string.h>
#include "c_check.h"
#include "gpu/vk/vk_api.h"
#include "cut/popout_vk.inc"
typedef void *HWND;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef intptr_t LRESULT;
typedef unsigned UINT;
typedef void *HBITMAP;
enum { WM_KEYDOWN = 0x100, WM_SYSKEYDOWN = 0x104 };
#include "cut/popout_win_pop.inc"
 Pop;
#include "model_keys.h"
static MkwVkPopout read_pop(Pop *p) {
    MkwVkPopout got = {0};
    MkwVkPopout *g = &got;
#include "cut/popout_win_drain.inc"
    return got;
}
static Pop pop;
static HWND const the = (HWND)&pop;
static Pop *pop_of_window(HWND w) { return w == the ? &pop : NULL; }
static short GetKeyState(int vk) { (void)vk; return 0; }
static uint32_t clipboard_line(HWND w, uint32_t *out, uint32_t max) { (void)w, (void)out, (void)max; return 0; }
static LRESULT key_message(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
#include "cut/popout_win_keydown.inc"
    default: break;
    }
    return -1;
}
static void key(int vk, int repeat) { key_message(the, WM_KEYDOWN, (WPARAM)vk, 1 | ((LPARAM)repeat << 30)); }
int main(void) {
    check_keys(&pop);
    return LS_DONE();
}

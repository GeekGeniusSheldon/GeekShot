/* host/posix/display_sdl.c keys_update publishes SDL's five mouse buttons as Windows' virtual keys (Mouse 4 and 5 bindable
   on Linux too), and nothing while the game has no window. */
#include <stdint.h>
#include <string.h>
#include "c_check.h"
#include "cut/sdl_vk.inc"
static uint8_t sdl_keys[512];
static uint32_t sdl_buttons;
static const uint8_t *hos_sdl_keys(int *n) { *n = (int)sizeof sdl_keys; return sdl_keys; }
static uint32_t hos_sdl_mouse_buttons(void) { return sdl_buttons; }
static void *hos_posix_window[1];
static volatile uint8_t hos_posix_keys[256];
typedef int32_t LONG;
typedef uint32_t DWORD;
static volatile LONG bridge_until[256];
static volatile int hos_posix_bridge_held;
static DWORD GetTickCount(void) { return 0; }
static int scancode_vk(int sc) { (void)sc; return 0; }
#include "cut/sdl_keys_update.inc"
static int held(int vk) { return __atomic_load_n(&hos_posix_keys[vk], __ATOMIC_RELAXED) != 0; }

int main(void) {
    static const int vk[5] = {0x01, 0x04, 0x02, 0x05, 0x06};   /* (left, middle, right, Mouse 4, Mouse 5) */
    hos_posix_window[0] = &sdl_buttons;
    for (int i = 0; i < 5; i++) {
        sdl_buttons = 1u << i;
        keys_update();
        for (int j = 0; j < 5; j++) CHECK(held(vk[j]) == (i == j));
    }
    sdl_buttons = 8 | 16;
    keys_update();
    CHECK(held(0x05) && held(0x06) && !held(0x01));
    hos_posix_window[0] = NULL;
    keys_update();
    CHECK(!held(0x05) && !held(0x06));
    return LS_DONE();
}

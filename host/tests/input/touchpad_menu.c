/* pad_sdl.c's poll gives SDL's touchpad click (button 20) its own bit, past the inputs the Controls page binds, which the
   menu takes as its Controller menu button; the four paddles have their own bindable bits. */
#include "gpu/vk/vk_api.h"
#include <stdint.h>
#include <stdio.h>
#include "c_check.h"
#include "cut/pad_buttons_enum.inc"
;
static int pressed;
static int hos_sdl_pad_button(void *gc, int button) { (void)gc; return button == pressed; }
static uint64_t poll_button(int button) {
    pressed = button;
    void *gc = NULL;
    uint64_t b = 0;
#include "cut/pad_buttons_poll.inc"
    (void)sig;
    return b;
}
int main(void) {
    CHECK(BTN_TOUCHPAD == 20);   /* (SDL2's and SDL3's touchpad button) */
    CHECK((int)HOS_PAD_TOUCHPAD >= (int)HOS_PAD_N && (int)HOS_PAD_TOUCHPAD < 32);
    CHECK(poll_button(-1) == 0);
    CHECK(poll_button(BTN_TOUCHPAD) == 1ULL << HOS_PAD_TOUCHPAD);
    CHECK(poll_button(BTN_A) == 1ULL << HOS_PAD_SOUTH);
    CHECK(poll_button(16) == 1ULL << HOS_PAD_RPADDLE1 && poll_button(17) == 1ULL << HOS_PAD_LPADDLE1);
    CHECK(poll_button(18) == 1ULL << HOS_PAD_RPADDLE2 && poll_button(19) == 1ULL << HOS_PAD_LPADDLE2);
    return LS_DONE();
}

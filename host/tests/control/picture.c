/* The control bridge sees the native texture and crop as the host dispatches a present (host/rx_backend.c): off, missing,
   invalid and repeated pictures, and a trial present tagged with its generation. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "control.h"
typedef struct { struct { uint32_t width, height; } d; } nvn_tex;
typedef long LONG;
volatile int hos_control_on;
static int dispatched;
static LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
static void hos_slow_frame_present(void) {}
static void hos_ab_present(void) {}
static void hos_start_mark(const char *key) { (void)key; }
void hos_display_first_frame(void) {}
static void wgr_nvn_present(const nvn_tex *t, const int crop[4]);
static struct {
    void (*nvn_present)(const nvn_tex *, const int[4]);
    void (*nvn_present_trial)(const nvn_tex *, const int[4], uint64_t);
} *vk, renderer;
#include "cut/control_picture.inc"

static unsigned width_at_dispatch;
static uint64_t tagged;
static void wgr_nvn_present(const nvn_tex *t, const int crop[4]) {
    (void)t, (void)crop;
    HosControlPicture size;
    width_at_dispatch = rx_control_picture(&size) ? size.texture_width : 0;
    ++dispatched;
}
static void present_trial(const nvn_tex *t, const int crop[4], uint64_t generation) {
    tagged = generation;
    wgr_nvn_present(t, crop);
}
static int is(unsigned tw, unsigned th, unsigned w, unsigned h) {
    HosControlPicture s = {0};
    return rx_control_picture(&s) && s.texture_width == tw && s.texture_height == th && s.width == w && s.height == h;
}

int main(void) {
    HosControlPicture size;
    const nvn_tex old = {{2560, 1440}}, next = {{1920, 1080}}, invalid = {{65536, 1080}};
    const int crop[] = {8, 16, 1920, 1080}, empty[] = {0, 0, 0, 0}, partial[] = {0, 0, 800, 0};
    assert(!rx_control_picture(&size));
    rx_nvn_present(&old, crop);
    assert(!rx_control_picture(&size));   /* (the bridge off: nothing noted) */
    hos_control_on = 1;
    rx_nvn_present(&old, crop);
    assert(width_at_dispatch == 2560 && is(2560, 1440, 1920, 1080));
    rx_nvn_present(&next, empty);
    assert(width_at_dispatch == 1920 && is(1920, 1080, 1920, 1080));
    rx_nvn_present(&old, partial);
    assert(is(2560, 1440, 2560, 1440));
    rx_nvn_present(&invalid, empty);
    assert(!rx_control_picture(&size));
    rx_nvn_present(&next, 0);
    assert(is(1920, 1080, 1920, 1080));
    rx_nvn_present(0, empty);
    assert(!rx_control_picture(&size) && dispatched == 7);
    renderer.nvn_present_trial = present_trial;
    vk = &renderer;
    rx_nvn_present_trial(&old, crop, 17);
    assert(dispatched == 8 && tagged == 17 && width_at_dispatch == 2560 && is(2560, 1440, 1920, 1080));
    puts("ok");
    return 0;
}

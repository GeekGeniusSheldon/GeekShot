/* A game's controller reads and outputs go to the builder's pads whenever the builder serves them (host/hos_sdl.c's axis
   wrapper and outputs, PAD_REMOTE, as they are; #2822 B12: HD rumble, DualSense effects, trigger motors, HID reports);
   ordinary SDL calls stay local. PADS_OUTPUTS: the outputs; else the stick. */
#if !PADS_OUTPUTS
#include <stdint.h>
#include <stdio.h>
static int remote, native_calls;
int game_builder_pads_remote(void) { return remote; }
int16_t game_builder_pad_axis(void *pad, int axis) { (void)pad; return axis == 0 ? 24000 : 0; }
static int16_t native_axis(void *pad, int axis) { (void)pad; (void)axis; native_calls++; return 0; }
#define CALL(type, fn) native_axis
#include "cut/pads_remote_macro.inc"
#include "cut/pads_axis.inc"
int main(void) {
    if (hos_sdl_pad_axis((void *)1, 0) != 0 || native_calls != 1) return 1;
    remote = 1;
    if (hos_sdl_pad_axis((void *)1, 0) != 24000 || native_calls != 1) {
        fputs("FAIL: a confined pad did not read the builder's stick\n", stderr); return 1;
    }
    return 0;
}
#else
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d %s\n", __LINE__, #x); return 1; } } while (0)
static int remote, version = 3, native, builder;
static char last[16];
int game_builder_pads_remote(void) { return remote; }
int game_builder_pad_effect(void *pad, const void *data, int size) { (void)pad, (void)data; builder++; strcpy(last, "effect"); return size == 10; }
int game_builder_pad_rumble_triggers(void *pad, uint16_t l, uint16_t r, uint32_t ms) { (void)pad; builder++; strcpy(last, "triggers"); return l == 1 && r == 2 && ms == 200; }
int game_builder_pad_hid_write(void *pad, const void *data, int size) { (void)data; builder++; strcpy(last, "write"); return pad == (void *)3 ? size : -1; }
void game_builder_pad_hid_close(void *pad) { (void)pad; builder++; strcpy(last, "close"); }
static int native_bool(void) { native++; return 1; }
static void *native_open(void) { native++; return (void *)99; }
static struct { void *PadEffect, *PadTriggers, *HidOpenPath, *HidWrite, *HidClose; } f = {
    (void *)native_bool, (void *)native_bool, (void *)native_open, (void *)native_bool, (void *)native_bool};
#define CALL(type, fn) ((type)f.fn)
static const char *hos_sdl_pad_path(void *pad) { (void)pad; return "path"; }
#include "cut/pads_remote_macro.inc"
#include "cut/pads_remote_void.inc"
#include "cut/pads_outputs.inc"
int main(void) {
    const unsigned char packet[10] = {0x10};
    remote = 1;
    CHECK(hos_sdl_pad_has_effect());
    CHECK(hos_sdl_pad_effect((void *)3, packet, 10) == 1 && !strcmp(last, "effect"));
    CHECK(hos_sdl_pad_rumble_triggers((void *)3, 1, 2, 200) == 1 && !strcmp(last, "triggers"));
    CHECK(hos_sdl_pad_hid_can((void *)3) && !hos_sdl_pad_hid_can(NULL));
    void *hid = hos_sdl_pad_hid_open((void *)3);
    CHECK(hid == (void *)3);   /* (no path: the pad's own handle, its reports the builder's to write) */
    CHECK(hos_sdl_hid_write(hid, packet, 10) == 10 && !strcmp(last, "write"));
    hos_sdl_hid_close(hid);
    CHECK(!strcmp(last, "close") && builder == 4 && native == 0);
    remote = 0;   /* (the game's own SDL: as before) */
    CHECK(hos_sdl_pad_effect((void *)3, packet, 10) == 1 && hos_sdl_pad_hid_open((void *)3) == (void *)99);
    CHECK(builder == 4 && native == 2);
    return 0;
}
#endif

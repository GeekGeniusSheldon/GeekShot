/* The motion filter's learned bias kept by the builder's device id (host/pad_sdl.c): a second controller of one kind
   starts unlearned; 8 kept, the oldest replaced. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
static struct { float bias[3], learned_t; } motion;
#include "cut/input_hid_bias.inc"
/* the filter learned bias b of the device read now */
static void learned(uint32_t device, float b) {
    motion_hid_device = device, motion.bias[0] = b, motion.learned_t = 1;
    motion_keep_hid_bias();
}
static float kept(uint32_t device) {
    const int i = motion_hid_bias_slot(device, 0);
    return i < 0 ? -1 : motion_hid_bias[i].bias[0];
}
int main(void) {
    learned(0x1111, 0.5f);
    CHECK(kept(0x1111) == 0.5f);
    CHECK(kept(0x2222) == -1);                 /* a second controller of that kind: starts unlearned */
    learned(0x2222, 0.25f);
    CHECK(kept(0x1111) == 0.5f && kept(0x2222) == 0.25f);   /* each its own */
    learned(0x1111, 0.75f);
    CHECK(kept(0x1111) == 0.75f);              /* learned again: its own entry */
    CHECK(kept(0) == -1);                      /* (no device: nothing) */
    motion_hid_device = 0, motion.learned_t = 1, motion_keep_hid_bias();
    CHECK(motion_hid_bias_slot(0, 1) == -1);
    motion_hid_device = 0x3333, motion.learned_t = 0, motion_keep_hid_bias();
    CHECK(kept(0x3333) == -1);                 /* (nothing learned: nothing kept) */
    for (uint32_t d = 0x10; d < 0x10 + MOTION_HID_BIASES - 1; d++) learned(d, (float)d);
    CHECK(kept(0x2222) == -1);                 /* 8 kept: the one kept longest ago replaced */
    CHECK(kept(0x1111) == 0.75f && kept(0x10) == 16.0f);
    puts("ok");
    return 0;
}

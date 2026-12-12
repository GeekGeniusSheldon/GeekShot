/* The SDL2 microphone ring (mic2_push, mic2_lock) and SDL3's read through hos_sdl_mic_read (host/hos_sdl.c, cut), without
   SDL: a wrap keeps the newest bytes, each read takes the device lock, an SDL3 error is no samples. */
#include <stdint.h>
#include <string.h>
#include <assert.h>
static int version, lock_calls, unlock_calls;
static struct { int ok; void *GetData, *LockDevice, *UnlockDevice; } rec;
static void take_lock(uint32_t dev) { (void)dev; lock_calls++; }
static void release_lock(uint32_t dev) { (void)dev; unlock_calls++; }
static int read_three(void *mic, void *dst, int count) {
    (void)mic;
    int16_t sample = 1234;
    if (count < 2) return -1;
    memcpy(dst, &sample, 2); return 2;
}
#include "cut/mic_sdl.inc"
int main(void) {
    rec.ok = 1; rec.LockDevice = (void *)take_lock; rec.UnlockDevice = (void *)release_lock;
    uint8_t ring[8] = {0}, in[12] = {0,1,2,3,4,5,6,7,8,9,10,11}, out[8] = {0};
    Mic2 mic = {1, ring, sizeof ring, 0, 0}; version = 2;
    mic2_push(&mic, in, 6);
    assert(hos_sdl_mic_read(&mic, out, 4) == 4 && !memcmp(out, in, 4));
    mic2_push(&mic, in + 6, 6); /* (a wrap: only the newest eight bytes remain) */
    assert(hos_sdl_mic_read(&mic, out, 8) == 8 && !memcmp(out, in + 4, 8));
    assert(lock_calls == 2 && unlock_calls == 2);
    version = 3; rec.GetData = (void *)read_three;
    int16_t sample = 0;
    assert(hos_sdl_mic_read(&mic, &sample, 2) == 2 && sample == 1234);
    assert(hos_sdl_mic_read(&mic, &sample, 1) == 0);
    assert(hos_sdl_mic_read(0, &sample, 2) == 0);
    return 0;
}

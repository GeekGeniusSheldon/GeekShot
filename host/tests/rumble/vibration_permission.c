/* nn_hid.c's PermitVibration(false) stops both HD backends and the motors, drops the game's values until restored, and
   IsVibrationPermitted says so. */
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "c_check.h"
typedef int SRWLOCK;
typedef long LONG;
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *lock) { (void)lock; }
static void ReleaseSRWLockExclusive(SRWLOCK *lock) { (void)lock; }
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG old = *p; *p = v; return old; }
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG e) { LONG old = *p; if (old == e) *p = v; return old; }
typedef struct { uint64_t args[3], result; } Context;
#define HLE(name) static void name(Context *c)
#define ARG(n) (c->args[n])
#define RET(v) (c->result = (v))
#define GP(p) ((void *)(uintptr_t)(p))
#define G32(p) (*(uint32_t *)GP(p))
#define hos_log(...) ((void)0)
static float hd[2][4], rh[2][4], motors[2];
static int hd_calls, rh_calls, motor_calls;
void hos_sdl_rumble_hd(int side, const float value[4]) { memcpy(hd[side], value, sizeof hd[side]); hd_calls++; }
void rh_push(int side, const float value[4]) { memcpy(rh[side], value, sizeof rh[side]); rh_calls++; }
void hos_sdl_rumble(float low, float high) { motors[0] = low, motors[1] = high; motor_calls++; }
#include "cut/vibration_permission.inc"
static void permit(Context *c, int allowed) { c->args[0] = (uint64_t)allowed; _ZN2nn3hid6detail15PermitVibrationEb(c); }
static int permitted(Context *c) {
    uint8_t value = 2;
    c->args[0] = (uintptr_t)&value;
    _ZN2nn3hid6detail20IsVibrationPermittedEPb(c);
    return value;
}
#define SAME(a, b) (memcmp(a, b, sizeof(float[4])) == 0)
int main(void) {
    Context c = {{0}, 0};
    uint32_t handles[2] = {3, 3 | (1u << 16)};
    const float left[4] = {0.3f, 160.0f, 0.0f, 320.0f}, right[4] = {0.0f, 160.0f, 0.4f, 320.0f}, idle[4] = {0.0f, 160.0f, 0.0f, 320.0f};
    CHECK(permitted(&c) == 1);
    vibration_send((uintptr_t)&handles[0], (uintptr_t)left);
    vibration_send((uintptr_t)&handles[1], (uintptr_t)right);
    CHECK(SAME(hd[0], left) && SAME(hd[1], right) && SAME(rh[0], left) && SAME(rh[1], right) && motors[0] > 0 && motors[1] > 0);
    permit(&c, 0);
    CHECK(permitted(&c) == 0);
    for (int side = 0; side < 2; side++)
        CHECK(SAME(hd[side], idle) && SAME(rh[side], idle) && vibration_amp[side][0] == 0 && vibration_amp[side][1] == 0);
    CHECK(motors[0] == 0 && motors[1] == 0);
    const int hc = hd_calls, rc = rh_calls, mc = motor_calls;
    vibration_send((uintptr_t)&handles[0], (uintptr_t)left);
    vibration_send((uintptr_t)&handles[1], (uintptr_t)right);
    CHECK(hd_calls == hc && rh_calls == rc && motor_calls == mc);
    permit(&c, 1);
    CHECK(permitted(&c) == 1);
    vibration_send((uintptr_t)&handles[0], (uintptr_t)left);
    CHECK(hd_calls == hc + 1 && rh_calls == rc + 1 && motor_calls == mc + 1);
    CHECK(SAME(hd[0], left) && SAME(rh[0], left) && SAME(hd[1], idle) && SAME(rh[1], idle) && motors[0] > 0 && motors[1] == 0);
    vibration_send((uintptr_t)&handles[1], (uintptr_t)right);
    CHECK(SAME(hd[1], right) && SAME(rh[1], right) && motors[0] > 0 && motors[1] > 0);
    return LS_DONE();
}
void hos_headset_rumble_side(int side, float amp) { (void)side, (void)amp; }   /* (host/headset_pad.c: no headset) */

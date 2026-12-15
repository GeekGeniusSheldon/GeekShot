/* nn_hid.c's pads_read asks XInput only on a thread of its own, never the game's (an empty slot's XInputGetState is slow:
   a hitch every second), and its pad still reaches the game; an idle XInput-only pad counts as one, unplugged as none. */
#include "cut/input_api_sw_bind.inc"
#include "cut/input_api_pad.inc"
;
#include "cut/input_api_keys.inc"
;
#include "cut/xinput_touchpad.inc"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "c_check.h"
#include "model_xinput.h"
#define ERROR_DEVICE_NOT_CONNECTED 1167

/* the game's thread, and what the fake XInput saw */
static pthread_t game_thread;
static volatile int asked_on_game, asked_elsewhere, empty_asked_elsewhere;
static int fake_connected = 1, fake_buttons = 1;   /* (an idle pad has no buttons) */
static DWORD WINAPI fake_xinput(DWORD user, XINPUT_STATE *s) {
    if (pthread_equal(pthread_self(), game_thread)) __atomic_add_fetch(&asked_on_game, 1, __ATOMIC_RELAXED);
    else {
        __atomic_add_fetch(&asked_elsewhere, 1, __ATOMIC_RELAXED);
        if (user) __atomic_add_fetch(&empty_asked_elsewhere, 1, __ATOMIC_RELAXED);
    }
    if (user) return ERROR_DEVICE_NOT_CONNECTED;   /* (slots 1 to 3: empty) */
    if (!fake_connected) return ERROR_DEVICE_NOT_CONNECTED;
    memset(s, 0, sizeof *s);
    if (fake_buttons) s->Gamepad.wButtons = XINPUT_GAMEPAD_A;
    return ERROR_SUCCESS;
}
static XInputGetStateFn xinput_get = fake_xinput;

static HMODULE LoadLibraryExA(const char *name, void *file, unsigned flags) { (void)name; (void)file; (void)flags; return NULL; }
static HMODULE LoadLibraryA(const char *name) { (void)name; return NULL; }
static void *GetProcAddress(HMODULE m, const char *name) { (void)m; (void)name; return NULL; }
static LONG InterlockedExchange(volatile LONG *p, LONG v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
typedef pthread_rwlock_t SRWLOCK;
#define SRWLOCK_INIT PTHREAD_RWLOCK_INITIALIZER
static void AcquireSRWLockShared(SRWLOCK *p) { pthread_rwlock_rdlock(p); }
static void ReleaseSRWLockShared(SRWLOCK *p) { pthread_rwlock_unlock(p); }
static void AcquireSRWLockExclusive(SRWLOCK *p) { pthread_rwlock_wrlock(p); }
static void ReleaseSRWLockExclusive(SRWLOCK *p) { pthread_rwlock_unlock(p); }
struct start { LPTHREAD_START_ROUTINE fn; void *arg; };
static void *thread_start(void *p) { struct start s = *(struct start *)p; free(p); s.fn(s.arg); return NULL; }
static HANDLE CreateThread(void *attr, size_t stack, LPTHREAD_START_ROUTINE fn, void *arg, DWORD flags, DWORD *id) {
    (void)attr; (void)stack; (void)flags; (void)id;
    struct start *s = malloc(sizeof *s);
    s->fn = fn, s->arg = arg;
    pthread_t t;
    if (pthread_create(&t, NULL, thread_start, s)) return NULL;
    pthread_detach(t);
    return (HANDLE)1;
}
/* (the clock and the sleeps run ten times fast together: the one-second retries take a tenth of one) */
static void Sleep(DWORD ms) { struct timespec t = {ms / 10000, (long)(ms % 10000) * 100000L}; nanosleep(&t, NULL); }
static int64_t hos_now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return ((int64_t)t.tv_sec * 1000000000LL + t.tv_nsec) * 10;
}
int setting_value(const char *field, int otherwise) {
    return !strcmp(field, "stick_dead_zone_percent") ? 20
         : !strcmp(field, "invert_camera_x") || !strcmp(field, "invert_camera_y") ? 0
         : otherwise;
}
int hos_sdl_pads(uint64_t *buttons, int32_t stick[4], int *deck_builtin_input, int *r2_pull, int *touch_presses) {
    if (r2_pull) *r2_pull = 0;
    if (touch_presses) *touch_presses = 0;   /* (SDL has no pads) */
    (void)buttons; (void)stick; (void)deck_builtin_input;
    return 0;
}
static void binds_load(void) {}
static void binds_fresh(void) {}
static int pad_bind[HOS_KEY_N][2] = {[HOS_KEY_TOGGLE_HUD] = {-1, -1}};
static int sampled_pad(int i, int k) { return pad_bind[i][k]; }
static LONG hud_bind_generation;
static uint64_t oc_consumed_pads;
#include "host_settings.h"
static const signed char pad_default[HOS_SW_N] = {1, 0, 3, 2, 7, 8, 9, 10, 15, 16, 6, 4, 13, 11, 14, 12};
static volatile LONG pad_count_now;
void hos_stick_range(int percent, int32_t v[4]);
#include "host/stick_filter.h"
#include "cut/xinput_pads.inc"
static void ff_pad_poll(uint64_t raw) { (void)raw; }   /* (nn_hid.c's Fast-forward toggle: a poll's trigger presses; its latch is host/tests/input/fast_forward_toggle.c's) */

int main(void) {
    for (int i = 0; i < HOS_SW_N; i++) pad_bind[i][0] = pad_default[i], pad_bind[i][1] = -1;
    game_thread = pthread_self();
    const int64_t start = hos_now_ns();
    int a_seen = 0;
    while (hos_now_ns() - start < 1500000000LL) {   /* (past the empty slots' one-second retry) */
        uint64_t buttons = 0;
        int32_t stick[4] = {0};
        pads_read(&buttons, stick, NULL);
        a_seen |= (__atomic_load_n(&pad_raw_now, __ATOMIC_RELAXED) >> HOS_PAD_SOUTH) & 1;
        Sleep(3);   /* (past pads_read's 2 ms cache) */
    }
    if (asked_on_game)
        fprintf(stderr, "the game's thread asked XInputGetState %d times (%d elsewhere)\n", asked_on_game, asked_elsewhere);
    CHECK(asked_on_game == 0);
    CHECK(asked_elsewhere > 0);
    CHECK(empty_asked_elsewhere >= 6);   /* (the three empty slots, asked again after a second, by the thread) */
    CHECK(a_seen);
    /* (the keyboard policy's count: an idle XInput-only controller is a controller, and an unplugged one is not) */
    fake_buttons = 0;
    Sleep(120);
    { uint64_t b = 0; int32_t st[4] = {0}; pads_read(&b, st, NULL); }
    CHECK(__atomic_load_n(&pad_count_now, __ATOMIC_RELAXED) == 1);
    fake_connected = 0;
    /* (the disconnected slot is asked again after one second, by the thread: on a loaded machine later, so up to 10 s) */
    for (int w = 0; w < 100; w++) {
        Sleep(100);
        uint64_t b = 0; int32_t st[4] = {0}; pads_read(&b, st, NULL);
        if (w >= 11 && __atomic_load_n(&pad_count_now, __ATOMIC_RELAXED) == 0) break;
    }
    CHECK(__atomic_load_n(&pad_count_now, __ATOMIC_RELAXED) == 0);
    return LS_DONE();
}
int hos_headset_pads(uint64_t *raw, int32_t stick[4]) { (void)raw; (void)stick; return 0; }   /* (host/headset_pad.c: no headset) */

/* In Windows' Xbox mode (#3399) only the process in front gets a controller's input, so the game reads XInput's pads
   beside the builder's SDL (which reads them at rest); off it XInput is left to SDL; the mode asked once a second.
   argv[1]: no-api, a Windows without the gaming experience API set (never Xbox mode). */
#include "cut/input_api_sw_bind.inc"
#include "cut/input_api_pad.inc"
;
#include "cut/input_api_keys.inc"
;
#include "cut/xinput_touchpad.inc"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
#include "model_xinput.h"
static XInputGetStateFn xinput_get;   /* (never asked: the test publishes the XInput thread's reading itself) */
/* Windows: the gaming experience API set is there or not (api_set), and in Xbox mode or not (xbox_mode); how many times
   the game asked */
static int api_set = 1, xbox_mode, xbox_asked;
static int WINAPI fake_is_xbox_mode(void) { xbox_asked++; return xbox_mode; }
static int fake_module;
static HMODULE load(const char *name) {
    return api_set && !strcmp(name, "api-ms-win-gaming-experience-l1-1-0.dll") ? (HMODULE)&fake_module : NULL;
}
static HMODULE LoadLibraryExA(const char *name, void *file, unsigned flags) { (void)file; (void)flags; return load(name); }
static HMODULE LoadLibraryA(const char *name) { return load(name); }
static void *GetProcAddress(HMODULE m, const char *name) {
    return m == (HMODULE)&fake_module && !strcmp(name, "IsGamingFullScreenExperienceActive") ? (void *)fake_is_xbox_mode
                                                                                              : NULL;
}
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static void AcquireSRWLockShared(SRWLOCK *p) { (void)p; }
static void ReleaseSRWLockShared(SRWLOCK *p) { (void)p; }
static void AcquireSRWLockExclusive(SRWLOCK *p) { (void)p; }
static void ReleaseSRWLockExclusive(SRWLOCK *p) { (void)p; }
static HANDLE CreateThread(void *a, size_t s, LPTHREAD_START_ROUTINE fn, void *arg, DWORD f, DWORD *id) { (void)a; (void)s; (void)fn; (void)arg; (void)f; (void)id; return NULL; }
static void Sleep(DWORD ms) { (void)ms; }
static int64_t now_ns = 1000000000LL;
static int64_t hos_now_ns(void) { return now_ns; }
int setting_value(const char *field, int otherwise) {
    return !strcmp(field, "stick_dead_zone_percent") ? 20
         : !strcmp(field, "invert_camera_x") || !strcmp(field, "invert_camera_y") ? 0
         : otherwise;
}
static int sdl_count = 1;      /* (the controllers SDL has open: one, read at rest, as the builder's in Xbox mode) */
int hos_sdl_pads(uint64_t *buttons, int32_t stick[4], int *deck_builtin_input, int *r2_pull, int *touch_presses) {
    if (r2_pull) *r2_pull = 0;
    if (touch_presses) *touch_presses = 0;
    (void)buttons;
    if (deck_builtin_input) *deck_builtin_input = 0;
    memset(stick, 0, 4 * sizeof *stick);
    return sdl_count;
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

#define PAD(p) (1ULL << HOS_PAD_##p)
static int32_t game_stick[4];
/* one read of the game's, 4 ms after the last: the pads' inputs it got (pad_raw_now, by position) */
static uint64_t game(void) {
    now_ns += 4000000;
    uint64_t b = 0;
    memset(game_stick, 0, sizeof game_stick);
    pads_read(&b, game_stick, NULL);
    return (uint64_t)(uint32_t)__atomic_load_n(&pad_raw_now, __ATOMIC_RELAXED);
}
/* what the XInput thread read last: its buttons (by position) and left stick, one controller there */
static void xinput(uint64_t raw, int32_t lx) {
    const int32_t s[4] = {lx, 0, 0, 0};
    xinput_publish(raw, s, 1);
}
/* the game's reads for ms: what any of them got */
static uint64_t over(int ms) {
    uint64_t got = 0;
    for (int t = 0; t < ms; t += 4) got |= game();
    return got;
}

static int xbox_mode_case(void) {
    for (int i = 0; i < HOS_SW_N; i++) pad_bind[i][0] = pad_default[i], pad_bind[i][1] = -1;

    /* (#3399) Xbox mode on: SDL holds the controller and reads it at rest; XInput has its A held */
    xbox_mode = 1;
    xinput(PAD(SOUTH), 0);
    if (!(over(100) & PAD(SOUTH))) {
        fputs("FAIL: in Xbox mode, XInput's A, held while the builder's SDL reads its controller at rest, never reached "
              "the game (#3399: the Claw 8 EX; an Xbox pad the same)\n", stderr);
        return 1;
    }
    CHECK(game() == PAD(SOUTH));   /* (and keeps reaching it while held) */
    xinput(0, 20000);              /* (let go, the stick pushed: XInput's stick too) */
    CHECK((game() & PAD(SOUTH)) == 0 && game_stick[0] == 20000);   /* (the stick pushed is a way of its own too: HOS_PAD_LS_*) */
    xinput(0, 0);
    CHECK(over(40) == 0);
    /* (Windows is asked at most once a second, not at each read) */
    const int asked = xbox_asked;
    over(500);
    CHECK(xbox_asked <= asked + 1);

    /* Xbox mode turned off while the game runs: within a second XInput's are left to SDL again, as on main */
    xbox_mode = 0;
    over(1100);
    xinput(PAD(SOUTH), 0);
    CHECK((over(500) & PAD(SOUTH)) == 0);
    /* and on again: within a second they count */
    xbox_mode = 1;
    CHECK(over(1100) & PAD(SOUTH));
    CHECK(game() == PAD(SOUTH));
    xinput(0, 0);
    CHECK(over(40) == 0);

    /* no controller in SDL: XInput's pads as before, at once, Xbox mode or not */
    sdl_count = 0;
    xbox_mode = 0;
    over(1100);
    xinput(PAD(NORTH), 0);
    CHECK(game() == PAD(NORTH));
    xinput(0, 0);
    sdl_count = 1;
    CHECK(over(40) == 0);
    puts("PASS: in Xbox mode XInput's presses reach the game beside SDL's controller read at rest; off it they are left "
         "to SDL; the mode followed within a second, Windows asked once a second; with no SDL controller XInput's count "
         "at once");
    return LS_DONE();
}

static int no_api_case(void) {
    for (int i = 0; i < HOS_SW_N; i++) pad_bind[i][0] = pad_default[i], pad_bind[i][1] = -1;
    /* a Windows without the gaming experience API set (before 11 24H2): never in Xbox mode */
    api_set = 0;
    xbox_mode = 1;
    xinput_publish(PAD(SOUTH), (const int32_t[4]){0, 0, 0, 0}, 1);
    uint64_t got = 0;
    for (int t = 0; t < 2000; t += 4) {
        now_ns += 4000000;
        uint64_t b = 0;
        int32_t s[4] = {0};
        pads_read(&b, s, NULL);
        got |= (uint64_t)(uint32_t)__atomic_load_n(&pad_raw_now, __ATOMIC_RELAXED);
    }
    CHECK((got & PAD(SOUTH)) == 0 && xbox_asked == 0);
    return LS_DONE();
}
int main(int argc, char **argv) { (void)argv; return argc > 1 ? no_api_case() : xbox_mode_case(); }
int hos_headset_pads(uint64_t *raw, int32_t stick[4]) { (void)raw; (void)stick; return 0; }   /* (host/headset_pad.c: no headset) */

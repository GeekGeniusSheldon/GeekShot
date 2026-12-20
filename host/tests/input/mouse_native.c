/* Native mouse look's host half (host/mouse_native.c, whole, over mouse_stub/): the switches and rows, the motion with a
   script's (a mod's pointer capture leaves it), the handshake with the controller (the stick's until the camera ran,
   150 ms after, state 3 or 4, no button that takes the stick), the other nodes, ZR's 250 ms wait, the aim sensitivity. */
#include "hos.h"
#include "cut/mouse_native_c.inc"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
uint8_t *fake_heap;
uint64_t hos_heap_size = 64 * 4096;
static int64_t clock_ns = 1000000000LL;
void hos_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vfprintf(stderr, fmt, a); va_end(a); fputc(10, stderr); }
int64_t hos_now_ns(void) { return clock_ns; }
static int32_t move_x, move_y, script_x, script_y;
static int captured = 1, scripted, pointer_held, menu_invert, menu_invert_x, menu_native = 1, movie_active, aim_percent = 100;
int setting_value(const char *field, int otherwise) {
    return !strcmp(field, "invert_mouse_vertical") ? menu_invert : !strcmp(field, "invert_mouse_horizontal") ? menu_invert_x
         : !strcmp(field, "mouse_camera") ? menu_native : !strcmp(field, "mouse_aim_sensitivity") ? aim_percent : otherwise;
}
int hos_input_movie_active(void) { return movie_active; }
static int gyro_turned;
int hos_gyro_aim_take_camera_turn(void) { const int turned = gyro_turned; gyro_turned = 0; return turned; }
int hos_mouse_take(int32_t *dx, int32_t *dy) { *dx = move_x, *dy = move_y; move_x = move_y = 0; return captured; }
void hos_mouse_give_back(int32_t dx, int32_t dy) { move_x += dx, move_y += dy; }
int hos_script_mouse_take(int32_t *dx, int32_t *dy) { *dx = script_x, *dy = script_y; script_x = script_y = 0; return scripted; }
int hos_pointer_held(void) { return pointer_held; }
static int mouse_flip_x;   /* (a mod's transform reversing the motion across: host/pad_mods.c hos_pad_transform_mouse) */
void hos_pad_transform_mouse(int32_t *dx, int32_t *dy) { (void)dy; if (mouse_flip_x) *dx = -*dx; }
int hos_mouse_native(void);
void hos_mouse_native_free(int free);
void hos_mouse_native_stick(int held);
int hos_mouse_cam_on(void);
int hos_mouse_cam_invert(int axis);
void hos_mouse_cam_away(void);
int hos_mouse_cam_ran(int32_t state);
int hos_mouse_cam_free(void);
int hos_mouse_cam_held(void);
int hos_mouse_cam_take(int32_t *dx, int32_t *dy);
void hos_mouse_native_held(int zr, int wheel);
int hos_mouse_cam_nodes_free(void);
void hos_mouse_cam_aim_ran(void);
void hos_mouse_cam_turn_ran(void);
double hos_mouse_cam_aim_scale(void);
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
int main(void) {
    fake_heap = (uint8_t *)calloc(64, 4096);
    move_x = 5, move_y = 3;
    CHECK(hos_mouse_native() == -1);   /* no camera has run yet: the stick takes it */
    CHECK(move_x == 5 && move_y == 3);
    CHECK(hos_mouse_cam_on() == 1 && !hos_mouse_cam_invert(0) && !hos_mouse_cam_invert(1));
    CHECK(hos_mouse_cam_ran(4) == 1);   /* the first run: stale, the mouse starts from the camera's angles */
    CHECK(hos_mouse_cam_free() == 1 && hos_mouse_native() == 1 && move_x == 5);   /* the camera's: the motion stays for it */
    clock_ns += 16666667;
    CHECK(hos_mouse_cam_ran(3) == 0);   /* ran a frame ago */
    int32_t dx, dy;
    CHECK(hos_mouse_cam_take(&dx, &dy) == 1 && dx == 5 && dy == 3 && move_x == 0);
    script_x = 2, scripted = 1, captured = 0, move_x = 1;
    CHECK(hos_mouse_cam_take(&dx, &dy) == 1 && dx == 3 && dy == 0);   /* a test script's motion added (MX=) */
    scripted = 0, captured = 1;
    pointer_held = 1, move_x = 7;
    CHECK(hos_mouse_cam_take(&dx, &dy) == 0 && dx == 0 && move_x == 7);   /* a mod's pointer capture: left alone */
    pointer_held = 0, move_x = 0;
    mouse_flip_x = 1, move_x = 4, move_y = 2, script_x = 1, scripted = 1;
    /* (a mod's transform: the camera's motion, a script's with it, through its factors) */
    CHECK(hos_mouse_cam_take(&dx, &dy) == 1 && dx == -5 && dy == 2);
    mouse_flip_x = 0, scripted = 0;
    hos_mouse_native_stick(1);
    CHECK(hos_mouse_cam_held() == 1);
    hos_mouse_native_stick(0);
    CHECK(hos_mouse_cam_held() == 0);
    gyro_turned = 1;
    CHECK(hos_mouse_cam_held() == 1);
    CHECK(hos_mouse_cam_held() == 0);
    hos_mouse_native_free(0);   /* a button the game takes the stick for */
    CHECK(hos_mouse_cam_free() == 0 && hos_mouse_native() == -1);
    hos_mouse_native_free(1);
    captured = 0;
    CHECK(hos_mouse_native() == 0);   /* not captured: nothing */
    captured = 1;
    hos_mouse_cam_ran(1);   /* (another state is never handed to ran; the free look still asks for 3 or 4) */
    CHECK(hos_mouse_cam_free() == 0);
    hos_mouse_cam_ran(3);
    hos_mouse_cam_away();   /* another camera draws: the stick at once */
    CHECK(hos_mouse_native() == -1);
    clock_ns += 16666667;
    CHECK(hos_mouse_cam_ran(3) == 1);   /* back: stale */
    clock_ns += 200000000LL;   /* no camera for 200 ms (the pause menu): the stick again */
    CHECK(hos_mouse_native() == -1 && hos_mouse_cam_ran(4) == 1);
    menu_invert = menu_invert_x = 1;
    CHECK(hos_mouse_cam_invert(0) && hos_mouse_cam_invert(1));
    menu_native = 2;   /* the menu's Mouse camera off */
    CHECK(hos_mouse_cam_on() == 0);
    menu_native = 1, menu_invert = menu_invert_x = 0;

    /* ---- the other nodes: the aim, the turned cameras, the locked-on aim, Z-targeting ---- */
    clock_ns += 1000000000LL; move_x = move_y = 0;
    CHECK(hos_mouse_native() == -1);   /* nothing live: the stick */
    hos_mouse_native_held(1, 0);   /* ZR goes down: not a button that takes the stick any more */
    move_x = 7;
    CHECK(hos_mouse_native() == 1 && move_x == 7);   /* the motion waits for the aiming node */
    clock_ns += 16666667;
    hos_mouse_cam_aim_ran();   /* the aiming node took it */
    CHECK(hos_mouse_cam_nodes_free() == 1 && hos_mouse_native() == 1);
    hos_mouse_native_held(1, 1);   /* the item wheel: the mouse points, as the stick */
    CHECK(hos_mouse_cam_nodes_free() == 0 && hos_mouse_native() == -1);
    hos_mouse_native_held(1, 0);
    hos_mouse_native_free(0);   /* R: the stick even while ZR is held */
    CHECK(hos_mouse_cam_nodes_free() == 0 && hos_mouse_native() == -1);
    hos_mouse_native_free(1);
    hos_mouse_native_held(0, 0);   /* the aim ends: 150 ms on, the stick again */
    clock_ns += 200000000LL;
    CHECK(hos_mouse_native() == -1);
    hos_mouse_native_held(1, 0); move_x = 50;   /* ZR with nothing to aim */
    CHECK(hos_mouse_native() == 1 && move_x == 50);
    clock_ns += 300000000LL;
    CHECK(hos_mouse_native() == -1 && move_x == 0);   /* what waited is dropped, not pushed into the stick */
    move_x = 5;
    CHECK(hos_mouse_native() == -1 && move_x == 5);
    hos_mouse_native_held(0, 0); move_x = 0;
    hos_mouse_cam_turn_ran();   /* riding, an event's camera, the locked-on aim, Z-targeting */
    CHECK(hos_mouse_native() == 1);
    clock_ns += 200000000LL;
    CHECK(hos_mouse_native() == -1);
    /* the menu's Mouse aim sensitivity: 25 to 400 percent of the camera's; outside it, the camera's */
    CHECK(hos_mouse_cam_aim_scale() == 1.0);
    aim_percent = 200; CHECK(hos_mouse_cam_aim_scale() == 2.0);
    aim_percent = 25; CHECK(hos_mouse_cam_aim_scale() == 0.25);
    aim_percent = 24; CHECK(hos_mouse_cam_aim_scale() == 1.0);
    aim_percent = 401; CHECK(hos_mouse_cam_aim_scale() == 1.0);
    aim_percent = 100;
    /* an input recording: ZR leaves the follow camera to the game, and the motion waits for no aim */
    movie_active = 1;
    hos_mouse_cam_ran(4);
    CHECK(hos_mouse_cam_free() == 1);
    hos_mouse_native_held(1, 0); move_x = 10;
    CHECK(hos_mouse_cam_free() == 0 && hos_mouse_native() == -1 && move_x == 10);
    hos_mouse_native_held(0, 0);
    CHECK(hos_mouse_cam_free() == 1);
    movie_active = 0;
    return fails != 0;
}

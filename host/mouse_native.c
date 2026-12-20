/* (longshot) Native mouse look (the Insert menu's "Mouse camera", off by default):
   the captured mouse turns the player camera's own yaw and pitch, in degrees, with no dead zone, no response curve, no
   smoothing and no top speed, in place of the mouse as the right stick (nn_hid.c's mouse_stick).

   Where the angles are: the player camera's update, f_80644c80 (a virtual method, the camera in x0), calls the game side's
   mouse look first (the hook site camera.update, game/sites/sites.toml; game/crates/game-core's camera::mouse turns the angles),
   on the game's thread, once a frame while that camera runs. This file keeps what the host must own: the switches and
   the menu's rows, the mouse's motion, the handshake with the controller's reads (nn_hid.c) and the clock the camera
   last ran by (hos_mouse_cam_*, through host-sys's mouse). The camera holds its pitch limits at +0x178 ({-85, 89} in the field), its pitch at +0x18c and its yaw at +0x1a4.
   The game turns them by the right stick in f_80649c10 (yaw, wrapped at 180) and f_8064b770 (pitch, within the limits),
   which f_80644c80 calls only while the stick is out of its dead zone (found with hardware write watchpoints on the two
   angles in Kokiri Forest). Yaw falls as the view turns right and pitch rises as it tilts down.

   The camera's state at +0x204 is 3 while it follows Link by itself, and then it eases the pitch back toward its rest and,
   as Link walks, turns the yaw back behind him; the right stick makes it 4 (the player's), where the angles stay. The
   mouse does not move the stick, so the game's follow kept easing the view back toward Link's: after a while of playing,
   the camera drifted to where Link faced. So the angles the mouse chose are the mouse look's own (game_core::camera::mouse's target
   angles), put back into the camera every frame: the camera's update still runs inside the frame -- its easing, its
   follow, its collision -- but what it does to the angles never adds up over the frames. That is while the mouse
   turned the camera last: once the camera's keys or a pad have (nn_hid.c, hos_mouse_native_stick), it is the game's own
   camera again, its follow too, until the mouse moves.

   The motion is added before the camera reads its input, so the game's own collision, lock-on and scripted cameras still
   follow. The camera is the mouse's only while the game gives it free control: the hook ran within the last 150 ms, the
   camera's state at +0x204 is 3 or 4, and the game holds none of the buttons that take the right stick for its own use
   (L, the item wheel; R — nn_hid.c says which with hos_mouse_native_free). Otherwise (a menu, an item wheel, the pause
   menu, cutscenes with another camera, a build the hooks did not find their place in) the motion is the right stick as
   before, or the other nodes' above, so the game's own menus and selections still take it.

   Not only the camera that follows Link: the aim (the slingshot, the bow, the hookshot, first person), the aim while
   locked on, Z-targeting's manual mode, and riding and the tail, fixed and event/talk cameras the stick turns each take
   the mouse's motion the same way (game_core::camera::mouse's nodes, at their own sites). This file keeps their half too:
   whose the motion is at each read of the controller (hos_mouse_native: the aiming node's, another node's, the follow
   camera's or the stick's), ZR and the item wheel (hos_mouse_native_held), the menu's Mouse aim sensitivity and
   HOS_MOUSE_DEBUG. ZR is not among the buttons that take the stick here: the aiming node takes the motion itself, and
   after ZR goes down the motion waits up to 250 ms for its first update. While an input recording is written or played
   those nodes take the mouse as the right stick, as before (the recording holds that stick), and ZR leaves the follow
   camera to the game again.

   The sensitivity is the mouse's (the menu's Mouse sensitivity, - and =): 0.1 degrees a count at 1. The
   menu's Invert mouse vertical flips up and down, its Invert mouse horizontal left and right. The game's own camera inversion turns the right stick around, which the mouse is not here, and so do the
   menu's Invert camera X and Y (a pad's stick): these two rows are the mouse's. */
#include "hos.h"
#include <stdint.h>
#include <stdlib.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifndef LONGSHOT_ENV_H   /* (env_on: the switches' one rule) */
#include "../gpu/vk/compat/longshot_env.h"
#endif
#include "game_settings.h"   /* the game's settings snapshot */

int hos_mouse_take(int32_t *dx, int32_t *dy);                                   /* display.c */
int hos_script_mouse_take(int32_t *dx, int32_t *dy);                            /* nn_hid.c: the script's MX=, MY= */
void hos_mouse_give_back(int32_t dx, int32_t dy);                               /* display.c */
int hos_pointer_held(void);   /* (pad_mods.h: a mod's pointer capture has the mouse) */
void hos_pad_transform_mouse(int32_t *dx, int32_t *dy);   /* (pad_mods.h: a mod's transform's mouse factors) */
int hos_input_movie_active(void);   /* (input_movie.c: an input recording is written or played) */

#define LIVE_NS 150000000LL   /* (the camera ran this recently: it takes the mouse) */
/* (the camera's state at +0x204: 3 while it follows Link by itself, where the right stick takes it over, 4 the player's) */
#define STATE_FOLLOWS 3
#define STATE_PLAYER 4

static volatile LONG64 last_hook_ns;
static volatile LONG last_state = -1;   /* (the last camera's state at +0x204) */
static volatile LONG camera_left_free = 1;     /* (nn_hid.c: the game leaves the camera to the player this frame) */
static volatile LONG stick_held;        /* (nn_hid.c: the camera's keys or a pad turn the camera this frame) */
/* (the other nodes: the aiming node's update, or a turn function, the locked-on aim or Z-targeting, took the mouse then
   (hos_mouse_cam_aim_ran, hos_mouse_cam_turn_ran); ZR, the aim, and L, the item wheel, as nn_hid.c reads them, and when
   ZR went down) */
static volatile LONG64 aim_hook_ns, turn_hook_ns, zr_down_ns;
static volatile LONG zr_held, wheel_held;
#define AIM_WAIT_NS 250000000LL   /* (after ZR goes down the motion waits this long for the aiming node's first update) */

/* the menu's Mouse camera */
static int native_on(void) { return HOS_SETTING(mouse_camera, 0) == 1; }   /* (2: Off) */

static int invert_y(void) { return HOS_SETTING(invert_mouse_vertical, 0); }   /* (Controls' Invert mouse vertical) */
static int invert_x(void) { return HOS_SETTING(invert_mouse_horizontal, 0); }   /* (Controls' Invert mouse horizontal) */

/* Whether the other nodes take the mouse natively: Mouse camera Native, and no input recording written or played (the
   recording holds their stick instead) */
static int natives_on(void) { return native_on() && !hos_input_movie_active(); }

/* HOS_MOUSE_DEBUG=1: the log says whose the mouse is at each change, the lock-on nodes and their modes, the aims'
   starts and the follow camera after each aim (game_core::camera::mouse). Off by default. */
static int debug_on(void) {
    static int env = -1;
    if (env < 0) env = env_on("HOS_MOUSE_DEBUG");
    return env;
}

static void debug_owner(const char *whose) {
    static const char *last;
    if (debug_on() && whose != last) last = whose, hos_log("mouse native: the mouse is %s", whose);
}

/* Whether the game gives the camera to the player now: its update ran within the last 150 ms, its state is one the
   right stick turns (3 or 4), and none of the buttons the game takes the stick for is held. Otherwise the mouse is the
   right stick, as in As the stick: in a menu, an item wheel, a lock-on or a scripted camera. While an input recording
   is written or played ZR, the aim, is one of those buttons too (see the top) */
static int free_look(void) {
    if (hos_now_ns() - InterlockedCompareExchange64(&last_hook_ns, 0, 0) >= LIVE_NS) return 0;
    const int state = last_state;
    return (state == STATE_FOLLOWS || state == STATE_PLAYER) && camera_left_free != 0 &&
           !(zr_held && hos_input_movie_active());
}

/* Whether the aiming node, or another node, takes the mouse now: it ran within the last 150 ms, and neither L, R nor
   the item wheel holds the stick */
static int nodes_free(void) { return camera_left_free && !wheel_held; }
static int aim_live(void) {
    return nodes_free() && hos_now_ns() - InterlockedCompareExchange64(&aim_hook_ns, 0, 0) < LIVE_NS;
}
static int turn_live(void) {
    return nodes_free() && hos_now_ns() - InterlockedCompareExchange64(&turn_hook_ns, 0, 0) < LIVE_NS;
}

/* nn_hid.c, with each read of the controller: 1 while the game leaves the camera to the player, 0 while it takes the
   right stick for its own use (L, the item wheel; R) */
void hos_mouse_native_free(int free) { InterlockedExchange(&camera_left_free, free ? 1 : 0); }

/* nn_hid.c, with each read of the controller: 1 while the player's own right stick (the camera's keys, a pad) turns the
   camera this frame. The game has then moved the angles itself, so they are the mouse's new start: the stick and the
   mouse both turn the camera instead of undoing each other. */
void hos_mouse_native_stick(int held) { InterlockedExchange(&stick_held, held ? 1 : 0); }

/* nn_hid.c, with each read of the controller: whether ZR (the aim) and L (the item wheel) are held */
void hos_mouse_native_held(int zr, int wheel) {
    if (zr && !InterlockedExchange(&zr_held, 1)) InterlockedExchange64(&zr_down_ns, hos_now_ns());
    if (!zr) InterlockedExchange(&zr_held, 0);
    InterlockedExchange(&wheel_held, wheel ? 1 : 0);
}

/* ---- the game side's mouse look (game/crates/game-core's camera::mouse, through host-sys's mouse), at each camera update ---- */

/* 1 while the native mouse camera is on (the menu's Mouse camera) */
int hos_mouse_cam_on(void) { return native_on(); }

/* the menu's Invert mouse horizontal (axis 0) or vertical (1), or their switches */
int hos_mouse_cam_invert(int axis) { return axis ? invert_y() : invert_x(); }

/* The camera is not the view now (a state other than 3 or 4): the stick takes the next motion at once, not one burst
   once the 150 ms run out */
void hos_mouse_cam_away(void) { InterlockedExchange64(&last_hook_ns, 0); }

/* The camera is the view and ran now, in its state: 1 when it had not for 150 ms (the mouse starts again from the camera's
   angles), else 0 */
int hos_mouse_cam_ran(int32_t state) {
    const int stale = hos_now_ns() - InterlockedCompareExchange64(&last_hook_ns, 0, 0) >= LIVE_NS;
    InterlockedExchange64(&last_hook_ns, hos_now_ns());
    InterlockedExchange(&last_state, state);
    return stale;
}

/* Whether the game gives the camera free control now (free_look), and whether the player's own stick turns it */
int hos_mouse_cam_free(void) { return free_look(); }
int hos_mouse_cam_held(void) {
    const int gyro_moved = hos_gyro_aim_take_camera_turn();
    return stick_held != 0 || gyro_moved;
}

/* The mouse's motion since the last take, with a test script's (MX=, MY=): 1 when the mouse is captured; 0 and nothing
   taken while a mod's pointer capture holds it (the motion is the mod's) */
int hos_mouse_cam_take(int32_t *dx, int32_t *dy) {
    *dx = *dy = 0;
    if (hos_pointer_held()) return 0;
    int32_t sx, sy;
    int captured = hos_mouse_take(dx, dy);
    if (hos_script_mouse_take(&sx, &sy)) captured = 1, *dx += sx, *dy += sy;   /* (a test's motion: MX=, MY=) */
    hos_pad_transform_mouse(dx, dy);   /* (a mod's transform: input.pad.transform's mouse factors, host/pad_mods.c) */
    return captured;
}

/* ---- the other nodes (game_core::camera::mouse's nodes): the aim, the turned cameras, the locked-on aim, Z-targeting ---- */

/* 1 while the controller's read leaves them the mouse: neither L nor R held, the item wheel not open */
int hos_mouse_cam_nodes_free(void) { return nodes_free(); }

/* The aiming node took the mouse now; a turn function, the locked-on aim or Z-targeting did (hos_mouse_native keeps the
   motion for them) */
void hos_mouse_cam_aim_ran(void) { InterlockedExchange64(&aim_hook_ns, hos_now_ns()); }
void hos_mouse_cam_turn_ran(void) { InterlockedExchange64(&turn_hook_ns, hos_now_ns()); }

/* The aims' turn against the camera's: the menu's Mouse aim sensitivity, 25 to 400 percent of the Mouse sensitivity,
   read at each turn; 1 (the camera's own) outside its range */
double hos_mouse_cam_aim_scale(void) {
    const int percent = HOS_SETTING(mouse_aim_sensitivity, 100);
    return percent >= 25 && percent <= 400 ? percent / 100.0 : 1.0;
}

int hos_mouse_cam_debug(void) { return debug_on(); }

/* With each read of the controller (nn_hid.c, the game's threads): 0 if the mouse is not captured, 1 if a camera takes
   its motion (the follow camera, the aiming node while the game aims, or another node the stick turns), -1 if the game
   does not give the camera free control now (a menu, an item wheel, the wheels, no player camera: the right stick takes
   it) */
int hos_mouse_native(void) {
    static int said, waited;
    static int64_t live_ns;   /* (a camera took the mouse then) */
    if (!said) said = 1, hos_log("mouse native: on (the menu's Mouse camera)");
    const int64_t now = hos_now_ns();
    if (aim_live() || turn_live() || free_look()) {
        waited = 0, live_ns = now;
        debug_owner(aim_live() ? "the aiming camera's" : turn_live() ? "another camera's (riding, an event, a lock-on)"
                                                                       : "the camera's that follows Link");
    } else {
        /* ZR is held and a camera had the mouse a moment ago, or ZR just went down: the aiming node's first update is a
           few frames away, and the motion waits for it rather than push the stick meanwhile. When no aiming node comes
           (ZR with nothing to aim), what waited is dropped, so the stick does not get it as one push. Not while an input
           recording is written or played: the aim is the stick's then (natives_on) */
        const int64_t down_ns = InterlockedCompareExchange64(&zr_down_ns, 0, 0);
        if (zr_held && nodes_free() && natives_on() && now - (down_ns > live_ns ? down_ns : live_ns) < AIM_WAIT_NS) {
            waited = 1;
        } else {
            if (waited) {
                int32_t wx, wy;
                waited = 0;
                if (nodes_free()) hos_mouse_take(&wx, &wy);
            }
            debug_owner("the right stick's");
            return -1;
        }
    }
    int32_t dx, dy;
    const int captured = hos_mouse_take(&dx, &dy);   /* (only to know the capture: the motion is the camera's) */
    if (dx || dy) hos_mouse_give_back(dx, dy);
    return captured ? 1 : 0;
}

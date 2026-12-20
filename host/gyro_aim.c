/* (longshot) Custom gyro aiming (the Motion page's Motion style row on Custom; host/gyro_aim.h has the maths).

   The pad thread (host/pad_sdl.c motion_poll, every 4 ms) feeds each reading: the gyroscope's rates with the filter's
   learned bias taken off, the filter's orientation, and whether a finger rests on the touchpad. The turn they make in the
   chosen space is gathered here in degrees. The camera input update (game/sites/sites.toml: camera.gyroStick) calls
   hos_gyro_aim_camera at its first store of the processed stick (s1 x, s0 y, to +0x538 and +0x53c of the camera input
   object in x20): the gathered turn goes into the stick there, so it passes through the game's own inversion, idle test,
   camera speed and the aiming that turns Link with the stick, as the right stick's own part does. A processed stick of 1
   turns the camera 1 degree up, or 1.78 degrees sideways, each 60 Hz frame, times the frames the engine steps (its global
   step, 60 / its rate, or the frame's own time above a 60 cap) and times the Camera speed row: the turn is
   divided by both, so a degree of the controller turns the same angle at every frame rate and camera speed.

   Gyro active "Always" (the default): the gyro turns the camera all the time, and the game never gets the motion. "When the
   game allows": only while the game aims with an item (host/gyro_aim.h gyro_aim_aiming: the hookshot's camera bit, Link's
   bow, slingshot, hookshot or boomerang, the fishing rod's cast aim). Then the game's six-axis sensor reads the pad at rest
   (host/nn_hid.c, hos_gyro_aim_owns_sensor), so its own motion aiming does not add a second turn; outside an aim it reads
   the real motion, so an aim this gate does not know still has the game's own. The turn is degrees of controller times the
   Horizontal and Vertical sensitivity rows (2.0 by default).

   The second hook, hos_gyro_aim_activity, is at the update's last store of its flags (+0x530): bit 4 says the processed
   stick stayed under the game's 10% idle threshold, which a slow turn of the controller does; an update the gyro moved in
   is not idle. */
#include "hos.h"
#include "gyro_aim.h"
#include "game_settings.h"
#include "game_host.h"
#include "hos_motion.h"
#include "pad_mods.h"
#include <math.h>
#include <stdint.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define LINK_ITEM_OFFSET 0xf84
#define LINK_FISHING_OFFSET 0xe58
#define CAM_SETTINGS_OFFSET 0x218
#define CAM_RESET_TIMER_OFFSET 0x5e0        /* 60 Hz frames left of the pause after a camera reset (the right stick's click) */
#define CAM_IDLE 0x10u               /* +0x530 flags: the processed stick under the game's idle threshold */
#define DEG_PER_STICK_X 1.78             /* a processed stick of 1, degrees sideways a frame (1 up) */
#define STALE_NS 100000000LL             /* no camera update this long (a menu, a load): what was gathered is dropped */

static SRWLOCK lock = SRWLOCK_INIT;
static double pending[2];      /* degrees: right, up (before the sensitivity) */
static GyroAimLaser laser;
static int sample_baseline;
static int gate_was_open;      /* (under lock: whether the last sample was collected with the gate open) */
static int reflect_seen;       /* (under lock: the axes a mod's transform reversed at the last sample, bits x, y, z) */
static int64_t last_take_ns, aiming_ns;
static volatile LONG aiming_now;
static int64_t camera_turn_ns;   /* last applied gyro stick turn, consumed by native mouse look */
static _Thread_local const Ctx *moved;   /* the input update whose idle bit needs clearing */
static volatile unsigned gate_epoch;      /* (the window lost focus: no sample gathered before it may turn the camera) */
static volatile unsigned gate_epoch_seen;
static volatile unsigned ownership_epoch; /* (every change of who owns the game's six-axis sensor: host/nn_hid.c, pad_sdl.c) */
static volatile int ownership_state = -1;

int hos_gyro_aim_on(void) { return HOS_SETTING(motion_controls, 1) && HOS_SETTING(motion_style, 0) == 1; }
static int scope_always(void) { return HOS_SETTING(gyro_active, 0) != 1; }   /* (Gyro active: 0 always, 1 when the game allows) */

/* (the window's thread, on losing the focus: samples gathered before it are stale when focus comes back, even if no
   camera update ran between the two) */
void hos_gyro_aim_focus_lost(void) { __atomic_add_fetch(&gate_epoch, 1, __ATOMIC_RELAXED); }

static int owns_sensor_raw(void) {
    if (!hos_gyro_aim_on() || hos_input_movie_active()) return 0;
    return __atomic_load_n(&aiming_now, __ATOMIC_RELAXED) && hos_now_ns() - __atomic_load_n(&aiming_ns, __ATOMIC_RELAXED) <= STALE_NS;
}
static void ownership_note(int owned) {
    int was = __atomic_load_n(&ownership_state, __ATOMIC_RELAXED);
    while (was != owned) {
        if (__atomic_compare_exchange_n(&ownership_state, &was, owned, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            if (was >= 0) __atomic_add_fetch(&ownership_epoch, 1, __ATOMIC_RELAXED);
            break;
        }
    }
}
unsigned hos_gyro_aim_ownership_epoch(void) {
    ownership_note(owns_sensor_raw());
    return __atomic_load_n(&ownership_epoch, __ATOMIC_RELAXED);
}

/* one reading (host/pad_sdl.c): rates in turns a second with the bias off, the world's up seen from the pad (the third
   column of the real filter's orientation, hos_motion_direction), the touchpad, seconds since the last reading (0 for the
   first) */
void hos_gyro_aim_feed(const float rate_tps[3], const float up_f[3], int touched, double dt) {
    if (!hos_gyro_aim_on()) return;
    double w[3], up[3], add[2];
    /* (a mod's transform reverses some of the controller's axes: the reading as the game's six-axis states see it too,
       host/pad_mods.c hos_pad_transform_motion, host/hos_motion.h) */
    float rate_t[3] = {rate_tps[0], rate_tps[1], rate_tps[2]}, up_t[3] = {up_f[0], up_f[1], up_f[2]};
    int sign[3], reflected = 0;
    if (hos_pad_transform_motion(sign)) {
        hos_motion_reflect_turn(rate_t, sign), hos_motion_reflect_vector(up_t, sign);
        reflected = (sign[0] < 0) | (sign[1] < 0) << 1 | (sign[2] < 0) << 2;
    }
    for (int i = 0; i < 3; i++) w[i] = rate_t[i] * 6.283185307179586, up[i] = up_t[i];
    if (!(dt > 0) || dt > 0.05) dt = 0;   /* (the first reading, or a gap: nothing turns across it) */
    int space = HOS_SETTING(gyro_space, 0);
    if (space < 0 || space >= GYRO_AIM_SPACES) space = GYRO_AIM_PLAYER;
    const double deadzone = HOS_SETTING(gyro_dead_zone, 0) / 10.0, tighten = HOS_SETTING(gyro_tightening, 15) / 10.0;
    const int hold = touched && HOS_SETTING(touchpad_pauses_gyro, 1);
    AcquireSRWLockExclusive(&lock);
    const unsigned epoch = __atomic_load_n(&gate_epoch, __ATOMIC_RELAXED);
    const int epoch_changed = epoch != gate_epoch_seen;
    /* (the reflection changed: the readings before it are of the controller seen another way, so the laser's last
       elevation and heading are no baseline for this one; nothing turns across the change) */
    const int reflect_changed = reflected != reflect_seen;
    reflect_seen = reflected;
    const int collecting = __atomic_load_n(&aiming_now, __ATOMIC_RELAXED) &&
                           last_take_ns && hos_now_ns() - last_take_ns <= STALE_NS &&
                           hos_gyro_aim_input_counts();
    if (!collecting) {
        gate_was_open = 0;
        gate_epoch_seen = epoch;
        sample_baseline = 0;
        pending[0] = pending[1] = 0;
        laser = (GyroAimLaser){0};
    } else {
        gate_epoch_seen = epoch;
        if (!gate_was_open || epoch_changed || reflect_changed) {
            /* (the gate closed and opened again, the window lost focus or a mod's reflection changed: the motion
               gathered before the transition is dropped and this reading only establishes a fresh sample boundary) */
            gate_was_open = 1;
            sample_baseline = 0;
            pending[0] = pending[1] = 0;
            laser = (GyroAimLaser){0};
        }
        if (!sample_baseline || dt == 0) {
            dt = 0;
            laser = (GyroAimLaser){0};
            pending[0] = pending[1] = 0;
        }
        sample_baseline = 1;
        gyro_aim_step(space, w, up, dt, deadzone, tighten, hold, &laser, add);
        pending[0] += add[0], pending[1] += add[1];
    }
    ReleaseSRWLockExclusive(&lock);
}

/* 1 while the custom gyro has the motion: the game's six-axis sensor reads the pad at rest (host/nn_hid.c) */
int hos_gyro_aim_owns_sensor(void) {
    const int owned = owns_sensor_raw();
    ownership_note(owned);
    return owned;
}

static uint64_t guest_u64(uint64_t a) { return a && hos_mem_region(a, 8) ? G64(a) : 0; }
static uint32_t guest_u32(uint64_t a) { return a && hos_mem_region(a, 4) ? G32(a) : 0; }

/* The table is immutable once the build answers. Call from the camera thread. */
static uint64_t actor_manager, link_class, global_step;
static void gyro_locations(void) {
    if (actor_manager && link_class && global_step) return;
    const uint64_t *at = NULL;
    const char *const *names = hos_locations_resolved(&at);
    for (size_t i = 0; names && at && names[i]; ++i) {
        if (!strcmp(names[i], "camera.gyroActorManager")) actor_manager = at[i];
        else if (!strcmp(names[i], "camera.gyroLinkClass")) link_class = at[i];
        else if (!strcmp(names[i], "camera.gyroGlobalStep")) global_step = at[i];
    }
}

/* the controlled Link: [[[[[main+0x4c7e0d0]] +0x470] +0x18] +0x270] +0x358, his class checked; 0 when a step is missing */
static uint64_t controlled_link(void) {
    uint64_t p = guest_u64(actor_manager);
    static const uint64_t steps[] = {0, 0x470, 0x18, 0x270, 0x358};
    for (size_t i = 0; i < sizeof steps / sizeof *steps && p; i++) p = guest_u64(p + steps[i]);
    return p && guest_u64(p) == link_class ? p : 0;
}

static int game_aiming(uint64_t object) {
    const uint64_t link = controlled_link();
    const int item = (int)guest_u32(link ? link + LINK_ITEM_OFFSET : 0);
    const int aiming = gyro_aim_aiming(guest_u64(object + CAM_SETTINGS_OFFSET), item, guest_u32(link ? link + LINK_FISHING_OFFSET : 0));
    static int last = -1;
    if (aiming != last) {
        last = aiming;
        hos_log("gyro: %s (Link's item in use %d)", aiming ? "the game aims: the custom gyro turns the camera" : "no aim", item);
    }
    return aiming;
}

static float vget(const Ctx *c, int r) { float f; memcpy(&f, &c->vreg[r][0], 4); return f; }
static void vput(Ctx *c, int r, float f) { uint32_t b; memcpy(&b, &f, 4); c->vreg[r][0] = b, c->vreg[r][1] = 0; }

int hos_gyro_aim_camera(Ctx *c) {
    moved = NULL;
    const int custom = hos_gyro_aim_on();
    if (custom) gyro_locations();
    const uint64_t object = c->x[20];
    const int64_t now = hos_now_ns();
    const int allowed = custom && actor_manager && link_class && global_step && hos_gyro_aim_input_counts() && (scope_always() || game_aiming(object));
    double deg[2];
    AcquireSRWLockExclusive(&lock);
    const unsigned epoch = __atomic_load_n(&gate_epoch, __ATOMIC_RELAXED);
    const int epoch_changed = epoch != gate_epoch_seen;
    gate_epoch_seen = epoch;
    const int fresh = allowed && !epoch_changed && __atomic_load_n(&aiming_now, __ATOMIC_RELAXED) &&
                      last_take_ns && now - last_take_ns <= STALE_NS;
    if (!fresh) {
        laser = (GyroAimLaser){0};
        sample_baseline = 0;
    }
    if (!allowed) gate_was_open = 0;
    __atomic_store_n(&aiming_ns, now, __ATOMIC_RELAXED);
    __atomic_store_n(&aiming_now, allowed, __ATOMIC_RELAXED);
    ownership_note(owns_sensor_raw());
    last_take_ns = now;
    deg[0] = fresh ? pending[0] : 0, deg[1] = fresh ? pending[1] : 0;
    pending[0] = pending[1] = 0;
    ReleaseSRWLockExclusive(&lock);
    if (!allowed || (deg[0] == 0 && deg[1] == 0)) return 0;
    float timer = 0;
    if (hos_mem_region(object + CAM_RESET_TIMER_OFFSET, 4)) memcpy(&timer, GP(object + CAM_RESET_TIMER_OFFSET), 4);
    if ((c->x[21] & 1) || timer > 0) return 0;   /* (the camera takes no input now) */
    float step = 1;
    if (hos_mem_region(global_step, 4)) memcpy(&step, GP(global_step), 4);
    const int speed = HOS_SETTING(camera_speed, 100);
    const double scale = speed >= 50 && speed <= 400 ? speed / 100.0 : 1;
    const double per = (isfinite(step) && step > 0 && step < 16 ? step : 1) * scale;
    const double sens[2] = {HOS_SETTING(horizontal_sensitivity, 20) / 10.0, HOS_SETTING(vertical_sensitivity, 20) / 10.0};
    vput(c, 1, vget(c, 1) + (float)(deg[0] * sens[0] / DEG_PER_STICK_X / per));
    vput(c, 0, vget(c, 0) + (float)(deg[1] * sens[1] / per));
    moved = c;
    __atomic_store_n(&camera_turn_ns, now, __ATOMIC_RELAXED);
    return 0;
}

/* Let the mouse target adopt the actual angles after a gyro stick turn, just as after a physical stick turn. */
int hos_gyro_aim_take_camera_turn(void) {
    const int64_t then = __atomic_exchange_n(&camera_turn_ns, 0, __ATOMIC_RELAXED);
    return then && hos_gyro_aim_on() && hos_gyro_aim_input_counts() && hos_now_ns() - then <= STALE_NS;
}

/* the update's flags in x8, before their last store: an update the gyro moved in is not idle */
int hos_gyro_aim_activity(Ctx *c) {
    if (moved == c) c->x[8] &= ~(uint64_t)CAM_IDLE;
    moved = NULL;
    return 0;
}

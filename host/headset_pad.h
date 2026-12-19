/* (longshot) The headset's controllers as the game side's: their buttons as a pad's (the player's Button mapping then binds
   them as any pad's), and a controller's aim as a pad's motion sensors. Plain functions over the renderer's reading
   (gpu/vk/vk_api.h MkwVkHeadsetPad); host/headset_pad.c calls them, host/tests/pads/headset_pad.c checks them as they are.

   The pad: a standard pad's places, the letters where they are printed on Touch. The right hand's lower button (A) is the pad's
   bottom face button, its upper (B) the right one; the left hand's lower (X) the left one, its upper (Y) the top one. The
   triggers are the pad's triggers (ZL, ZR by default), the grips its shoulders (L, R), the sticks and their clicks the
   pad's, the left Menu button Start (Plus). A gamepad-like controller (the Steam Frame) has a pad's own: its right X and Y
   the left and top face buttons, its D-pad the pad's, its bumpers the shoulders, View Back (Minus).

   The motion: SDL's pad frame is +X right, +Y out of the face buttons, +Z toward the player; OpenXR's aim pose is +X right,
   +Y up, -Z along the ray. A controller held pointing ahead is a pad held flat pointing ahead, so the axes are the same. The
   gyroscope is the turn between two poses over their time (rad/s) in the controller's own frame; the accelerometer the
   room's up in the controller's frame, in m/s^2, as a pad at rest reads gravity. */
#pragma once
#include <math.h>
#include <stdint.h>

#include "../gpu/vk/vk_api.h"   /* (MkwVkHeadsetPad, HOS_PAD_*) */

/* A trigger's or grip's pull as a press, with some give so a pull held at the edge does not flicker */
#define HS_PULL_PRESS 0.55f
#define HS_PULL_RELEASE 0.45f
static inline int hs_pulled(float pull, int was) { return pull >= (was ? HS_PULL_RELEASE : HS_PULL_PRESS); }

/* The controllers' buttons as a pad's (1 << HOS_PAD_*). *pulled: the triggers and grips pressed at the last read (bit 0 the
   left trigger, 1 the right, 2 the left grip, 3 the right), kept for the give. A hand with no controller presses nothing */
static inline uint64_t hs_pad_buttons(const MkwVkHeadsetPad *p, uint32_t *pulled) {
    static const int lower[2] = {HOS_PAD_WEST, HOS_PAD_SOUTH}, upper[2] = {HOS_PAD_NORTH, HOS_PAD_EAST};
    static const int click[2] = {HOS_PAD_LSTICK, HOS_PAD_RSTICK}, trigger[2] = {HOS_PAD_LTRIGGER, HOS_PAD_RTRIGGER};
    static const int shoulder[2] = {HOS_PAD_LSHOULDER, HOS_PAD_RSHOULDER};
    static const struct { uint32_t bit; int pad; } own[] = {
        {MKWVK_HAND_WEST, HOS_PAD_WEST}, {MKWVK_HAND_NORTH, HOS_PAD_NORTH}, {MKWVK_HAND_UP, HOS_PAD_UP},
        {MKWVK_HAND_RIGHT, HOS_PAD_RIGHT}, {MKWVK_HAND_DOWN, HOS_PAD_DOWN}, {MKWVK_HAND_LEFT, HOS_PAD_LEFT},
        {MKWVK_HAND_VIEW, HOS_PAD_BACK}};
    uint64_t b = 0;
    uint32_t now = 0;
    for (int h = 0; h < 2; h++) {
        const MkwVkHeadsetHand *x = &p->hand[h];
        if (!x->active) continue;
        if (x->buttons & MKWVK_HAND_LOWER) b |= 1ULL << lower[h];
        if (x->buttons & MKWVK_HAND_UPPER) b |= 1ULL << upper[h];
        if (x->buttons & MKWVK_HAND_STICK) b |= 1ULL << click[h];
        if (x->buttons & MKWVK_HAND_MENU) b |= 1ULL << HOS_PAD_START;
        if (x->buttons & MKWVK_HAND_SHOULDER) b |= 1ULL << shoulder[h];
        for (unsigned i = 0; i < sizeof own / sizeof own[0]; i++)
            if (x->buttons & own[i].bit) b |= 1ULL << own[i].pad;
        if (hs_pulled(x->trigger, (*pulled >> h) & 1)) b |= 1ULL << trigger[h], now |= 1u << h;
        if (hs_pulled(x->squeeze, (*pulled >> (2 + h)) & 1)) b |= 1ULL << shoulder[h], now |= 4u << h;
    }
    *pulled = now;
    return b;
}

/* Whether a controller in either hand is laid out as a gamepad (the Steam Frame's: MKWVK_ACTIVE_GAMEPAD), its face
   buttons named as an Xbox pad's: Auto layout then takes them as one (host/prompts.c hos_pad_device) */
static inline int hs_gamepad_layout(const MkwVkHeadsetPad *p) {
    return ((p->hand[0].active | p->hand[1].active) & MKWVK_ACTIVE_GAMEPAD) != 0;
}

/* The right controller's trigger pull as a pad's R2 pull (pad_sdl.c hos_sdl_pads: 0 to 1000), for the Hookshot's Squeeze
   to fire and Let go to cancel: the trigger that is the pad's right trigger (ZR by default). -1 with no right controller */
static inline int hs_r2_pull(const MkwVkHeadsetPad *p) {
    if (!p->hand[1].active) return -1;
    const float t = p->hand[1].trigger;
    return !(t > 0) ? 0 : t >= 1 ? 1000 : (int)lrintf(t * 1000.0f);
}

/* Where the game's input comes from at a read, as nn_hid.c read_input records it (input_source; the Hookshot's assist in
   npad_states): none (none of the player's devices: behind other windows with the pads not counting there, a replayed
   frame), in front (the player's pads and keys, and
   a script's or the bridge's presses added to them), behind (the pads alone, as they count there), the control bridge's
   exclusive input alone, HOS_INPUT_EXCLUSIVE's script alone. Each its own value, so a hand-over between any two is a
   change of source */
enum { HS_SOURCE_NONE, HS_SOURCE_FRONT, HS_SOURCE_BEHIND, HS_SOURCE_BRIDGE, HS_SOURCE_SCRIPT };
/* What could hold the game's ZR at a read: zr, the game's ZR in the word; source, where the input came from (HS_SOURCE_*);
   hands, the VR controllers' hands there (bit 0 left, 1 right); pads, the other pads open by their reader: SDL's in bits 0
   to 15, XInput's from bit 16 (nn_hid.c pads_read), kept apart so one reader's pad going is seen when the other's count
   takes its place */
typedef struct {
    int zr, source;
    unsigned hands;
    int pads;
} HsZrSeen;
/* Whether ZR's fall at this read is no let-go: it was held at the read before and isn't now, while what could hold it
   changed since (the input's source, as the keys stop counting when the window goes behind and the pads when they don't
   count there, or an exclusive source begins or ends; a VR hand gone; fewer pads, one unplugged or the builder's stalled).
   The assist then forgets what was under way rather than cancel. A fall with the same source and every hand and pad still
   there is the player's own release. *was: the read before */
static inline int hs_zr_fell_with_source(HsZrSeen *was, int zr, int source, unsigned hands, int pads) {
    const int fell = was->zr && !zr;
    const int lost = was->source != source || (was->hands & ~hands) != 0 || (pads & 0xffff) < (was->pads & 0xffff) ||
                     pads >> 16 < was->pads >> 16;
    was->zr = zr, was->source = source, was->hands = hands, was->pads = pads;
    return fell && lost;
}

/* A stick's axis (-1 to 1) as a pad's (SDL's range, y up as the game has it); not a number: 0 */
static inline int16_t hs_axis(float v) {
    if (!(v == v)) return 0;
    if (v > 1) v = 1;
    if (v < -1) v = -1;
    return (int16_t)lrintf(v * 32767.0f);
}

/* What counts as the controllers being used (the pad used last gives the motion, host/pad_sdl.c): their buttons, and each
   trigger, grip and stick by whether it is pressed or pushed, not by how far; and a controller coming or going, as a pad just
   connected counts (pad_sdl.c), so the aim moves to them when the headset's session has them again */
static inline uint64_t hs_used_signature(const MkwVkHeadsetPad *p) {
    uint64_t sig = 0;
    for (int h = 0; h < 2; h++) {
        const MkwVkHeadsetHand *x = &p->hand[h];
        if (!x->active) continue;
        uint32_t s = x->buttons & 0xfffu;
        s |= (uint32_t)(x->trigger > 0.5f) << 12 | (uint32_t)(x->squeeze > 0.5f) << 13;
        s |= (uint32_t)(x->stick[0] > 0.5f) << 14 | (uint32_t)(x->stick[0] < -0.5f) << 15;
        s |= (uint32_t)(x->stick[1] > 0.5f) << 16 | (uint32_t)(x->stick[1] < -0.5f) << 17;
        sig |= (uint64_t)(s | 1u << 18) << (32 * h);
    }
    return sig;
}

#define HS_G 9.80665f

/* v turned by the inverse of unit quaternion q (x y z w): a room vector in q's frame */
static inline void hs_unrotate(const float q[4], const float v[3], float out[3]) {
    const float x = -q[0], y = -q[1], z = -q[2], w = q[3];
    const float t[3] = {2 * (y * v[2] - z * v[1]), 2 * (z * v[0] - x * v[2]), 2 * (x * v[1] - y * v[0])};
    out[0] = v[0] + w * t[0] + (y * t[2] - z * t[1]);
    out[1] = v[1] + w * t[1] + (z * t[0] - x * t[2]);
    out[2] = v[2] + w * t[2] + (x * t[1] - y * t[0]);
}

/* One reading from the aim's turn now (unit, x y z w) and the one dt seconds before: accel (m/s^2) and gyro (rad/s) in the
   pad's frame. dt <= 0 (the first pose) reads no turn */
static inline void hs_motion_reading(const float q_prev[4], const float q_now[4], float dt, float accel[3], float gyro[3]) {
    static const float up[3] = {0, HS_G, 0};
    hs_unrotate(q_now, up, accel);
    gyro[0] = gyro[1] = gyro[2] = 0;
    if (!(dt > 0)) return;
    /* d = conj(q_prev) * q_now: the turn in the controller's own frame */
    const float ax = -q_prev[0], ay = -q_prev[1], az = -q_prev[2], aw = q_prev[3];
    const float bx = q_now[0], by = q_now[1], bz = q_now[2], bw = q_now[3];
    float dx = aw * bx + ax * bw + ay * bz - az * by;
    float dy = aw * by - ax * bz + ay * bw + az * bx;
    float dz = aw * bz + ax * by - ay * bx + az * bw;
    float dw = aw * bw - ax * bx - ay * by - az * bz;
    if (dw < 0) dx = -dx, dy = -dy, dz = -dz, dw = -dw;   /* (the shorter way round) */
    const float s = sqrtf(dx * dx + dy * dy + dz * dz);
    if (s < 1e-9f) return;
    const float k = 2 * atan2f(s, dw) / (s * dt);
    gyro[0] = dx * k, gyro[1] = dy * k, gyro[2] = dz * k;
}

/* The turn rate smoothed: a controller's tracking jitters by fractions of a degree a frame, which as a rate is a shaking aim.
   A low-pass whose cutoff follows the turn's own speed (as a One Euro filter's): held still, HS_SMOOTH_MIN_HZ; a quick
   turn, more, so a flick is not late. have 0: the next reading starts it again */
#define HS_SMOOTH_MIN_HZ 2.0f
#define HS_SMOOTH_BETA 8.0f   /* (Hz more per rad/s of turn) */
typedef struct {
    float y[3];
    int have;
} HsSmooth;
static inline void hs_smooth(HsSmooth *f, float gyro[3], float dt) {
    if (!f->have || !(dt > 0)) {
        f->y[0] = gyro[0], f->y[1] = gyro[1], f->y[2] = gyro[2], f->have = 1;
        return;
    }
    const float speed = sqrtf(f->y[0] * f->y[0] + f->y[1] * f->y[1] + f->y[2] * f->y[2]);
    const float hz = HS_SMOOTH_MIN_HZ + HS_SMOOTH_BETA * speed;
    const float tau = 1.0f / (2.0f * 3.14159265f * hz), a = dt / (dt + tau);
    for (int i = 0; i < 3; i++) f->y[i] += a * (gyro[i] - f->y[i]), gyro[i] = f->y[i];
}

/* The game's vibration for one side (0 to 1, host/nn_hid.c vibration_send's motors) as a VR controller's amplitude: the
   Controls page's Vibration strength (percent) and Off, a test or a mod's rumble over it (mod: 0 to 1, below 0 none) */
static inline float hs_rumble_amp(float game, int testing, float mod, int strength, int off) {
    if (off) return 0;
    float a = testing ? 0.75f : mod >= 0 ? mod : game;
    a *= (float)strength / 100.0f;
    return a < 0 ? 0 : a > 1 ? 1 : a;
}

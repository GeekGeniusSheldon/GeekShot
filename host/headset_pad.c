/* (longshot) The headset's controllers as one more controller (docs/dev/reference/headset.md#the-controllers): the renderer
   reads them on the headset's thread (gpu/vk/vk_headset_controls.cpp) and hands them over by host/rx_backend.c's
   hos_headset_read. Here they become a pad's buttons and sticks beside SDL's and XInput's (host/nn_hid.c pads_read, before
   the player's Button mapping, so its page binds them as any pad's), a pad's motion sensors (host/pad_sdl.c motion_poll:
   the Aim hand row) and the place the game's vibration goes (host/nn_hid.c vibration_send, host/pad_sdl.c's poll).

   With the Headset row off at the start every call returns at one test. */
#include <string.h>

#include "game_host.h"
#include "game_settings.h"
#include "headset_pad.h"
#include "stick_filter.h"   /* (hos_filter_stick, stick_max) */

int hos_headset_read(MkwVkHeadsetPad *out);           /* host/rx_backend.c */
void hos_headset_vibrate(float left, float right);   /* host/rx_backend.c */
void hos_stick_range(int percent, int32_t v[4]);      /* host/nn_hid.c */

static int headset_on(void) { return HOS_SETTING_START(headset, 0) != 0; }

static int r2_seen = -1;   /* (the right trigger's pull at the controllers' last read as a pad, -1 none: the Hookshot's) */
static unsigned hands_seen;   /* (their hands there at that read, bit 0 left, 1 right: what could hold ZR) */

/* (nn_hid.c pads_read, its reader's thread) the controllers' buttons into raw (1 << HOS_PAD_*) and their sticks into stick
   where pushed further, as the pads' are: the Controls page's Stick dead zone and Stick range, and Invert camera on the right
   stick. 1 while there are controllers (they count as one controller) */
int hos_headset_pads(uint64_t *raw, int32_t stick[4]) {
    static uint32_t pulled;   /* (unguarded, as pads_read's own statics are: one reader at a time in practice) */
    static int said = -1;
    MkwVkHeadsetPad p;
    const int live = headset_on() && hos_headset_read(&p) && (p.hand[0].active || p.hand[1].active);
    if (live != said) {
        if (live || said > 0) hos_log("hid: VR controllers %s", live ? "in use, as a pad" : "gone");
        said = live;
    }
    if (!live) {
        pulled = 0, r2_seen = -1, hands_seen = 0;
        return 0;
    }
    *raw |= hs_pad_buttons(&p, &pulled);
    r2_seen = hs_r2_pull(&p), hands_seen = (p.hand[0].active ? 1u : 0) | (p.hand[1].active ? 2u : 0);
    const int z = HOS_SETTING(stick_dead_zone_percent, 20);
    int32_t v[4] = {0};
    for (int h = 0; h < 2; h++)
        if (p.hand[h].active) hos_filter_stick(hs_axis(p.hand[h].stick[0]), hs_axis(p.hand[h].stick[1]), z, v + 2 * h);
    hos_stick_range(HOS_SETTING(stick_range, 100), v);
    if (HOS_SETTING(invert_camera_x, 0)) v[2] = -v[2];
    if (HOS_SETTING(invert_camera_y, 0)) v[3] = -v[3];
    stick_max(stick, v);
    return 1;
}

/* (nn_hid.c npad_states) the Hookshot's assist at this read: its pull, the deeper of the pads' R2 (pad: pad_sdl.c
   hos_sdl_pads, with their buttons in one reading) and the right VR controller's, taken with the controllers' buttons
   (hos_headset_pads: pads_read's reading, its 2 ms cache keeping both), where the player's devices reach the game (source:
   HS_SOURCE_FRONT or _BEHIND, read_input having read them); otherwise none (0). pads: the other pads open at that reading.
   *fell 1 when the game's ZR (zr_held: the word's, every source's) fell as what could hold it changed
   (hs_zr_fell_with_source): the assist forgets what was under way, no let-go. No poll's age decides here: each source's
   input is as its own reader gives it. Its reader's thread only (npad_states, under its lock) */
int hos_headset_hookshot(int pad, int pads, int source, int zr_held, int *fell) {
    static HsZrSeen was;
    const int counted = source == HS_SOURCE_FRONT || source == HS_SOURCE_BEHIND;
    *fell = hs_zr_fell_with_source(&was, zr_held, source, counted ? hands_seen : 0, counted ? pads : 0);
    if (!counted) return 0;
    return r2_seen > pad ? r2_seen : pad;
}

/* (nn_hid.c) whether the controllers are there now: while the headset shows the game the player is in it, so the pads
   count with the game's window behind another one. Kept a second after they were last seen: a headset frame late past
   the renderer's 200 ms (their input stale) is no reason to let every pad's held input go */
int hos_headset_live(void) {
    static int64_t seen_ns;   /* (when they were last there; any thread: atomic) */
    MkwVkHeadsetPad p;
    if (!headset_on()) return 0;
    const int64_t now = hos_now_ns();
    if (hos_headset_read(&p) && (p.hand[0].active || p.hand[1].active)) {
        __atomic_store_n(&seen_ns, now, __ATOMIC_RELAXED);
        return 1;
    }
    const int64_t seen = __atomic_load_n(&seen_ns, __ATOMIC_RELAXED);
    return seen && now - seen < 1000000000LL;
}

/* (prompts.c hos_pad_device, prompts_face.c Auto's face; any thread) whether the controllers there now are laid out as
   a gamepad (hs_gamepad_layout) */
int hos_headset_gamepad(void) {
    MkwVkHeadsetPad p;
    return headset_on() && hos_headset_read(&p) && hs_gamepad_layout(&p);
}

/* (pad_sdl.c hos_sdl_motion_history, any thread) whether a reading of hand's aim from the pose at pose_ns (the headset's
   clock) is still the game's, by the headset's own word: that hand still the Aim hand, there, its aim tracked (no frame
   for 200 ms, the hand gone or its orientation only estimated: no), and the pose no older than 100 ms by the headset's
   newest (a poll stalled since: its readings out of date, however well the hand is tracked); whatever another source's
   poll is doing. After the headset itself was late 100 to 200 ms, a read before the poll's next reading gets none, once */
int hos_headset_aim_live(int hand, int64_t pose_ns) {
    const int aim = headset_on() ? HOS_SETTING(headset_aim_hand, 2) - 1 : -1;
    MkwVkHeadsetPad p;
    if (aim < 0 || aim > 1 || hand != aim || !hos_headset_read(&p) || !p.hand[aim].aimed) return 0;
    const int64_t age = p.time_ns - pose_ns;
    return age >= 0 && age <= 100000000;
}

/* (pad_sdl.c motion_poll, its thread only) The Aim hand's controller as a pad's motion sensors: -1 none now (the row Off, no
   headset, that hand not tracked); else its reading into accel and gyro (the pad frame: m/s^2, rad/s), *used_ns the last
   time the controllers' own input changed (0 never), *hand the hand and *dt the time since the pose before (s, the poses' own
   clock: 0 on the first or the same pose), the time the reading's turn covers, and *pose_ns the time of the pose it is from
   (the headset's clock: hos_headset_aim_live's): 1 a new pose, 0 the same as the last reading */
int hos_headset_motion(int64_t now, float accel[3], float gyro[3], float *dt_out, int64_t *used_ns, int *hand_out,
                       int64_t *pose_ns) {
    static uint32_t last_seq, last_recentres;
    static float last_q[4];
    static int64_t last_ns, used;   /* (last_ns: the last pose's time, the runtime's clock) */
    static uint64_t sig_was;
    static int have, last_hand = -1;
    static HsSmooth smooth;
    const int hand = headset_on() ? HOS_SETTING(headset_aim_hand, 2) - 1 : -1;
    MkwVkHeadsetPad p;
    *dt_out = 0;
    if (hand < 0 || hand > 1 || !hos_headset_read(&p) || !p.hand[hand].aimed) {
        have = 0;
        return -1;
    }
    const uint64_t sig = hs_used_signature(&p);
    if (sig != sig_was) sig_was = sig, used = now;
    *used_ns = used, *hand_out = hand, *pose_ns = p.time_ns;
    /* (another hand, a recentre (every pose turned at once), a gap past 0.1 s (the poll stopped and came back) or the
       runtime's clock stepping back: started again, so none is read as a flick and none is waited for) */
    if (hand != last_hand || p.recentres != last_recentres ||
        (have && (p.time_ns - last_ns > 100000000 || p.time_ns < last_ns)))
        have = 0;
    last_hand = hand, last_recentres = p.recentres;
    const float *q = p.hand[hand].aim;
    if (have && (p.seq == last_seq || p.time_ns <= last_ns)) {   /* (a pose comes once a headset frame: between two, no turn) */
        hs_motion_reading(q, q, 0, accel, gyro);
        return 0;
    }
    const float dt = have ? (float)((p.time_ns - last_ns) / 1e9) : 0;   /* (the poses' own times: the poll's clock is coarser) */
    if (!have) smooth.have = 0;
    hs_motion_reading(have ? last_q : q, q, dt, accel, gyro);
    hs_smooth(&smooth, gyro, dt);
    for (int i = 0; i < 4; i++) last_q[i] = q[i];
    last_seq = p.seq, last_ns = p.time_ns, have = 1;
    *dt_out = dt;
    return 1;
}

/* the game's vibration for each side, as nn_hid.c's motors have it (0 to 1, the float's bits) */
static volatile uint32_t side_amp[2];
void hos_headset_rumble_side(int side, float amp) {
    uint32_t bits;
    memcpy(&bits, &amp, sizeof bits);
    __atomic_store_n(&side_amp[side & 1], bits, __ATOMIC_RELAXED);
}
/* (pad_sdl.c's poll) the controllers' vibration: the game's on each side, as the Controls page plays it (hs_rumble_amp);
   asked again often enough that it never lapses while it plays */
void hos_headset_rumble_poll(int64_t now, int testing, float mod, int strength, int off) {
    static float sent[2];
    static int64_t sent_ns;
    if (!headset_on()) return;
    float a[2];
    for (int s = 0; s < 2; s++) {
        const uint32_t bits = __atomic_load_n(&side_amp[s], __ATOMIC_RELAXED);
        float game;
        memcpy(&game, &bits, sizeof game);
        a[s] = hs_rumble_amp(game, testing, mod, strength, off);
    }
    const int changed = fabsf(a[0] - sent[0]) > 0.01f || fabsf(a[1] - sent[1]) > 0.01f;
    if (!changed && (a[0] + a[1] <= 0 || now - sent_ns < 50000000)) return;
    hos_headset_vibrate(a[0], a[1]);
    sent[0] = a[0], sent[1] = a[1], sent_ns = now;
}

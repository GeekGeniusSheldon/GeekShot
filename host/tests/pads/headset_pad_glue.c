/* host/headset_pad.c over a stubbed renderer and settings: the Headset row off asks the renderer nothing; the controllers'
   sticks take the dead zone and Invert camera and lose to a pad pushed further; the right trigger's pull is the Hookshot's;
   the Aim hand's turn is read once a pose, over
   the poses' own times, and started again at a recentre or another hand; the vibration is asked again while it plays and
   stopped once. */
#include <math.h>
#include <string.h>
#include "c_check.h"
#include "cut/headset_pad.inc"
#include "cut/pad_trigger.inc"   /* (a pad's trigger as a press: the Hookshot's edge cases) */
#include "stick_filter.h"

static struct { int headset, headset_aim_hand, stick_dead_zone_percent, stick_range, invert_camera_x, invert_camera_y; } set = {
    1, 2, 20, 100, 0, 0};
#define HOS_SETTING(field, otherwise) (set.field)
#define HOS_SETTING_START(field, otherwise) (set.field)
static void hos_log(const char *fmt, ...) { (void)fmt; }
void hos_stick_range(int percent, int32_t v[4]) { (void)percent, (void)v; }
static MkwVkHeadsetPad pad;
static int have_pad, reads, vibrates;
static float vib[2];
int hos_headset_read(MkwVkHeadsetPad *out) {
    reads++;
    if (have_pad) *out = pad;
    return have_pad;
}
void hos_headset_vibrate(float left, float right) { vibrates++, vib[0] = left, vib[1] = right; }
static int64_t glue_now = 5000000000LL;   /* (hos_now_ns: the host's clock, for the controllers' liveness) */
int64_t hos_now_ns(void) { return glue_now; }

#include "cut/headset_pad_glue.inc"
/* (pads_read's call: the controllers read as a pad) */
static int read_pads(void) {
    uint64_t raw = 0;
    int32_t s[4] = {0};
    return hos_headset_pads(&raw, s);
}

static void about_y(float degrees, float q[4]) {
    const float h = degrees / 57.29578f / 2;
    q[0] = 0, q[1] = sinf(h), q[2] = 0, q[3] = cosf(h);
}
static void pose(uint32_t seq, int64_t t, float yaw) {
    pad.seq = seq, pad.time_ns = t;
    about_y(yaw, pad.hand[1].aim);
    about_y(0, pad.hand[0].aim);
}

int main(void) {
    memset(&pad, 0, sizeof pad);
    pad.hand[0].active = pad.hand[1].active = pad.hand[0].aimed = pad.hand[1].aimed = 1;
    have_pad = 1;
    /* ---- the row off: the renderer is not asked ---- */
    {
        set.headset = 0;
        uint64_t raw = 0;
        int32_t s[4] = {0};
        float a[3], g[3], dt;
        int64_t used, pose_ns;
        int hand;
        pad.hand[1].buttons = MKWVK_HAND_LOWER;
        CHECK(hos_headset_pads(&raw, s) == 0 && raw == 0);
        CHECK(!hos_headset_live());
        CHECK(!hos_headset_aim_live(1, 0));
        CHECK(hos_headset_motion(1, a, g, &dt, &used, &hand, &pose_ns) == -1);
        {
            int fell = -1;
            CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 0, &fell) == 0 && fell == 0);
        }
        hos_headset_rumble_side(1, 0.5f);
        hos_headset_rumble_poll(1, 0, -1, 100, 0);
        CHECK(reads == 0 && vibrates == 0);
        set.headset = 1, pad.hand[1].buttons = 0;
    }
    /* ---- the pad: buttons, the dead zone, Invert camera, the stronger stick ---- */
    {
        uint64_t raw = 0;
        int32_t s[4] = {0};
        pad.hand[1].buttons = MKWVK_HAND_LOWER, pad.hand[0].stick[0] = 0.1f, pad.hand[1].stick[0] = 0.8f;
        CHECK(hos_headset_pads(&raw, s) == 1 && raw == 1ULL << HOS_PAD_SOUTH);
        CHECK(s[0] == 0 && s[1] == 0);   /* (inside the 20% dead zone) */
        CHECK(s[2] == hs_axis(0.8f));
        set.invert_camera_x = 1;
        int32_t t[4] = {0, 0, 0, 0};
        raw = 0;
        hos_headset_pads(&raw, t);
        CHECK(t[2] == -hs_axis(0.8f));
        set.invert_camera_x = 0;
        int32_t u[4] = {0, 0, 32000, 0};   /* (a pad pushed further keeps its stick) */
        hos_headset_pads(&raw, u);
        CHECK(u[2] == 32000);
        CHECK(hos_headset_live());
        pad.hand[0].active = pad.hand[1].active = 0;
        CHECK(hos_headset_pads(&raw, u) == 0);   /* (gone as a pad at once: their input is stale) */
        CHECK(hos_headset_live());               /* (but still there for the pads' background a second, a late frame) */
        glue_now += 999999999LL;
        CHECK(hos_headset_live());
        glue_now += 1;
        CHECK(!hos_headset_live());              /* (gone a second: gone) */
        pad.hand[0].active = 1;                  /* (seen again, then the Headset row off: none, latched or not) */
        CHECK(hos_headset_live());
        set.headset = 0;
        CHECK(!hos_headset_live());
        set.headset = 1;
        pad.hand[0].active = 0;
        glue_now += 2000000000LL;
        pad.hand[0].active = pad.hand[1].active = 1, pad.hand[1].buttons = 0;
        pad.hand[0].stick[0] = pad.hand[1].stick[0] = 0;
    }
    /* ---- the Hookshot's assist: the pull, the right trigger's from the controllers' read as a pad (the same reading as
       their buttons) and a pad's, the deeper, where the pads reach the game; ZR falling with a source gone is no let-go ---- */
    {
        int fell = -1;
        pad.hand[0].trigger = 0.9f, pad.hand[1].trigger = 0.6f;
        CHECK(read_pads() == 1);
        CHECK(hos_headset_hookshot(800, 1, HS_SOURCE_FRONT, 0, &fell) == 800 && fell == 0);   /* (the deeper: the pad's) */
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 0, &fell) == 600 && fell == 0);
        pad.hand[1].trigger = 0.9f;   /* (not read as a pad again: the pull is still that reading's) */
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 0, &fell) == 600 && fell == 0);
        CHECK(read_pads() == 1 && hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 0, &fell) == 900 && fell == 0);
        /* the pads not read for the game (behind with them not counting, an exclusive source's word): none of their pull */
        CHECK(hos_headset_hookshot(500, 1, HS_SOURCE_NONE, 0, &fell) == 0 && fell == 0);
        CHECK(hos_headset_hookshot(500, 1, HS_SOURCE_BRIDGE, 0, &fell) == 0 && fell == 0);
        CHECK(hos_headset_hookshot(500, 1, HS_SOURCE_SCRIPT, 0, &fell) == 0 && fell == 0);
        CHECK(hos_headset_hookshot(500, 1, HS_SOURCE_BEHIND, 0, &fell) == 900 && fell == 0);   /* (behind, as they count) */
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_NONE, 0, &fell) == 0 && fell == 0);   /* (not counting: none) */
        pad.hand[1].trigger = 0.6f;
        read_pads();
        /* disconnected while the ZR they held is held, a pad's R2 at rest: ZR falls with them, no let-go, once */
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 1, &fell) == 600 && fell == 0);
        pad.hand[0].active = pad.hand[1].active = 0;
        CHECK(read_pads() == 0 && hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 0, &fell) == 0 && fell == 1);
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 0, &fell) == 0 && fell == 0);
        /* the right hand alone gone (the left still there): its pull none, and ZR falling with it no let-go */
        pad.hand[0].active = pad.hand[1].active = 1;
        read_pads();
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 1, &fell) == 600 && fell == 0);
        pad.hand[1].active = 0;
        CHECK(read_pads() == 1 && hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 0, &fell) == 0 && fell == 1);
        pad.hand[1].active = 1;
        read_pads();
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 0, &fell) == 600 && fell == 0);
        /* the player letting go of ZR, every source still there: a let-go */
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 1, &fell) == 600 && fell == 0);
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 0, &fell) == 600 && fell == 0);
        /* (review F13) idle controllers going beside a pad that fired the Hookshot with R2 and holds it: ZR still held, the
           pad's Hookshot left as it is (no fresh ZR press) */
        pad.hand[1].trigger = 0;
        read_pads();
        CHECK(hos_headset_hookshot(1000, 1, HS_SOURCE_FRONT, 1, &fell) == 1000 && fell == 0);
        pad.hand[0].active = pad.hand[1].active = 0;
        CHECK(read_pads() == 0 && hos_headset_hookshot(1000, 1, HS_SOURCE_FRONT, 1, &fell) == 1000 && fell == 0);
        /* (review F13 again) a pad's trigger at its press point's edge (pad_trigger.h) beside the controller holding ZR:
           at 8000 the pad holds no ZR, so the word's ZR falls with the controller (no let-go); at 8001 the pad holds it and
           nothing falls. Both are 244 of the pull: the pull decides nothing here */
        for (int axis = 8000; axis <= 8001; axis++) {
            const int pull = axis * 1000 / 32767, pad_zr = HOS_PAD_TRIGGER_PRESSED(axis);
            CHECK(pull == 244 && pad_zr == (axis == 8001));
            pad.hand[0].active = pad.hand[1].active = 1, pad.hand[1].trigger = 0.7f;
            read_pads();
            CHECK(hos_headset_hookshot(pull, 1, HS_SOURCE_FRONT, 1, &fell) == 700 && fell == 0);
            pad.hand[0].active = pad.hand[1].active = 0;
            read_pads();
            CHECK(hos_headset_hookshot(pull, 1, HS_SOURCE_FRONT, pad_zr, &fell) == pull && fell == (axis == 8000));
        }
        /* the pads no longer read for the game while ZR is held (idle controllers going take the pads' background with
           them): ZR's fall is no let-go */
        pad.hand[0].active = pad.hand[1].active = 1, pad.hand[1].trigger = 0;
        read_pads();
        CHECK(hos_headset_hookshot(1000, 1, HS_SOURCE_FRONT, 1, &fell) == 1000 && fell == 0);
        pad.hand[0].active = pad.hand[1].active = 0;
        CHECK(hos_headset_hookshot(1000, 1, HS_SOURCE_NONE, 0, &fell) == 0 && fell == 1);
        /* behind with the pads not read, a ZR the word has from elsewhere (a script) let go as a controller goes: the
           controllers aren't the game's then, so their going is nothing, and it is a let-go */
        pad.hand[0].active = pad.hand[1].active = 1;
        read_pads();
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_NONE, 1, &fell) == 0 && fell == 0);
        pad.hand[0].active = pad.hand[1].active = 0;
        read_pads();
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_NONE, 0, &fell) == 0 && fell == 0);
        pad.hand[0].active = pad.hand[1].active = 1;
        pad.hand[0].trigger = pad.hand[1].trigger = 0;
        read_pads();
    }
    /* ---- (review F13 again) no poll's age decides: each source's input is as its own reader gives it. A stalled SDL poll
       with no pad open is nothing; a builder's pad stalled drops its buttons and pull, which is a pad gone ---- */
    {
        int fell = -1;
        pad.hand[0].active = pad.hand[1].active = 1, pad.hand[1].trigger = 0.7f;
        read_pads();
        CHECK(hos_headset_hookshot(0, 0, HS_SOURCE_FRONT, 0, &fell) == 700 && fell == 0);
        /* (a) no pad open (the SDL poll stalled or not: pad_sdl.c gives a pull of 0, as the buttons): the VR controller's ZR
           and pull play on, and its release is a let-go */
        CHECK(hos_headset_hookshot(0, 0, HS_SOURCE_FRONT, 1, &fell) == 700 && fell == 0);
        CHECK(hos_headset_hookshot(0, 0, HS_SOURCE_FRONT, 1, &fell) == 700 && fell == 0);
        CHECK(hos_headset_hookshot(0, 0, HS_SOURCE_FRONT, 0, &fell) == 700 && fell == 0);
        /* (b) a pad open whose poll goes stale while the VR controller holds ZR: the builder's pad gone from the reading
           (fewer pads, its pull 0), the VR controller's pull plays on, ZR still held: nothing falls; its release later is a
           let-go */
        CHECK(hos_headset_hookshot(300, 1, HS_SOURCE_FRONT, 1, &fell) == 700 && fell == 0);
        CHECK(hos_headset_hookshot(0, 0, HS_SOURCE_FRONT, 1, &fell) == 700 && fell == 0);
        CHECK(hos_headset_hookshot(0, 0, HS_SOURCE_FRONT, 0, &fell) == 700 && fell == 0);
        /* (b') the pad holding ZR, the VR controller idle beside it, and the pad's poll stalls (or the pad is unplugged):
           ZR falls with the pad gone from the reading, so no let-go */
        pad.hand[1].trigger = 0;
        read_pads();
        CHECK(hos_headset_hookshot(1000, 1, HS_SOURCE_FRONT, 1, &fell) == 1000 && fell == 0);
        CHECK(hos_headset_hookshot(0, 0, HS_SOURCE_FRONT, 0, &fell) == 0 && fell == 1);
        /* (c) a pad holding ZR with no VR controller, its poll stalled: the same, no let-go; back again, its ZR a fresh press */
        pad.hand[0].active = pad.hand[1].active = 0;
        read_pads();
        CHECK(hos_headset_hookshot(1000, 1, HS_SOURCE_FRONT, 1, &fell) == 1000 && fell == 0);
        CHECK(hos_headset_hookshot(0, 0, HS_SOURCE_FRONT, 0, &fell) == 0 && fell == 1);
        CHECK(hos_headset_hookshot(1000, 1, HS_SOURCE_FRONT, 1, &fell) == 1000 && fell == 0);
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 0, &fell) == 0 && fell == 0);   /* (let go itself: a let-go) */
        /* (c') a second pad unplugged while the first lets go: fewer pads, no let-go (the one gone could have held it) */
        CHECK(hos_headset_hookshot(1000, 2, HS_SOURCE_FRONT, 1, &fell) == 1000 && fell == 0);
        CHECK(hos_headset_hookshot(0, 1, HS_SOURCE_FRONT, 0, &fell) == 0 && fell == 1);
        /* (the pads not read for the game: their count is nothing to go by) */
        CHECK(hos_headset_hookshot(0, 3, HS_SOURCE_NONE, 1, &fell) == 0 && fell == 0);
        CHECK(hos_headset_hookshot(0, 0, HS_SOURCE_NONE, 0, &fell) == 0 && fell == 0);
        pad.hand[0].active = pad.hand[1].active = 1, pad.hand[1].trigger = 0;
        read_pads();
    }
    /* ---- (review F16) whether a kept reading of a hand's aim from one pose is still the game's, by the headset's own word:
       that hand still the Aim hand, there with its aim tracked, the pose no older than 100 ms by the headset's newest
       (pad_sdl.c hos_sdl_motion_history) ---- */
    {
        const int64_t ms = 1000000, t = 7000 * ms;
        set.headset_aim_hand = 2, pad.hand[0].aimed = pad.hand[1].aimed = 1, pad.time_ns = t;
        CHECK(hos_headset_aim_live(1, t));
        CHECK(hos_headset_aim_live(1, t - 100 * ms));    /* (100 ms old: still) */
        CHECK(!hos_headset_aim_live(1, t - 101 * ms));   /* (older: the poll stalled since, its readings out of date) */
        CHECK(!hos_headset_aim_live(1, t + 1 * ms));     /* (from a pose after the newest: the clock stepped back) */
        CHECK(!hos_headset_aim_live(0, t));              /* (the left hand's readings, the right the Aim hand now) */
        pad.hand[1].aimed = 0;   /* (tracking lost: the orientation only estimated) */
        CHECK(!hos_headset_aim_live(1, t));
        pad.hand[1].aimed = 1, have_pad = 0;   /* (no headset frame for 200 ms) */
        CHECK(!hos_headset_aim_live(1, t));
        have_pad = 1, set.headset_aim_hand = 1, pad.hand[0].aimed = 0;   /* (the left hand's, untracked) */
        CHECK(!hos_headset_aim_live(0, t));
        pad.hand[0].aimed = 1;
        CHECK(hos_headset_aim_live(0, t));
        set.headset_aim_hand = 0;   /* (Aim hand Off) */
        CHECK(!hos_headset_aim_live(0, t) && !hos_headset_aim_live(1, t));
        set.headset_aim_hand = 2, set.headset = 0;   /* (the Headset row off) */
        CHECK(!hos_headset_aim_live(1, t));
        set.headset = 1;
    }
    /* ---- the motion: once a pose, over the poses' times ---- */
    {
        float a[3], g[3], dt = -1;
        int64_t used, pose_ns = 0;
        int hand = -1;
        const int64_t T = 1000000000LL, ms = 1000000;   /* (the polls 4 ms apart on the same clock as the poses) */
        pose(1, T, 0);
        CHECK(hos_headset_motion(T + 4 * ms, a, g, &dt, &used, &hand, &pose_ns) == 1 && hand == 1 && g[1] == 0 && dt == 0);   /* (the first: no turn) */
        CHECK(pose_ns == T);   /* (the pose's own time, for the motion history's expiry) */
        CHECK(hos_headset_motion(T + 8 * ms, a, g, &dt, &used, &hand, &pose_ns) == 0 && g[1] == 0 && dt == 0);   /* (the same pose: none) */
        pose(2, T + 11111111, 1);   /* (one 90 Hz frame later, 1 degree: 90 degrees a second) */
        CHECK(hos_headset_motion(T + 16 * ms, a, g, &dt, &used, &hand, &pose_ns) == 1);   /* (the poll's own clock says 16 ms: not used) */
        CHECK(fabsf(dt - 0.011111111f) < 1e-6f);   /* (the time the aim integrates the turn over: the poses', too) */
        /* (90 degrees a second, smoothed from the reading before, 0: a = dt / (dt + 1 / (2 pi 2 Hz)) of it) */
        const float k = dt / (dt + 1 / (2 * 3.14159265f * 2));
        CHECK(fabsf(g[1] - k * 90 / 57.29578f) < 0.002f);
        pad.recentres++;   /* (a recentre: every pose jumps at once) */
        pose(3, T + 22222222, 40);
        CHECK(hos_headset_motion(T + 24 * ms, a, g, &dt, &used, &hand, &pose_ns) == 1 && g[1] == 0 && dt == 0);
        set.headset_aim_hand = 1;   /* (Left) */
        pose(4, T + 33333333, 41);
        CHECK(hos_headset_motion(T + 36 * ms, a, g, &dt, &used, &hand, &pose_ns) == 1 && hand == 0 && g[1] == 0);
        set.headset_aim_hand = 0;   /* (Off) */
        CHECK(hos_headset_motion(T + 48 * ms, a, g, &dt, &used, &hand, &pose_ns) == -1);
        set.headset_aim_hand = 2;
        pad.hand[1].aimed = 0;   /* (the hand not tracked) */
        CHECK(hos_headset_motion(T + 60 * ms, a, g, &dt, &used, &hand, &pose_ns) == -1);
        pad.hand[1].aimed = 1;
        /* (the runtime's clock steps back: started again, not waited on until it passes the old time) */
        pose(5, T + 77777777, 2);
        CHECK(hos_headset_motion(T + 80 * ms, a, g, &dt, &used, &hand, &pose_ns) == 1);
        pose(6, T + 70000000, 3);
        CHECK(hos_headset_motion(T + 84 * ms, a, g, &dt, &used, &hand, &pose_ns) == 1 && g[1] == 0 && dt == 0);
        pose(7, T + 81111111, 4);
        CHECK(hos_headset_motion(T + 92 * ms, a, g, &dt, &used, &hand, &pose_ns) == 1 && g[1] > 0 && dt > 0);
        /* (a gap past 0.1 s: started again, no turn read over it) */
        pose(8, T + 300000000, 30);
        CHECK(hos_headset_motion(T + 300 * ms, a, g, &dt, &used, &hand, &pose_ns) == 1 && g[1] == 0 && dt == 0);
    }
    /* ---- the vibration: sent when it changes, again every 50 ms while it plays, its stop once ---- */
    {
        vibrates = 0;
        hos_headset_rumble_side(1, 0);   /* (the right side's from the row-off part above) */
        hos_headset_rumble_side(0, 0.4f);
        hos_headset_rumble_poll(1000000000LL, 0, -1, 100, 0);
        CHECK(vibrates == 1 && fabsf(vib[0] - 0.4f) < 1e-6f && vib[1] == 0);
        hos_headset_rumble_poll(1020000000LL, 0, -1, 100, 0);
        CHECK(vibrates == 1);
        hos_headset_rumble_poll(1060000000LL, 0, -1, 100, 0);
        CHECK(vibrates == 2);
        hos_headset_rumble_poll(1070000000LL, 0, -1, 50, 0);   /* (Vibration strength 50%) */
        CHECK(vibrates == 3 && fabsf(vib[0] - 0.2f) < 1e-6f);
        hos_headset_rumble_side(0, 0);
        hos_headset_rumble_poll(1080000000LL, 0, -1, 100, 0);
        CHECK(vibrates == 4 && vib[0] == 0);
        hos_headset_rumble_poll(1200000000LL, 0, -1, 100, 0);
        CHECK(vibrates == 4);
    }
    /* ---- a gamepad's layout (Auto layout's, host/prompts.c hos_pad_device): only a controller laid out as one, only with
       the row on and the controllers there ---- */
    {
        const MkwVkHeadsetPad keep = pad;
        const int had = have_pad, was = set.headset;
        set.headset = 1, have_pad = 1;
        pad.hand[0].active = pad.hand[1].active = MKWVK_ACTIVE_CONTROLLER;
        CHECK(!hos_headset_gamepad());
        pad.hand[1].active = MKWVK_ACTIVE_CONTROLLER | MKWVK_ACTIVE_GAMEPAD;
        CHECK(hos_headset_gamepad());
        set.headset = 0;
        CHECK(!hos_headset_gamepad());
        set.headset = 1, have_pad = 0;
        CHECK(!hos_headset_gamepad());
        pad = keep, have_pad = had, set.headset = was;
    }
    return LS_DONE();
}

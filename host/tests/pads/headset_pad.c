/* host/headset_pad.h: the headset's controllers as a pad (each button in a standard pad's place, a pull with its give, a hand
   with no controller pressing nothing), a controller's aim as a pad's motion sensors (gravity at rest, a turn as its rate in
   the controller's own frame, the shorter way round, the smoothing), and the game's vibration as theirs. */
#include <math.h>
#include <string.h>
#include "c_check.h"
#include "cut/headset_pad.inc"

static int near(float a, float b, float e) { return fabsf(a - b) < e; }
static MkwVkHeadsetPad both(void) {
    MkwVkHeadsetPad p;
    memset(&p, 0, sizeof p);
    p.hand[0].active = p.hand[1].active = 1;
    p.hand[0].aim[3] = p.hand[1].aim[3] = 1;
    return p;
}
static uint64_t bit(int pad) { return 1ULL << pad; }
/* a turn of degrees about the unit axis (x y z) */
static void about(float x, float y, float z, float degrees, float q[4]) {
    const float h = degrees / 57.29578f / 2;
    q[0] = x * sinf(h), q[1] = y * sinf(h), q[2] = z * sinf(h), q[3] = cosf(h);
}

int main(void) {
    /* ---- the buttons: a standard pad's places ---- */
    {
        uint32_t pulled = 0;
        MkwVkHeadsetPad p = both();
        CHECK(hs_pad_buttons(&p, &pulled) == 0 && pulled == 0);
        const struct { int hand; uint32_t button; int pad; } each[] = {
            {1, MKWVK_HAND_LOWER, HOS_PAD_SOUTH},  {1, MKWVK_HAND_UPPER, HOS_PAD_EAST},   {0, MKWVK_HAND_LOWER, HOS_PAD_WEST},
            {0, MKWVK_HAND_UPPER, HOS_PAD_NORTH},  {0, MKWVK_HAND_STICK, HOS_PAD_LSTICK}, {1, MKWVK_HAND_STICK, HOS_PAD_RSTICK},
            {0, MKWVK_HAND_MENU, HOS_PAD_START},   {1, MKWVK_HAND_MENU, HOS_PAD_START},
            /* (a gamepad-like controller's, the Steam Frame's: its own places on either hand) */
            {0, MKWVK_HAND_SHOULDER, HOS_PAD_LSHOULDER}, {1, MKWVK_HAND_SHOULDER, HOS_PAD_RSHOULDER},
            {1, MKWVK_HAND_WEST, HOS_PAD_WEST},    {1, MKWVK_HAND_NORTH, HOS_PAD_NORTH},  {0, MKWVK_HAND_UP, HOS_PAD_UP},
            {0, MKWVK_HAND_RIGHT, HOS_PAD_RIGHT},  {0, MKWVK_HAND_DOWN, HOS_PAD_DOWN},    {0, MKWVK_HAND_LEFT, HOS_PAD_LEFT},
            {0, MKWVK_HAND_VIEW, HOS_PAD_BACK},
        };
        for (size_t i = 0; i < sizeof each / sizeof *each; i++) {
            p = both();
            p.hand[each[i].hand].buttons = each[i].button;
            CHECK(hs_pad_buttons(&p, &pulled) == bit(each[i].pad));
        }
        /* the triggers ZL and ZR's places, the grips L and R's */
        p = both();
        p.hand[0].trigger = 1;
        CHECK(hs_pad_buttons(&p, &pulled) == bit(HOS_PAD_LTRIGGER) && pulled == 1);
        p = both(), pulled = 0;
        p.hand[1].trigger = 0.9f, p.hand[0].squeeze = 0.8f, p.hand[1].squeeze = 0.7f;
        CHECK(hs_pad_buttons(&p, &pulled) == (bit(HOS_PAD_RTRIGGER) | bit(HOS_PAD_LSHOULDER) | bit(HOS_PAD_RSHOULDER)));
        CHECK(pulled == (2u | 4u | 8u));
        /* a pull's give: pressed from 0.55, let go below 0.45 */
        p = both(), pulled = 0;
        p.hand[1].trigger = 0.5f;
        CHECK(hs_pad_buttons(&p, &pulled) == 0);
        p.hand[1].trigger = 0.6f;
        CHECK(hs_pad_buttons(&p, &pulled) == bit(HOS_PAD_RTRIGGER));
        p.hand[1].trigger = 0.5f;
        CHECK(hs_pad_buttons(&p, &pulled) == bit(HOS_PAD_RTRIGGER));
        p.hand[1].trigger = 0.4f;
        CHECK(hs_pad_buttons(&p, &pulled) == 0 && pulled == 0);
        /* a hand with no controller presses nothing, whatever it held last */
        p = both(), pulled = 0;
        p.hand[0].active = 0, p.hand[0].buttons = MKWVK_HAND_LOWER | MKWVK_HAND_MENU, p.hand[0].trigger = 1;
        p.hand[1].buttons = MKWVK_HAND_UPPER;
        CHECK(hs_pad_buttons(&p, &pulled) == bit(HOS_PAD_EAST) && pulled == 0);
    }
    /* ---- a gamepad's layout: a hand's controller laid out as one (the Steam Frame's), not a Touch-style one ---- */
    {
        MkwVkHeadsetPad p = both();
        CHECK(!hs_gamepad_layout(&p));
        p.hand[1].active = MKWVK_ACTIVE_CONTROLLER | MKWVK_ACTIVE_GAMEPAD;
        CHECK(hs_gamepad_layout(&p));
        p = both(), p.hand[0].active = MKWVK_ACTIVE_GAMEPAD | MKWVK_ACTIVE_CONTROLLER, p.hand[1].active = 0;
        CHECK(hs_gamepad_layout(&p));
        uint32_t pulled = 0;   /* (the flag is no press: the buttons as without it) */
        p.hand[0].buttons = MKWVK_HAND_UP;
        CHECK(hs_pad_buttons(&p, &pulled) == bit(HOS_PAD_UP));
    }
    /* ---- the sticks ---- */
    CHECK(hs_axis(0) == 0 && hs_axis(1) == 32767 && hs_axis(-1) == -32767 && hs_axis(0.5f) == 16384);
    CHECK(hs_axis(7) == 32767 && hs_axis(-7) == -32767 && hs_axis(NAN) == 0);
    /* ---- what counts as used: pressed or pushed, not how far ---- */
    {
        MkwVkHeadsetPad p = both();
        const uint64_t rest = hs_used_signature(&p);
        p.hand[0].stick[0] = 0.2f, p.hand[1].trigger = 0.3f;
        CHECK(hs_used_signature(&p) == rest);
        p.hand[0].stick[0] = 0.8f;
        CHECK(hs_used_signature(&p) != rest);
        p = both(), p.hand[1].buttons = MKWVK_HAND_LOWER;
        CHECK(hs_used_signature(&p) != rest);
        p = both(), p.hand[0].buttons = MKWVK_HAND_VIEW;   /* (the highest bit, the Frame's View) */
        CHECK(hs_used_signature(&p) != rest);
        p = both(), p.hand[1].active = 0;
        CHECK(hs_used_signature(&p) != rest);   /* (a controller gone counts too) */
    }
    /* ---- the motion: gravity at rest, in the controller's own frame ---- */
    {
        float a[3], g[3];
        const float ahead[4] = {0, 0, 0, 1};
        hs_motion_reading(ahead, ahead, 0.01f, a, g);
        CHECK(near(a[0], 0, 1e-4f) && near(a[1], HS_G, 1e-4f) && near(a[2], 0, 1e-4f));   /* (flat, pointing ahead: +Y up) */
        CHECK(g[0] == 0 && g[1] == 0 && g[2] == 0);
        float down[4];
        about(1, 0, 0, -90, down);   /* (pointing at the floor: up is toward the player, +Z) */
        hs_motion_reading(down, down, 0, a, g);
        CHECK(near(a[0], 0, 1e-3f) && near(a[1], 0, 1e-3f) && near(a[2], HS_G, 1e-3f));
        float rolled[4];
        about(0, 0, 1, 90, rolled);   /* (rolled left: up is to its right) */
        hs_motion_reading(rolled, rolled, 0, a, g);
        CHECK(near(a[0], HS_G, 1e-3f) && near(a[1], 0, 1e-3f));
    }
    /* ---- a turn as its rate, about the controller's own axes ---- */
    {
        float a[3], g[3], q0[4], q1[4];
        about(0, 1, 0, 0, q0);
        about(0, 1, 0, 1, q1);   /* (1 degree left in 10 ms: 100 degrees a second about +Y) */
        hs_motion_reading(q0, q1, 0.01f, a, g);
        CHECK(near(g[1], 100 / 57.29578f, 1e-2f) && near(g[0], 0, 1e-4f) && near(g[2], 0, 1e-4f));
        about(1, 0, 0, 1, q1);   /* (pitched up) */
        hs_motion_reading(q0, q1, 0.01f, a, g);
        CHECK(near(g[0], 100 / 57.29578f, 1e-2f) && near(g[1], 0, 1e-4f));
        /* (in its own frame: pitching up while pointed 90 degrees left is still about its own +X) */
        float left[4], tilt[4], both_q[4];
        about(0, 1, 0, 90, left), about(1, 0, 0, 1, tilt);
        both_q[0] = left[3] * tilt[0] + left[0] * tilt[3] + left[1] * tilt[2] - left[2] * tilt[1];
        both_q[1] = left[3] * tilt[1] - left[0] * tilt[2] + left[1] * tilt[3] + left[2] * tilt[0];
        both_q[2] = left[3] * tilt[2] + left[0] * tilt[1] - left[1] * tilt[0] + left[2] * tilt[3];
        both_q[3] = left[3] * tilt[3] - left[0] * tilt[0] - left[1] * tilt[1] - left[2] * tilt[2];
        hs_motion_reading(left, both_q, 0.01f, a, g);
        CHECK(near(g[0], 100 / 57.29578f, 1e-2f) && near(g[1], 0, 1e-3f) && near(g[2], 0, 1e-3f));
        /* the same turn with its quaternion's sign flipped is no other turn (the shorter way round) */
        float neg[4] = {-q1[0], -q1[1], -q1[2], -q1[3]};
        about(1, 0, 0, 1, q1);
        hs_motion_reading(q0, neg, 0.01f, a, g);
        CHECK(near(g[0], 100 / 57.29578f, 1e-2f));
        /* the first pose: no turn */
        hs_motion_reading(q0, q1, 0, a, g);
        CHECK(g[0] == 0 && g[1] == 0 && g[2] == 0);
    }
    /* ---- the smoothing: a jitter held still is mostly taken out, a steady turn comes through, a flick quickly ---- */
    {
        HsSmooth f = {{0}, 0};
        float peak = 0;
        for (int i = 0; i < 200; i++) {
            float g[3] = {i & 1 ? 0.05f : -0.05f, 0, 0};
            hs_smooth(&f, g, 1 / 90.0f);
            if (i > 20 && fabsf(g[0]) > peak) peak = fabsf(g[0]);
        }
        CHECK(peak < 0.02f);
        f.have = 0;
        float g[3] = {1, 0, 0};
        hs_smooth(&f, g, 1 / 90.0f);
        CHECK(g[0] == 1);   /* (started again: the reading itself) */
        HsSmooth s = {{0}, 1};
        int frames = 0;
        for (float x = 0; x < 3.0f && frames < 90; frames++) {
            float flick[3] = {4, 0, 0};
            hs_smooth(&s, flick, 1 / 90.0f);
            x = flick[0];
        }
        CHECK(frames < 15);   /* (a quick turn: three quarters of it within a sixth of a second) */
    }
    /* ---- the vibration ---- */
    CHECK(hs_rumble_amp(0.5f, 0, -1, 100, 0) == 0.5f);
    CHECK(near(hs_rumble_amp(0.5f, 0, -1, 50, 0), 0.25f, 1e-6f));
    CHECK(hs_rumble_amp(0.5f, 0, -1, 100, 1) == 0);
    CHECK(hs_rumble_amp(0.9f, 0, -1, 300, 0) == 1);
    CHECK(hs_rumble_amp(0, 1, -1, 100, 0) == 0.75f);   /* (Test vibration) */
    CHECK(hs_rumble_amp(0.1f, 0, 0.6f, 100, 0) == 0.6f);   /* (a mod's, over the game's) */
    CHECK(hs_rumble_amp(0.1f, 1, 0.6f, 100, 1) == 0);
    /* ---- the right trigger's pull as a pad's R2 (0 to 1000), for the Hookshot; none without a right controller ---- */
    {
        MkwVkHeadsetPad p = both();
        p.hand[0].trigger = 0.9f, p.hand[1].trigger = 0.6f;
        CHECK(hs_r2_pull(&p) == 600);
        p.hand[1].trigger = 1.2f;
        CHECK(hs_r2_pull(&p) == 1000);
        p.hand[1].trigger = -0.1f;
        CHECK(hs_r2_pull(&p) == 0);
        p.hand[1].trigger = NAN;
        CHECK(hs_r2_pull(&p) == 0);
        p.hand[1].trigger = 0.6f, p.hand[1].active = 0;
        CHECK(hs_r2_pull(&p) == -1);
    }
    /* ---- ZR falling as what could hold it changed is no let-go; with the same source and hands, a let-go ---- */
    {
        enum { F = HS_SOURCE_FRONT, B = HS_SOURCE_BEHIND, X = HS_SOURCE_BRIDGE, S = HS_SOURCE_SCRIPT, N = HS_SOURCE_NONE };
        HsZrSeen w = {0, 0, 0, 0};
        CHECK(hs_zr_fell_with_source(&w, 1, F, 3, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, F, 3, 1) == 0);   /* (let go with everything there: the player's release) */
        CHECK(hs_zr_fell_with_source(&w, 1, F, 3, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, F, 1, 1) == 1);   /* (the right hand gone with it) */
        CHECK(hs_zr_fell_with_source(&w, 1, F, 3, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, F, 2, 1) == 1);   /* (the left hand gone: ZR on a grip, say) */
        CHECK(hs_zr_fell_with_source(&w, 1, F, 0, 1) == 0);   /* (a hand gone, ZR still held: a pad's, a key's) */
        CHECK(hs_zr_fell_with_source(&w, 0, F, 0, 1) == 0);   /* (then let go, the sources as they were: a let-go) */
        CHECK(hs_zr_fell_with_source(&w, 1, F, 0, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, B, 0, 1) == 1);   /* (the window behind: the keys no longer count, a key's ZR) */
        CHECK(hs_zr_fell_with_source(&w, 1, B, 0, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, N, 0, 1) == 1);   /* (the pads no longer counting behind) */
        CHECK(hs_zr_fell_with_source(&w, 1, X, 0, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, F, 0, 1) == 1);   /* (an exclusive source's ZR, the source over) */
        CHECK(hs_zr_fell_with_source(&w, 1, F, 0, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, X, 0, 1) == 1);   /* (an exclusive source beginning) */
        /* (review F14) the exclusive script and the exclusive bridge handing over to each other directly, ZR held by the
           one before and clear in the other's: another source, so no let-go, either way */
        CHECK(hs_zr_fell_with_source(&w, 1, S, 0, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, X, 0, 1) == 1);
        CHECK(hs_zr_fell_with_source(&w, 1, X, 0, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, S, 0, 1) == 1);
        CHECK(hs_zr_fell_with_source(&w, 1, S, 0, 1) == 0);   /* (the script letting go itself: a let-go) */
        CHECK(hs_zr_fell_with_source(&w, 0, S, 0, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, F, 3, 1) == 0);   /* (nothing held: a source going or coming is nothing) */
        CHECK(hs_zr_fell_with_source(&w, 0, F, 0, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 1, F, 0, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, F, 3, 1) == 0);   /* (a hand coming as ZR falls: not one going) */
        /* the other pads: one fewer as ZR falls (unplugged, or the builder's stalled and gone from the reading): no let-go;
           one more: nothing; the same: a let-go */
        CHECK(hs_zr_fell_with_source(&w, 1, F, 0, 2) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, F, 0, 1) == 1);
        CHECK(hs_zr_fell_with_source(&w, 1, F, 0, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, F, 0, 2) == 0);
        CHECK(hs_zr_fell_with_source(&w, 1, F, 0, 2) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, F, 0, 2) == 0);
        /* each reader's pads apart: SDL's pad gone as XInput's count takes its place (1 + 0, then 0 + 1), or XInput's handed
           to SDL (0 + 1, then 1 + 0): a pad gone all the same, no let-go */
        CHECK(hs_zr_fell_with_source(&w, 1, F, 0, 1) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, F, 0, 1 << 16) == 1);
        CHECK(hs_zr_fell_with_source(&w, 1, F, 0, 1 << 16) == 0);
        CHECK(hs_zr_fell_with_source(&w, 0, F, 0, 1) == 1);
        CHECK(hs_zr_fell_with_source(&w, 1, F, 0, 1 | 1 << 16) == 0);   /* (both: XInput's twin of an SDL pad) */
        CHECK(hs_zr_fell_with_source(&w, 0, F, 0, 1 | 1 << 16) == 0);   /* (let go, both still there: a let-go) */
    }
    return LS_DONE();
}

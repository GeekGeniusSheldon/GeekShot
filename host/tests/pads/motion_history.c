/* host/pad_sdl.c hos_sdl_motion_history: the readings handed to the game (GetSixAxisSensorStates) and to mods
   (hos_pad_motion), each source's by its own freshness. A pad's from the builder go with its stalled exchange (100 ms);
   a VR controller's go when the headset no longer has that hand as the Aim hand, there with its aim tracked and its pose
   recent, by its own clock, whatever any poll's clock says: a VR turn published just before a stall is not served on after
   tracking is lost (review F16). The headset is asked of the readings' own hand and pose, and not while they are a pad's. */
#include <stdint.h>
#include <string.h>
#include "c_check.h"
#include "hos_motion.h"
typedef int SRWLOCK;
static void AcquireSRWLockShared(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockShared(SRWLOCK *l) { (void)l; }
static SRWLOCK state_lock;
static int64_t motion_sample_ns, clock_now;
static int motion_head, motion_count, motion_live, motion_headset, remote, aim_live, aim_asked, aim_hand = -1;
static unsigned motion_hist_epoch, aim_epoch;
static int64_t motion_pose_ns, aim_pose = -1;
static HosMotionSample motion_hist[HOS_MOTION_HISTORY];
static int64_t hos_now_ns(void) { return clock_now; }
unsigned hos_gyro_aim_ownership_epoch(void) { return aim_epoch; }
static int game_builder_pads_remote(void) { return remote; }
int hos_headset_aim_live(int hand, int64_t pose_ns) { aim_asked++, aim_hand = hand, aim_pose = pose_ns; return aim_live; }
#include "cut/motion_history.inc"

static int history(void) {
    HosMotionSample out[4];
    return hos_sdl_motion_history(out, 4);
}

int main(void) {
    const int64_t ms = 1000000;
    clock_now = 10000 * ms, motion_live = 1, motion_count = 3, motion_head = 2;
    /* a pad's: its own clock with the builder's pads, none to go by with SDL's own; the headset not asked */
    motion_headset = 0, aim_live = 0;
    for (remote = 0; remote <= 1; remote++) {
        motion_sample_ns = clock_now - 4 * ms;
        CHECK(history() == 3);
        motion_sample_ns = clock_now - 101 * ms;   /* (the poll stalled) */
        CHECK(history() == (remote ? 0 : 3));
    }
    CHECK(aim_asked == 0);
    /* a VR controller's (the left hand's, from the pose at 9000 ms): the headset's word alone, on that hand and pose */
    motion_headset = 1, motion_pose_ns = 9000 * ms;
    for (remote = 0; remote <= 1; remote++) {
        aim_live = 1;
        motion_sample_ns = clock_now - 4 * ms;
        CHECK(history() == 3);
        motion_sample_ns = clock_now - 500 * ms;   /* (the poll stalled just after it published: held, still tracked) */
        CHECK(history() == 3);
        aim_live = 0;   /* (tracking lost, the hand gone or the headset's frames late: no longer the game's) */
        CHECK(history() == 0);
        motion_sample_ns = clock_now - 4 * ms;   /* (and so with the poll fresh too) */
        CHECK(history() == 0);
    }
    CHECK(aim_asked > 0 && aim_hand == 0 && aim_pose == 9000 * ms);
    motion_headset = 2, aim_live = 1;   /* (the right hand's) */
    CHECK(history() == 3 && aim_hand == 1);
    /* a Custom gyro ownership change cuts the history: readings from before the boundary are never handed out */
    aim_epoch = 1;
    CHECK(history() == 0);
    motion_hist_epoch = 1;
    CHECK(history() == 3);
    motion_live = 0, aim_live = 1;   /* (no motion: none) */
    CHECK(history() == 0);
    return LS_DONE();
}

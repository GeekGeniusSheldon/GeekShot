/* The Custom gyro handoff boundary in the Original motion history (host/pad_sdl.c): readings owned by Custom, or whose
   acquisition crosses an ownership change, are cut and never handed out; fresh Original readings after the boundary
   start a new history with monotonic sampling numbers. */
#include <stdint.h>
#include <string.h>
#include "c_check.h"
#include "hos_motion.h"
#define HOS_MOTION_HISTORY_KEEP HOS_MOTION_HISTORY
typedef int SRWLOCK;
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void AcquireSRWLockShared(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockShared(SRWLOCK *l) { (void)l; }
static SRWLOCK state_lock;
static int64_t motion_sample_ns, clock_now = 1000000000;
static int64_t motion_readings;
static HosMotionSample motion_hist[HOS_MOTION_HISTORY];
static int motion_head, motion_count, motion_live, motion_headset;
static unsigned motion_hist_epoch;
static int64_t motion_pose_ns;
static int owned, remote;
static unsigned epoch;
static int64_t hos_now_ns(void) { return clock_now; }
static int game_builder_pads_remote(void) { return remote; }
static int hos_headset_aim_live(int hand, int64_t pose_ns) { (void)hand; (void)pose_ns; return owned; }
static int hos_gyro_aim_owns_sensor(void) { return owned; }
static unsigned hos_gyro_aim_ownership_epoch(void) { return epoch; }
static void owner(int on) { if (on != owned) owned = on, epoch++; }

#include "cut/motion_handoff.inc"

static HosMotionSample sample_at(int64_t t, float gx) {
    HosMotionSample r;
    memset(&r, 0, sizeof r);
    r.st.gyro[0] = gx;
    r.dt_ns = 4000000;
    (void)t;
    return r;
}
static int read(HosMotionSample *out, int max) { return hos_sdl_motion_history(out, max); }
static int publish(int custom_at_read, unsigned acquire_epoch, int fresh, int64_t now, float gx) {
    HosMotionSample r = sample_at(now, gx);
    return motion_history_publish(r, custom_at_read, acquire_epoch, fresh, now, 0, 0);
}

int main(void) {
    HosMotionSample out[4];
    int custom;
    unsigned acquire;
    /* Original polls fill the history with consecutive sampling numbers */
    motion_history_acquire(&custom, &acquire);
    CHECK(!custom && acquire == 0);
    CHECK(publish(custom, acquire, 1, 1000000, 1.0f));
    motion_history_acquire(&custom, &acquire);
    CHECK(publish(custom, acquire, 0, 1004000, 2.0f));
    CHECK(read(out, 4) == 2 && out[0].n > out[1].n && out[0].st.gyro[0] == 2.0f);
    const int64_t before_custom_n = out[0].n;

    /* Custom owns the sensor: no Original sample may be handed out, even before the next pad poll */
    owner(1);
    CHECK(hos_gyro_aim_owns_sensor() && hos_gyro_aim_ownership_epoch() == 1);
    CHECK(read(out, 4) == 0);

    /* a pad poll that starts while Custom owns and ends after Original owns is cut */
    motion_history_acquire(&custom, &acquire);
    CHECK(custom == 1 && acquire == 1);
    owner(0);
    CHECK(publish(custom, acquire, 1, 1008000, 3.0f) == 0);
    CHECK(read(out, 4) == 0 && motion_live == 0 && motion_count == 0);

    /* a poll that starts Original and crosses Custom starting and ending inside it is cut too */
    motion_history_acquire(&custom, &acquire);
    CHECK(custom == 0 && acquire == 2);
    owner(1); owner(0);
    CHECK(publish(custom, acquire, 1, 1012000, 4.0f) == 0);
    CHECK(read(out, 4) == 0 && motion_live == 0);

    /* fresh Original samples after the boundary are delivered with monotonic sampling numbers and no old entries */
    motion_history_acquire(&custom, &acquire);
    CHECK(custom == 0 && acquire == 4);
    CHECK(publish(custom, acquire, 1, 1016000, 5.0f));
    motion_history_acquire(&custom, &acquire);
    CHECK(publish(custom, acquire, 0, 1020000, 6.0f));
    CHECK(read(out, 4) == 2);
    CHECK(out[0].st.gyro[0] == 6.0f && out[1].st.gyro[0] == 5.0f);
    CHECK(out[0].n == out[1].n + 1 && out[1].n > before_custom_n);
    const int64_t fresh_base = out[0].n;

    /* a poll ending while Custom owns is cut; a later fresh Original poll starts a new history after the boundary */
    motion_history_acquire(&custom, &acquire);
    owner(1);
    CHECK(publish(custom, acquire, 1, 1024000, 7.0f) == 0);
    CHECK(read(out, 4) == 0);
    owner(0);
    CHECK(read(out, 4) == 0);
    motion_history_acquire(&custom, &acquire);
    CHECK(custom == 0 && acquire == 6);
    CHECK(publish(custom, acquire, 1, 1028000, 8.0f));
    CHECK(read(out, 4) == 1);
    CHECK(out[0].st.gyro[0] == 8.0f && out[0].n > fresh_base);
    return LS_DONE();
}

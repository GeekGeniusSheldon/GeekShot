/* Compile the production reader with a simulated hidraw endpoint. Linux only. */
#define LONGSHOT_ENV_H
static int env_on_or(const char *name, int def) { (void)name; return def; }
#include <stdint.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <unistd.h>
static unsigned char reply[65], packet[64];
static int reply_size, pending, writes, mode, missed, get_calls;
static int feature(int fd, unsigned long req, void *data);
static ssize_t next_packet(int fd, void *data, size_t size);
#define ioctl feature
#define read next_packet
#include "../host/deck_imu.c"
#undef ioctl
#undef read
void hos_log(const char *fmt, ...) { (void)fmt; }
static int feature(int fd, unsigned long req, void *data) {
    (void)fd; unsigned char *p = data;
    if (req == DECK_IMU_IOCTL_GFEATURE) { get_calls++; if (missed) return -1; memcpy(p, reply, sizeof reply); return reply_size; }
    if (p[1] == 0x87) { writes++; mode = p[4] | p[5]<<8; }
    return 65;
}
static ssize_t next_packet(int fd, void *data, size_t size) {
    (void)fd; (void)size; if (!pending) {errno = EAGAIN; return -1;} pending = 0; memcpy(data, packet, 64); return 64;
}
#define CHECK(x) do { if (!(x)) {fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);return 1;} } while(0)
int main(void) {
    const unsigned char wire[] = {0,0x89,3,48,0x00,0x01};
    memcpy(reply,wire,sizeof wire); reply_size=65;
    CHECK(deck_imu_read_setting(9)==256);
    memmove(reply, wire+1, sizeof wire-1); reply_size=5; CHECK(deck_imu_read_setting(9)==256);
    reply_size=4; CHECK(deck_imu_read_setting(9)<0);
    reply_size=5; reply[1]=2; CHECK(deck_imu_read_setting(9)<0);
    reply[1]=3; reply[2]=1; CHECK(deck_imu_read_setting(9)<0);
    puts("PASS feature framing, actual length and setting identity");
    float a[3], g[3];
    imu_fd=9; imu_writable=1; imu_saved=-1; imu_set=-1; missed=1; get_calls=0;
    packet[0]=1; packet[2]=9; packet[3]=64;
    for (int i=0;i<50;i++) { pending=1; CHECK(!deck_imu_poll(a,g,2000000000LL+i*4000000LL)); }
    CHECK(!deck_imu_present(2300000000LL) && !writes && get_calls==1);
    missed=0; memcpy(reply,wire,sizeof wire); reply_size=65; pending=1;
    CHECK(!deck_imu_poll(a,g,5500000000LL)); CHECK(writes==1 && mode==0x118);
    packet[29]=64; pending=1; CHECK(deck_imu_poll(a,g,5504000000LL)); CHECK(deck_imu_present(5504000000LL));
    CHECK(deck_imu_poll(a,g,5505000000LL));
    /* a pad lying still sends the same nonzero sample again and again: presence holds, no filter reset */
    for (int i=0;i<900;i++) { pending=1; CHECK(deck_imu_poll(a,g,5510000000LL+i*4000000LL)); }
    CHECK(deck_imu_present(5510000000LL+899*4000000LL));
    /* its sensors off: reports still arrive, six zero fields, so the stream stops being a reading once the window
       since the last nonzero sample has passed, and the setting is asked about again rather than once */
    packet[29]=0;
    for (int i=0;i<900;i++) { pending=1; deck_imu_poll(a,g,9200000000LL+i*4000000LL); }
    CHECK(!deck_imu_present(9200000000LL+899*4000000LL));
    CHECK(writes>=2);
    const int settled = writes;
    reply[4]=0x20; deck_imu_stop(); CHECK(writes==settled); /* Steam changed the mode: no restore. */
    puts("PASS zero stream, bounded retry, unrelated mode bits preserved, live gravity, still pad, ownership");
    return 0;
}

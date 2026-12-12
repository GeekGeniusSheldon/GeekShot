// A movie whose pictures decode slower than they are apart is shown, not skipped (nn_video.c dec_acquire; issues 146, 179):
// the catch-up follows the recent decode time, not the movie's mean; every acquire waits ~100 ms for a picture.
#include "video_acquire.h"
static void *host_of(uint64_t obj, uint32_t magic) {
    if (magic == DEC_MAGIC) return obj == 1 ? &dec : NULL;
    return magic == POOL_MAGIC && obj == 2 ? &pool : NULL;
}
static int bad;
static void check(int ok, const char *what) { if (!ok) { printf("FAIL: %s\n", what); bad = 1; } }
static void reset(void) {
    for (int i = 0; i < MAX_QUEUE; i++) picture_free(&dec.queue[i]);
    memset(&dec, 0, sizeof dec);
    if (!pool.nv12) pool.w = pool.h = 4, pool.count = 1, pool.nv12 = (uint8_t *)calloc(1, 4 * 4 * 3 / 2);
    dec.slots[0] = 2;
    sleeps = decode_calls = 0;
}
static uint64_t acquire(void) {
    static uint32_t index;
    static uint64_t sync;
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = (uint64_t)(uintptr_t)&index, c.x[1] = (uint64_t)(uintptr_t)&sync, c.x[2] = 1;
    dec_acquire(&c);
    return c.x[0];
}
int main(void) {
    reset();
    clock_ns = 1000000000;
    uint64_t r = acquire();
    check(r == 0 && sleeps == 50, "the first acquire waits ~100 ms for a picture, as every other");
    dec.busy[0] = 0;
    r = acquire();
    check(r == 0 && sleeps == 100, "an acquire after the first waits ~100 ms");

    reset();
    clock_ns = 200000000;
    dec.clock_set = 1, dec.clock_ns = 0, dec.clock_pts = 0;
    dec.queue[0].w = dec.queue[0].h = 4, dec.queue[0].pts = 16666667, dec.queue[0].last = 0;
    dec.queue[0].nv12 = (uint8_t *)calloc(1, 4 * 4 * 3 / 2);
    dec.qn = 1, dec.decoded = 8, dec.first_pts = 0, dec.end_pts = 7 * 16666667, dec.recent_ns = 20000000;
    pending.pkt = &packet, dec.phead = &pending;
    r = acquire();
    check(r == 0 && decode_calls == 0 && dec.last_pts == 16666667 && dec.skipped == 0,
          "a decoder slower than the pictures shows the late one instead of decoding in order to skip it");

    reset();
    clock_ns = 200000000;
    dec.clock_set = 1, dec.clock_ns = 0, dec.clock_pts = 0;
    dec.queue[0].w = dec.queue[0].h = 4, dec.queue[0].pts = 16666667, dec.queue[0].last = 0;
    dec.queue[0].nv12 = (uint8_t *)calloc(1, 4 * 4 * 3 / 2);
    dec.qn = 1, dec.decoded = 8, dec.first_pts = 0, dec.end_pts = 7 * 16666667;
    dec.decode_ns = 426000000 + 7 * 5000000, dec.recent_ns = 5000000;   /* (a slow first decode, fast ones since) */
    pending.pkt = &packet, pending.next = NULL, dec.phead = &pending;
    r = acquire();
    check(r == 0 && decode_calls == 1 && dec.skipped >= 1 && dec.last_pts == 1000000000,
          "a slow first decode does not turn the catch-up off once the decoder keeps up");

    reset();
    clock_ns = 200000000;
    dec.clock_set = 1, dec.clock_ns = 0, dec.clock_pts = 0;
    dec.queue[0].w = dec.queue[0].h = 4, dec.queue[0].pts = 16666667, dec.queue[0].last = 0;
    dec.queue[0].nv12 = (uint8_t *)calloc(1, 4 * 4 * 3 / 2);
    dec.qn = 1, dec.decoded = 8, dec.first_pts = 0, dec.end_pts = 7 * 16666667, dec.recent_ns = 5000000;
    pending.pkt = &packet, pending.next = NULL, dec.phead = &pending;
    r = acquire();
    check(r == 0 && decode_calls == 1 && dec.skipped >= 1 && dec.last_pts == 1000000000,
          "a faster decoder still decodes ahead and skips the late picture");
    if (!bad) puts("ok");
    return bad;
}

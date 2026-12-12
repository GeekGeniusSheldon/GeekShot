// The movie decoder's worker (nn_video.c) on a std::thread with a stand-in AV1 decoder: submission, a bounded ring, EOS,
// Flush joining the worker and clearing its work, stop, restart, its sleep timer let go, and CreateThread failing.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <thread>
#include <chrono>
#include <mutex>
#include <atomic>
#include <condition_variable>
#include <emmintrin.h>

typedef long long LONG64;
typedef long LONG;
typedef uint32_t DWORD;
typedef void *LPVOID;
typedef DWORD (*LPTHREAD_START_ROUTINE)(LPVOID);
#ifndef WINAPI
#define WINAPI
#endif
#ifndef INFINITE
#define INFINITE 0xFFFFFFFFu
#endif
typedef void *HANDLE;

typedef struct AVCodecContext { const char *name; } AVCodecContext;
typedef struct AVPacket { uint8_t *data; int size; int64_t pts; } AVPacket;
typedef struct AVFrame {
    int width, height, format;
    int64_t pts;
    uint8_t *data[4];
    int linesize[4];
} AVFrame;
struct SwsContext;
enum AVPixelFormat { AV_PIX_FMT_NV12 = 0, AV_PIX_FMT_YUV420P = 1, AV_PIX_FMT_YUVA420P = 2, AV_PIX_FMT_RGBA = 3 };
#define SWS_BILINEAR 0
#define AVERROR(e) (-(e))
#define EAGAIN 11

typedef struct { std::mutex mutex; } SRWLOCK;
#define SRWLOCK_INIT {}
static void AcquireSRWLockExclusive(SRWLOCK *l) { l->mutex.lock(); }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { l->mutex.unlock(); }
static int64_t movie_totals[5];
static int video_log(void) { return 0; }
static void hos_log(const char *f, ...) { (void)f; }
static int64_t clock_ns = 1000000000;
static int64_t hos_now_ns(void) { return clock_ns; }
static int64_t hos_background_held_ns(void) { return 0; }
static int64_t movie_now(void) { return hos_now_ns() - hos_background_held_ns(); }
static void hos_sleep_ns(int64_t ns) { clock_ns += ns; }
static std::atomic<int> sleep_cleanups{0};
static void hos_sleep_thread_cleanup(void) { sleep_cleanups.fetch_add(1); }
static void hos_system_event_clear(uint64_t e) { (void)e; }
static void hos_system_event_signal(uint64_t e) { (void)e; }
static void av_packet_free(AVPacket **p) { if (p && *p) { free(*p); *p = NULL; } }
static int avcodec_send_packet(AVCodecContext *c, AVPacket *p) { (void)c; (void)p; return 0; }
static int avcodec_receive_frame(AVCodecContext *c, AVFrame *f) { (void)c; (void)f; return EAGAIN; }
static void avcodec_flush_buffers(AVCodecContext *c) { (void)c; }
static struct SwsContext *sws_getContext(int a, int b, int c, int d, int e, int f, int g, void *h, void *i, void *j) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; return NULL;
}
static void sws_freeContext(struct SwsContext *s) { (void)s; }
static void sws_scale(struct SwsContext *s, const uint8_t *const d[], const int st[], int a, int b, uint8_t *const o[], const int os[]) {
    (void)s; (void)d; (void)st; (void)a; (void)b; (void)o; (void)os;
}
static LONG64 InterlockedIncrement(volatile LONG *p) { return ++*p; }
static void *hos_xrealloc(void *p, size_t n, const char *what) { (void)what; return realloc(p, n); }

struct FakeThread { std::thread thread; };
static int thread_fail;
static std::atomic<int> thread_starts{0};
static void *CreateThread(void *, size_t, LPTHREAD_START_ROUTINE fn, LPVOID arg, DWORD, DWORD *) {
    if (thread_fail) return NULL;
    FakeThread *h = new FakeThread;
    thread_starts.fetch_add(1);
    h->thread = std::thread(fn, arg);
    return h;
}
static DWORD WaitForSingleObject(void *h, DWORD) {
    FakeThread *t = (FakeThread *)h;
    if (t && t->thread.joinable()) t->thread.join();
    delete t;
    return 0;
}
static void CloseHandle(void *) {}

#include "cut/video_types_worker.inc"
typedef struct { uint64_t x[32]; } Ctx;
#define ARG(n) (c->x[n])
#define RET(v) (c->x[0] = (uint64_t)(v))
static Dec *flush_dec;
static Dec *host_of(uint64_t obj, uint32_t magic) { (void)obj; (void)magic; return flush_dec; }
static void movie_report(Dec *d) { (void)d; }
static void picture_free(Picture *p);
static void pending_free(Dec *d);
static void decode_pending(Dec *d);
static void worker_start(Dec *d);
static void worker_stop(Dec *d);

static int fake_pictures = 1;
static uint8_t fake_y[16], fake_uv[8];
static std::mutex gate_mu;
static std::condition_variable gate_cv;
static int gate_block, gate_entered, gate_open;
static void fake_decode(void *mf, const uint8_t *data, size_t size, int64_t pts, mf_av1_picture_fn picture, void *user) {
    (void)mf; (void)data; (void)size;
    if (gate_block) {
        std::unique_lock<std::mutex> lock(gate_mu);
        gate_entered = 1;
        gate_cv.notify_all();
        gate_cv.wait(lock, [] { return gate_open != 0; });
        gate_block = 0;
    }
    for (int i = 0; i < fake_pictures; i++) picture(user, fake_y, fake_uv, 4, 4, 4, pts + i);
}
static Av1Decoder fake_av1 = {"fake", NULL, fake_decode, NULL, NULL};
static void fake_gate_reset(void) {
    std::lock_guard<std::mutex> guard(gate_mu);
    gate_block = 1, gate_entered = 0, gate_open = 0;
}
static void fake_gate_wait(void) {
    std::unique_lock<std::mutex> lock(gate_mu);
    gate_cv.wait_for(lock, std::chrono::seconds(2), [] { return gate_entered != 0; });
}
static int fake_gate_entered(void) {
    std::lock_guard<std::mutex> guard(gate_mu);
    return gate_entered;
}
static void fake_gate_release(void) {
    std::lock_guard<std::mutex> guard(gate_mu);
    gate_open = 1;
    gate_cv.notify_all();
}



static void push_pending(Dec *d, int64_t pts, int last) {
    AcquireSRWLockExclusive(&d->lock);
    Pending *n = (Pending *)calloc(1, sizeof *n);
    if (!last) {
        n->pkt = (AVPacket *)calloc(1, sizeof *n->pkt);
        n->pkt->pts = pts;
    }
    if (d->ptail) d->ptail->next = n; else d->phead = n;
    d->ptail = n;
    d->npending++;
    ReleaseSRWLockExclusive(&d->lock);
}
static void free_queue(Dec *d) {
    AcquireSRWLockExclusive(&d->lock);
    for (int i = 0; i < d->qn; i++) picture_free(&d->queue[(d->qhead + i) % MAX_QUEUE]);
    d->qhead = d->qn = 0;
    pending_free(d);
    ReleaseSRWLockExclusive(&d->lock);
}
static int read_qn(Dec *d) { AcquireSRWLockExclusive(&d->lock); const int v = d->qn; ReleaseSRWLockExclusive(&d->lock); return v; }
static int read_eos(Dec *d) { AcquireSRWLockExclusive(&d->lock); const int v = d->eos; ReleaseSRWLockExclusive(&d->lock); return v; }
static int read_pending(Dec *d) { AcquireSRWLockExclusive(&d->lock); const int v = d->phead != NULL; ReleaseSRWLockExclusive(&d->lock); return v; }
static int read_worker_on(Dec *d) { AcquireSRWLockExclusive(&d->lock); const int v = d->worker_on; ReleaseSRWLockExclusive(&d->lock); return v; }
static int read_stopping(Dec *d) { AcquireSRWLockExclusive(&d->lock); const int v = d->worker_stopping; ReleaseSRWLockExclusive(&d->lock); return v; }
static int wait_stopping(Dec *d) {
    for (int i = 0; i < 2000; i++) {
        if (read_stopping(d)) return 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return -1;
}
static int read_stopped(Dec *d) { AcquireSRWLockExclusive(&d->lock); const int v = d->stopped; ReleaseSRWLockExclusive(&d->lock); return v; }
static int64_t queue_pts(Dec *d, int at) {
    AcquireSRWLockExclusive(&d->lock);
    const int64_t v = d->queue[(d->qhead + at) % MAX_QUEUE].pts;
    ReleaseSRWLockExclusive(&d->lock);
    return v;
}
static int last_picture_is_last(Dec *d) {
    AcquireSRWLockExclusive(&d->lock);
    const int v = d->eos && d->qn > 0 && d->queue[(d->qhead + d->qn - 1) % MAX_QUEUE].last;
    ReleaseSRWLockExclusive(&d->lock);
    return v;
}
static void start_worker(Dec *d) { AcquireSRWLockExclusive(&d->lock); worker_start(d); ReleaseSRWLockExclusive(&d->lock); }
static void decode_pending_test(Dec *d) { AcquireSRWLockExclusive(&d->lock); decode_pending(d); ReleaseSRWLockExclusive(&d->lock); }
static int wait_for(Dec *d, int eos, int target) {
    for (int i = 0; i < 2000; i++) {
        AcquireSRWLockExclusive(&d->lock);
        const int value = eos ? d->eos : d->qn;
        ReleaseSRWLockExclusive(&d->lock);
        if (value >= target) return 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return -1;
}

static void drain(Dec *d) { (void)d; }
#include "cut/video_worker_code.inc"

int main(void) {
    int bad = 0;
    #define CHECK(x, msg) do { if (!(x)) { fprintf(stderr, "FAIL: %s\n", msg); bad++; } } while (0)

    Dec *d = new Dec();
    d->mf = (void *)1;
    d->av1 = &fake_av1;
    fake_pictures = 1;
    push_pending(d, 0, 0);
    start_worker(d);
    CHECK(wait_for(d, 0, 1) == 0, "the worker decodes a submission");
    CHECK(read_qn(d) == 1, "the worker publishes exactly one picture");
    worker_stop(d);
    CHECK(!read_worker_on(d), "worker_stop joins the worker");
    CHECK(sleep_cleanups.load() == 1, "the worker releases its thread-local sleep timer");
    free_queue(d);
    delete d;

    d = new Dec();
    d->mf = (void *)1;
    d->av1 = &fake_av1;
    fake_pictures = MAX_QUEUE + 4;
    push_pending(d, 0, 0);
    start_worker(d);
    CHECK(wait_for(d, 0, MAX_QUEUE) == 0, "the worker fills the ring");
    CHECK(read_qn(d) <= MAX_QUEUE, "the worker never overruns the ring");
    worker_stop(d);
    CHECK(!read_worker_on(d), "a full ring does not stop the worker from joining");
    free_queue(d);
    delete d;

    d = new Dec();
    d->mf = (void *)1;
    d->av1 = &fake_av1;
    fake_pictures = 1;
    push_pending(d, 0, 1);
    start_worker(d);
    CHECK(wait_for(d, 1, 1) == 0, "the end submission reaches EOS");
    CHECK(last_picture_is_last(d), "the last picture is marked last");
    worker_stop(d);
    free_queue(d);
    delete d;

    /* A flush with decoded work and a queued submission clears both, joins the worker, and leaves the next
       submission to a new worker with a picture that is not the pre-flush one. */
    d = new Dec();
    d->ctx = (AVCodecContext *)1;
    d->mf = (void *)1;
    d->av1 = &fake_av1;
    fake_pictures = 1;
    push_pending(d, 0, 0);
    start_worker(d);
    CHECK(wait_for(d, 0, 1) == 0, "the first worker decodes before the flush");
    CHECK(read_qn(d) == 1, "the pre-flush picture is queued");
    push_pending(d, 1, 0);
    flush_dec = d;
    Ctx flush_ctx = {0};
    dec_flush(&flush_ctx, "test");
    CHECK(read_qn(d) == 0, "Flush clears the decoded queue");
    CHECK(!read_pending(d), "Flush clears the pending submissions");
    CHECK(!read_worker_on(d), "Flush joins the worker");
    CHECK(read_stopped(d), "Flush marks the decoder stopped");
    push_pending(d, 99, 0);
    start_worker(d);
    CHECK(wait_for(d, 0, 1) == 0, "a submission after Flush starts a new worker");
    CHECK(queue_pts(d, 0) == 99,
          "the restarted worker's picture is the new submission, not the pre-flush one");
    worker_stop(d);
    free_queue(d);
    delete d;

    /* A stop keeps the start barrier set across the gap between joining the worker and clearing the backend, so a
       submission that arrives in that gap cannot start a replacement. dec_flush is the caller that clears it. */
    d = new Dec();
    d->ctx = (AVCodecContext *)1;
    d->mf = (void *)1;
    d->av1 = &fake_av1;
    fake_pictures = 1;
    push_pending(d, 0, 0);
    start_worker(d);
    CHECK(wait_for(d, 0, 1) == 0, "the barrier test's worker decodes first");
    worker_stop(d);
    CHECK(read_stopping(d), "worker_stop keeps the start barrier set");
    push_pending(d, 99, 0);
    start_worker(d);
    CHECK(!read_worker_on(d), "a submission in the stop-to-flush gap cannot start a worker");
    flush_dec = d;
    Ctx barrier_ctx = {0};
    dec_flush(&barrier_ctx, "test");
    CHECK(!read_stopping(d), "Flush clears the start barrier after the backend cleanup");
    CHECK(!read_worker_on(d), "the barrier test leaves no replacement worker");
    free_queue(d);
    delete d;

    /* A real overlap: the worker is held inside decode while dec_flush is joining it. A submission arriving in that
       window must add work but must not start a replacement; after the join, Flush clears that work and releases the
       barrier. */
    d = new Dec();
    d->ctx = (AVCodecContext *)1;
    d->mf = (void *)1;
    d->av1 = &fake_av1;
    fake_pictures = 1;
    fake_gate_reset();
    push_pending(d, 0, 0);
    start_worker(d);
    fake_gate_wait();
    CHECK(fake_gate_entered(), "the worker is held inside decode for the overlap");
    flush_dec = d;
    Ctx overlap_ctx = {0};
    const int starts_before = thread_starts.load();
    std::thread flusher([&] { dec_flush(&overlap_ctx, "test"); });
    CHECK(wait_stopping(d) == 0, "Flush is stopping the held worker");
    push_pending(d, 99, 0);
    start_worker(d);
    CHECK(thread_starts.load() == starts_before, "a submission during the overlapping Flush cannot start a worker");
    fake_gate_release();
    flusher.join();
    CHECK(!read_pending(d), "the overlapping Flush clears the submission that arrived during it");
    CHECK(!read_stopping(d), "the overlapping Flush releases the start barrier");
    CHECK(!read_worker_on(d), "the overlapping Flush leaves no replacement worker");
    free_queue(d);
    delete d;

    /* The same flush path with work still waiting in the submission list and no worker running. */
    d = new Dec();
    d->ctx = (AVCodecContext *)1;
    d->mf = (void *)1;
    d->av1 = &fake_av1;
    fake_pictures = 1;
    push_pending(d, 40, 0);
    push_pending(d, 41, 0);
    CHECK(read_pending(d) && read_qn(d) == 0, "the pending-only flush has queued work");
    flush_dec = d;
    Ctx pending_flush_ctx = {0};
    dec_flush(&pending_flush_ctx, "test");
    CHECK(!read_pending(d), "Flush clears submissions that were never decoded");
    CHECK(read_qn(d) == 0, "Flush leaves no picture from the pending-only work");
    free_queue(d);
    delete d;

    thread_fail = 1;
    d = new Dec();
    d->mf = (void *)1;
    d->av1 = &fake_av1;
    fake_pictures = 1;
    start_worker(d);
    CHECK(!read_worker_on(d), "a failed CreateThread does not claim a worker");
    push_pending(d, 0, 0);
    decode_pending_test(d);
    CHECK(read_qn(d) == 1, "the synchronous fallback decodes the submission");
    free_queue(d);
    delete d;
    thread_fail = 0;

    if (!bad) puts("ok");
    return bad;
}

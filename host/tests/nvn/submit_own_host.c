/* host/nvn_native.c's submit and recording (cut) with the fixture's back end: a submit is queued, the replay
   (submit_own_replay.cpp) takes the queue when a case says, as the render thread does behind the game. */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>   /* (Linux: host/posix's) */
#include "rx_nvn.h"
#include "longshot_env.h"

typedef struct { uint64_t x[32]; } Ctx;
#define WINDOW 0x100000ull
uint8_t *fx_mem;
#define A64_MEM fx_mem
#define CMD_G 0x1000ull    /* (the command buffer object) */
#define QUEUE_G 0x2000ull  /* (the queue) */
#define LIST_G 0x3000ull   /* (the submit's handle array) */
#define TEX_G 0x4000ull    /* (the deferred binds' arrays) */
#define BUFS_G 0x5000ull
#define PROG_G 0x6000ull   /* (the program object) */
#define CTL_G 0x8000ull    /* (the recording's control memory: AddControlMemory over it releases the recording) */
_Thread_local int fx_pause_here;   /* (a case's writer thread: its next read of the buffer array waits for fx_go) */
volatile int fx_paused, fx_go;
void fx_yield(void);
static void *hos_guest_range(uint64_t a, uint64_t n) {
    if (fx_pause_here && a == BUFS_G) {   /* (in resolve_deferred: the texture binds written, the buffers not yet) */
        fx_pause_here = 0;
        __atomic_store_n(&fx_paused, 1, __ATOMIC_SEQ_CST);
        while (!__atomic_load_n(&fx_go, __ATOMIC_SEQ_CST)) fx_yield();
    }
    return a < WINDOW && n <= WINDOW - a ? fx_mem + a : NULL;
}
static void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("FAIL: stopped: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    exit(3);
}
static void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("log: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}
static void *hos_xrealloc(void *p, size_t n, const char *what) { (void)what; p = realloc(p, n); if (!p) exit(4); return p; }
static void *hos_xcalloc(size_t n, size_t m, const char *what) { (void)what; void *p = calloc(n, m); if (!p) exit(4); return p; }
static void *hos_xmalloc(size_t n, const char *what) { (void)what; void *p = malloc(n); if (!p) exit(4); return p; }
/* (a case's: the takes of one lock, resolve_lock, that had to wait, counted) */
static SRWLOCK *fx_watched;
volatile LONG fx_waits;
static SRWLOCK *fx_take_at;   /* (a case's, once: fx_take_then runs right before the next take of this lock) */
static void (*fx_take_then)(void);
static void fx_take(SRWLOCK *l) {
    if (l == __atomic_load_n(&fx_take_at, __ATOMIC_SEQ_CST) && __atomic_exchange_n(&fx_take_at, (SRWLOCK *)0, __ATOMIC_SEQ_CST))
        fx_take_then();
    if (l != fx_watched) {
        AcquireSRWLockExclusive(l);
    } else if (!TryAcquireSRWLockExclusive(l)) {
        __atomic_add_fetch(&fx_waits, 1, __ATOMIC_SEQ_CST);
        AcquireSRWLockExclusive(l);
    }
}
#define AcquireSRWLockExclusive fx_take
/* (a case's: a recording's mark. A compare-and-swap on it while it holds no token (SUBMIT_MARK, bit 62) and while no reader
   without a slot is counted (copy_readers_over: no copy is let go then) is counted: a submission reading its recording again
   after its own mark settled it, when a release and a walk could have let it go) */
const volatile uint64_t *fx_cas_watch;
volatile LONG fx_cas_late;
static long fx_readers_counted(void);
static void fx_cas_at(const volatile void *p) {
    if (p == (const volatile void *)fx_cas_watch && !(__atomic_load_n(fx_cas_watch, __ATOMIC_SEQ_CST) & (1ull << 62)) &&
        !fx_readers_counted())
        __atomic_add_fetch(&fx_cas_late, 1, __ATOMIC_SEQ_CST);
}
#define __atomic_compare_exchange_n(p, e, d, w, s, f) (fx_cas_at(p), __atomic_compare_exchange_n(p, e, d, w, s, f))

/* ---- the back end: submits queued; the fixture replays them when a case says (the render thread behind the game) ---- */
typedef struct { int n; uint64_t h[64]; } fx_job_t;
static fx_job_t fx_jobs[64];
uint64_t fx_pushed, fx_replayed;
static SRWLOCK fx_push_lock = SRWLOCK_INIT;   /* (two threads' submits in a case) */
void (*fx_pushed_then)(void);   /* (a case's, once: what another thread does right after a push, before the submit marks) */
void rx_nvn_submit(const uint64_t *h, int n) {
    AcquireSRWLockExclusive(&fx_push_lock);
    if (fx_pushed == 64) exit(4);
    fx_jobs[fx_pushed].n = n;
    memcpy(fx_jobs[fx_pushed].h, h, 8 * (size_t)n);
    __atomic_store_n(&fx_pushed, fx_pushed + 1, __ATOMIC_RELEASE);
    ReleaseSRWLockExclusive(&fx_push_lock);
    void (*f)(void) = __atomic_exchange_n(&fx_pushed_then, (void (*)(void))0, __ATOMIC_SEQ_CST);
    if (f) f();
}
void rx_nvn_submit_q(const uint64_t *h, int n, uint64_t queue) { (void)queue; rx_nvn_submit(h, n); }
uint64_t rx_nvn_pushed(void) { return __atomic_load_n(&fx_pushed, __ATOMIC_ACQUIRE); }
volatile LONG fx_replayed_locked;   /* (asked while resolve_lock was held: a case of one thread wants none) */
uint64_t rx_nvn_replayed(void) {
    if (fx_watched && TryAcquireSRWLockExclusive(fx_watched)) ReleaseSRWLockExclusive(fx_watched);
    else if (fx_watched) __atomic_add_fetch(&fx_replayed_locked, 1, __ATOMIC_SEQ_CST);
    return fx_replayed;
}
void (*fx_away)(void);   /* (a case's, once: another thread's submit, between a submission's resolve and its push) */
static int hos_vcore_away(void) {   /* (two threads' submits may come here at once) */
    void (*f)(void) = __atomic_exchange_n(&fx_away, (void (*)(void))0, __ATOMIC_SEQ_CST);
    if (f) f();
    return 0;
}
static void hos_vcore_back(void) {}
void hos_renderer_wait(void) {}

/* ---- the pool: malloc'd blocks of their class's size, each in a ledger; a block given back must be one the pool gave, by
   its own class. Frees counted (not freed: a block a broken build lets go early stays readable) ---- */
#define POOL_MIN 6
#define POOL_MAX 26
int fx_frees;
static volatile LONG64 seg_bytes, seg_count;
static int pool_off(void) { return 0; }
static unsigned pool_class(size_t n) {
    unsigned c = POOL_MIN;
    while (c <= POOL_MAX && ((size_t)1 << c) < n) c++;
    return c;
}
static struct { void *b; unsigned cls; } fx_ledger[4096];
static volatile LONG fx_nledger;
static void *pool_get(size_t n, unsigned *cls, const char *what) {
    (void)what;
    *cls = pool_class(n);
    const size_t bytes = *cls > POOL_MAX ? n : (size_t)1 << *cls;
    void *b = malloc(bytes);
    if (b) memset(b, 0xa5, bytes);   /* (no byte a check wants by chance: a field left unwritten reads as 0xa5..) */
    const LONG i = __atomic_fetch_add(&fx_nledger, 1, __ATOMIC_SEQ_CST);
    if (!b || i >= 4096) exit(4);
    fx_ledger[i].b = b, fx_ledger[i].cls = *cls;
    return b;
}
void *fx_last_put;
static void pool_put(void *b, unsigned cls) {
    const LONG n = __atomic_load_n(&fx_nledger, __ATOMIC_SEQ_CST);
    LONG i = 0;
    while (i < n && fx_ledger[i].b != b) i++;
    if (i == n || fx_ledger[i].cls != cls) {
        printf("FAIL: own pool: block %p given back as class %u, the pool gave it as %s %u\n", b, cls, i == n ? "no block, class" : "class",
               i == n ? 0u : fx_ledger[i].cls);
        exit(1);
    }
    fx_last_put = b;
    fx_frees++;
}
static uint64_t held_count(void);   /* (the held submits come after the copies in this file) */
#include "cut/nvn_own_types.inc"
static cmd_rec host_rec;
void (*fx_host_then)(void);   /* (a case's, once: another thread's at the next cmd_host, inline_recording's between its check and its copy) */
static cmd_rec *cmd_host(nvn_cmd *o) {
    (void)o;
    void (*f)(void) = __atomic_exchange_n(&fx_host_then, (void (*)(void))0, __ATOMIC_SEQ_CST);
    if (f) f();
    return &host_rec;
}
static SRWLOCK cmd_lock = SRWLOCK_INIT;   /* (recording_lists': the one command buffer, slot 1) */
static uint32_t cmd_next = 2;
static cmd_rec *cmd_slot(uint32_t s) { return s == 1 ? &host_rec : NULL; }
static void check_handle(uint64_t h);
static int nwatch_handles;
static void watch_handle_called(Ctx *c, uint64_t h, const char *how) {}
static void watch_draw(Ctx *c, int count) {}
#define G64(p) (*(uint64_t *)(fx_mem + (p)))
static int hos_mem_region(uint64_t a, uint64_t n) { return hos_guest_range(a, n) != NULL; }
static void hos_ctx_stack(Ctx *c, uint64_t *lo, uint64_t *len) { *lo = 0, *len = WINDOW; }
#include "cut/nvn_own_host.inc"
static void check_handle(uint64_t h) {
    if (((const copy_prefix *)(uintptr_t)h - 1)->magic != COPY_MAGIC) die("command handle %#llx is not a live recording", (unsigned long long)h);
}

/* ---- for the replay's side ---- */
void fx_open(void) {
    fx_mem = (uint8_t *)calloc(1, WINDOW);
    if (!fx_mem) exit(4);
    fx_watched = &resolve_lock;
}
void fx_bufs(uint64_t k) {   /* (the game rewrites its buffer array alone: the ranges of fx_arrays(k), the handles kept) */
    NVNbufferRange *r = (NVNbufferRange *)(fx_mem + BUFS_G);
    r[0].address = 0x10000 * k, r[0].size = 0x40 * k, r[1].address = 0x10000 * k + 0x100, r[1].size = 0x80 * k;
}
nvn_prog *fx_prog(void) { return (nvn_prog *)(fx_mem + PROG_G); }
void fx_arrays(uint64_t k) {   /* (the game fills its arrays: two handles and two ranges, of the value k) */
    uint64_t *t = (uint64_t *)(fx_mem + TEX_G);
    NVNbufferRange *r = (NVNbufferRange *)(fx_mem + BUFS_G);
    t[0] = 0x100 * k + 1, t[1] = 0x100 * k + 2;
    r[0].address = 0x10000 * k, r[0].size = 0x40 * k, r[1].address = 0x10000 * k + 0x100, r[1].size = 0x80 * k;
}
static uint64_t fx_end(nvn_cmd *o) {   /* (EndRecording's END and copy; the live set and control memory are not the case's) */
    put_hdr(cmd_alloc(o, 8), NOP_END, 8);
    o->hw_used -= 8;
    o->recording = 0;
    return (uint64_t)(uintptr_t)flatten(host_rec.seg, (size_t)(host_rec.cur - host_rec.seg), NULL, 0);
}
/* (HOS_NVN_REC_HANDOVER) EndRecording's END and take: the recording handed over as its handle, or copied (recording_copy) */
static uint64_t fx_end_taken(nvn_cmd *o) {
    put_hdr(cmd_alloc(o, 8), NOP_END, 8);
    o->hw_used -= 8;
    o->recording = 0;
    return (uint64_t)(uintptr_t)recording_copy(&host_rec);
}
/* A recording of the game's deferred binds (fx_recording's two records, again and again) of at least `bytes` bytes, after a
   program bind when prog; *seg and *cap: its segment and the block's size right before its end, *n its bytes, BEGIN to END,
   *calls the deferred binds recorded. Its records copied to `snap` (the bytes a copy would carry) */
uint64_t fx_big(size_t bytes, int prog, uint8_t **seg, size_t *cap, size_t *n, int *calls, uint8_t *snap, size_t snap_cap) {
    Ctx c;
    memset(&c, 0, sizeof c);
    nvn_cmd *o = (nvn_cmd *)(fx_mem + CMD_G);
    c.x[0] = CMD_G;
    n_nvnCommandBufferBeginRecording(&c, NULL);
    if (prog) {
        c.x[1] = PROG_G, c.x[2] = 0x1f;
        n_nvnCommandBufferBindProgram(&c, NULL);
    }
    *calls = 0;
    while ((size_t)(host_rec.cur - host_rec.seg) + 8 < bytes) {
        c.x[1] = 1, c.x[2] = 0, c.x[3] = 2, c.x[4] = TEX_G;
        n_nvnCommandBufferBindSeparateTexturesDeferred(&c, NULL);
        c.x[4] = BUFS_G;
        n_nvnCommandBufferBindUniformBuffersDeferred(&c, NULL);
        *calls += 2;
    }
    put_hdr(cmd_alloc(o, 8), NOP_END, 8);
    o->hw_used -= 8;
    o->recording = 0;
    *seg = host_rec.seg, *cap = seg_cap(&host_rec), *n = (size_t)(host_rec.cur - host_rec.seg);
    if (*n <= snap_cap) memcpy(snap, host_rec.seg, *n);
    return (uint64_t)(uintptr_t)recording_copy(&host_rec);
}
/* A recording that binds k programs of distinct serials (0x101 on), then one padding record that fills its first block to 40
   bytes short of its end, so its END leaves *left bytes, fewer than its serials need (8 each); the rest as fx_big's */
uint64_t fx_tail(int k, uint8_t **seg, size_t *cap, size_t *n, size_t *left, uint8_t *snap, size_t snap_cap) {
    Ctx c;
    memset(&c, 0, sizeof c);
    nvn_cmd *o = (nvn_cmd *)(fx_mem + CMD_G);
    nvn_prog *p = fx_prog();
    c.x[0] = CMD_G;
    n_nvnCommandBufferBeginRecording(&c, NULL);
    for (int i = 0; i < k; i++) {
        p->serial = 0x101 + (uint64_t)i;
        c.x[1] = PROG_G, c.x[2] = 0x1f;
        n_nvnCommandBufferBindProgram(&c, NULL);
    }
    const uint32_t pad = (uint32_t)(((size_t)(host_rec.end - host_rec.cur) - 40) & ~(size_t)7);
    put_hdr(cmd_alloc(o, pad), NOP_BIND_STATE, pad);   /* (its payload is never read: nothing replays this recording) */
    put_hdr(cmd_alloc(o, 8), NOP_END, 8);
    o->hw_used -= 8;
    o->recording = 0;
    *seg = host_rec.seg, *cap = seg_cap(&host_rec), *n = (size_t)(host_rec.cur - host_rec.seg);
    *left = (size_t)(host_rec.end - host_rec.cur);
    if (*n <= snap_cap) memcpy(snap, host_rec.seg, *n);
    return (uint64_t)(uintptr_t)recording_copy(&host_rec);
}
size_t fx_prefix(void) { return sizeof(copy_prefix); }
uint8_t *fx_seg(size_t *cap) { *cap = host_rec.seg ? seg_cap(&host_rec) : 0; return host_rec.seg; }
size_t fx_handle_bytes(uint64_t h) { return (size_t)((const copy_prefix *)(uintptr_t)h - 1)->bytes - sizeof(copy_prefix); }
unsigned fx_handle_progs(uint64_t h, uint64_t *first) {
    const copy_prefix *p = (const copy_prefix *)(uintptr_t)h - 1;
    *first = p->nprogs ? copy_progs(p)[0] : 0;
    return p->nprogs;
}
uint64_t fx_handle_serial(uint64_t h, unsigned i) { return copy_progs((const copy_prefix *)(uintptr_t)h - 1)[i]; }
int fx_handle_class(uint64_t h) { return (int)((const copy_prefix *)(uintptr_t)h - 1)->cls; }
int fx_handle_inline_node(uint64_t h) { return (((const copy_prefix *)(uintptr_t)h - 1)->pad & 1) != 0; }
int fx_release_end_like(uint64_t h) {   /* (EndRecording's production rec_node allocation, then AddControlMemory release) */
    rec_node *n = recording_node_alloc((uint8_t *)(uintptr_t)h);
    const int was_inline = (n->marked & 2) != 0;
    n->ctl = CTL_G, n->copy = (uint8_t *)(uintptr_t)h, n->hidx = 0;
    AcquireSRWLockExclusive(&copy_lock);
    if (!rec_buckets) rec_buckets = (rec_node **)calloc(REC_BUCKETS, sizeof *rec_buckets);
    if (!rec_buckets) exit(4);
    const unsigned b = rec_bucket(CTL_G);
    n->next = rec_buckets[b], rec_buckets[b] = n;
    rec_nonempty[b >> 6] |= 1ull << (b & 63);
    ncopies++;
    live_handle_add(h);
    ReleaseSRWLockExclusive(&copy_lock);
    release_copies(CTL_G, CTL_G + 64);
    return was_inline;
}
uint64_t fx_recording(void) {   /* (the game's: deferred texture binds of stage 1 and deferred uniform buffers of stage 1, two each) */
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = CMD_G;
    n_nvnCommandBufferBeginRecording(&c, NULL);
    c.x[1] = 1, c.x[2] = 0, c.x[3] = 2, c.x[4] = TEX_G;
    n_nvnCommandBufferBindSeparateTexturesDeferred(&c, NULL);
    c.x[4] = BUFS_G;
    n_nvnCommandBufferBindUniformBuffersDeferred(&c, NULL);
    return fx_end((nvn_cmd *)(fx_mem + CMD_G));
}
uint64_t fx_small_taken(void) {   /* (fx_recording's, taken as EndRecording takes it) */
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = CMD_G;
    n_nvnCommandBufferBeginRecording(&c, NULL);
    c.x[1] = 1, c.x[2] = 0, c.x[3] = 2, c.x[4] = TEX_G;
    n_nvnCommandBufferBindSeparateTexturesDeferred(&c, NULL);
    return fx_end_taken((nvn_cmd *)(fx_mem + CMD_G));
}
void fx_present(void) { const uint64_t none = 0; rx_nvn_submit(&none, 0); }
uint64_t fx_inline_hw(void) {   /* (a recording with a program bind, called by another: what the call adds to GetCommandMemoryUsed) */
    Ctx c;
    memset(&c, 0, sizeof c);
    nvn_cmd *o = (nvn_cmd *)(fx_mem + CMD_G);
    c.x[0] = CMD_G;
    n_nvnCommandBufferBeginRecording(&c, NULL);
    c.x[1] = PROG_G, c.x[2] = 0x1f;
    n_nvnCommandBufferBindProgram(&c, NULL);
    const uint64_t called = fx_end(o);
    c.x[1] = c.x[2] = 0;
    n_nvnCommandBufferBeginRecording(&c, NULL);
    const uint64_t hw0 = o->hw_used;
    inline_recording(o, called);
    return o->hw_used - hw0;
}
/* One marked draw of each kind, then an ordinary draw of the same kind. Replay the caller's recording. */
const uint8_t *fx_draws(int copy, uint64_t *direct, uint64_t *inlined, uint64_t first, uint64_t second) {
    Ctx c = {0};
    nvn_cmd *o = (nvn_cmd *)(fx_mem + CMD_G);
    c.x[0] = CMD_G, c.x[29] = 0x9000;
    n_nvnCommandBufferBeginRecording(&c, NULL);
    uint64_t start = o->hw_used;
    c.x[1] = NVN_DRAW_PRIMITIVE_TRIANGLES, c.x[2] = 0, c.x[3] = 6;
    hos_nvn_pause_body_before(c.x[29], first);
    n_nvnCommandBufferDrawArrays(&c, NULL);
    c.x[5] = 2;
    n_nvnCommandBufferDrawArraysInstanced(&c, NULL);
    c.x[2] = NVN_INDEX_TYPE_UNSIGNED_SHORT, c.x[4] = BUFS_G;
    G64(c.x[29]) = 0x9100;
    hos_nvn_pause_body_before(c.x[29], second);
    c.x[29] = 0x9100;   /* the picture returned, its caller flushes the batch */
    n_nvnCommandBufferDrawElements(&c, NULL);
    n_nvnCommandBufferDrawElementsBaseVertex(&c, NULL);
    *direct = o->hw_used - start;
    G64(LIST_G) = fx_end(o);
    n_nvnCommandBufferBeginRecording(&c, NULL);
    start = o->hw_used;
    c.x[1] = 1, c.x[2] = LIST_G;
    if (copy) n_nvnCommandBufferCopyCommands(&c, NULL);
    else n_nvnCommandBufferCallCommands(&c, NULL);
    *inlined = o->hw_used - start;
    return (const uint8_t *)(uintptr_t)fx_end(o);
}
const uint8_t *fx_pause_stack(uint64_t page) {
    Ctx c = {0};
    c.x[0] = CMD_G, c.x[1] = NVN_DRAW_PRIMITIVE_TRIANGLES, c.x[3] = 6, c.x[5] = 2;
    n_nvnCommandBufferBeginRecording(&c, NULL);
    hos_nvn_pause_body_before(0x9000, page);
    c.x[29] = 0x8800;   /* an unrelated stack on the same thread, without a path to the header */
    n_nvnCommandBufferDrawArrays(&c, NULL);
    c.x[29] = 0x9000;
    n_nvnCommandBufferDrawArrays(&c, NULL);   /* no stale marker left */
    hos_nvn_pause_body_before(c.x[29], page);
    c.x[3] = 0;
    n_nvnCommandBufferDrawArrays(&c, NULL);   /* no vertices, the next real draw still wants the marker */
    c.x[3] = 6;
    n_nvnCommandBufferDrawArraysInstanced(&c, NULL);
    return (const uint8_t *)(uintptr_t)fx_end((nvn_cmd *)(fx_mem + CMD_G));
}
void fx_submit(uint64_t h) {   /* (the game's nvnQueueSubmitCommands of one handle) */
    Ctx c;
    memset(&c, 0, sizeof c);
    memcpy(fx_mem + LIST_G, &h, 8);
    c.x[0] = QUEUE_G, c.x[1] = 1, c.x[2] = LIST_G;
    n_nvnQueueSubmitCommands(&c, NULL);
}
void fx_call(uint64_t h, void (*during)(void)) {   /* (the game's nvnCommandBufferCallCommands of one handle, in a new recording;
                                                      during: fx_host_then for the call) */
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = CMD_G;
    n_nvnCommandBufferBeginRecording(&c, NULL);
    fx_host_then = during;
    memcpy(fx_mem + LIST_G, &h, 8);
    c.x[1] = 1, c.x[2] = LIST_G;
    n_nvnCommandBufferCallCommands(&c, NULL);
}
void fx_submit_twice(uint64_t h) {   /* (one nvnQueueSubmitCommands naming the recording twice) */
    Ctx c;
    memset(&c, 0, sizeof c);
    const uint64_t l[2] = {h, h};
    memcpy(fx_mem + LIST_G, l, sizeof l);
    c.x[0] = QUEUE_G, c.x[1] = 2, c.x[2] = LIST_G;
    n_nvnQueueSubmitCommands(&c, NULL);
}
void fx_watch_mark(uint64_t h) { fx_cas_watch = &((copy_prefix *)(uintptr_t)h - 1)->queued; }
long fx_late_marks(void) { return __atomic_load_n(&fx_cas_late, __ATOMIC_SEQ_CST); }
long fx_replayed_in_lock(void) { return __atomic_load_n(&fx_replayed_locked, __ATOMIC_SEQ_CST); }
void fx_flush(void) { held_flush(); }
const uint64_t *fx_job(uint64_t i, int *n) { *n = i < fx_pushed ? fx_jobs[i].n : 0; return fx_jobs[i].h; }
void fx_free_dead(void) {
    AcquireSRWLockExclusive(&copy_lock);
    free_dead_copies(0);
    ReleaseSRWLockExclusive(&copy_lock);
}
uint64_t fx_token_now(void) { return SUBMIT_MARK | (uint64_t)submit_tokens; }   /* (the last submission's token) */
void fx_token_on(uint64_t h) { ((copy_prefix *)(uintptr_t)h - 1)->queued = fx_token_now(); }
uint64_t fx_mark(uint64_t h) { return ((const copy_prefix *)(uintptr_t)h - 1)->queued; }
uint64_t fx_mark_position(uint64_t h) { return mark_position(fx_mark(h)); }   /* (as a release's walk reads it) */
void fx_before_hold(void (*f)(void)) {   /* (f, once, right before the next take of held_lock: a submission's hold, a flush) */
    fx_take_then = f;
    __atomic_store_n(&fx_take_at, &held_lock, __ATOMIC_SEQ_CST);
}
void fx_release(uint64_t h) {   /* (EndRecording's entry of the recording at its control memory, then AddControlMemory over it) */
    AcquireSRWLockExclusive(&copy_lock);
    if (!rec_buckets) rec_buckets = (rec_node **)calloc(REC_BUCKETS, sizeof *rec_buckets);
    rec_node *n = (rec_node *)calloc(1, sizeof *n);
    if (!rec_buckets || !n) exit(4);
    const unsigned b = rec_bucket(CTL_G);
    n->ctl = CTL_G, n->copy = (uint8_t *)(uintptr_t)h, n->next = rec_buckets[b], rec_buckets[b] = n;
    rec_nonempty[b >> 6] |= 1ull << (b & 63);
    ncopies++;
    live_handle_add(h);
    ReleaseSRWLockExclusive(&copy_lock);
    release_copies(CTL_G, CTL_G + 64);
}
int fx_slots_taken(void) {   /* (the reader slots taken now) */
    int n = 0;
    for (int k = 0; k < COPY_READERS; k++) n += __atomic_load_n(&copy_readers[k].used, __ATOMIC_SEQ_CST) != 0;
    return n;
}
void fx_slots_fill(int on) {   /* (every slot taken, or none: a case's, with no reader running) */
    for (int k = 0; k < COPY_READERS; k++) __atomic_store_n(&copy_readers[k].used, on, __ATOMIC_SEQ_CST);
}
long fx_readers_over(void) { return __atomic_load_n(&copy_readers_over, __ATOMIC_SEQ_CST); }
static long fx_readers_counted(void) { return fx_readers_over(); }
size_t fx_live_copies(void) { return ncopies; }   /* (the live set's count, as release_copies keeps it) */
void fx_pause_next_read(void) { fx_pause_here = 1; }
int fx_paused_now(void) { return __atomic_load_n(&fx_paused, __ATOMIC_SEQ_CST); }
void fx_go_on(void) { __atomic_store_n(&fx_go, 1, __ATOMIC_SEQ_CST); }
long fx_lock_waits(void) { return __atomic_load_n(&fx_waits, __ATOMIC_SEQ_CST); }
int fx_live(uint64_t h) { return ((const copy_prefix *)(uintptr_t)h - 1)->magic == COPY_MAGIC; }
const uint8_t *fx_bind_program(uint64_t *hw, int null_prog) {   /* (the game's nvnCommandBufferBindProgram: the record, its size) */
    Ctx c;
    memset(&c, 0, sizeof c);
    nvn_cmd *o = (nvn_cmd *)(fx_mem + CMD_G);
    const size_t at = host_rec.seg ? (size_t)(host_rec.cur - host_rec.seg) : 0;
    const uint64_t hw0 = o->hw_used;
    const uint8_t *cur0 = host_rec.cur;
    c.x[0] = CMD_G, c.x[1] = null_prog ? 0 : PROG_G, c.x[2] = 0x1f;
    n_nvnCommandBufferBindProgram(&c, NULL);
    *hw = o->hw_used - hw0;
    if (host_rec.cur == cur0) return NULL;   /* (nothing recorded: not the bytes at the cursor, an older record's maybe) */
    return host_rec.seg + at;
}

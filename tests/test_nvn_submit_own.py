"""A submission replays what was bound at its own submit, game-free: a recording submitted again while an earlier submission
of it still waits for the replay, and a program the game sets again after its bind.

Two pieces of the real source, linked into one program: host/nvn_native.c's submit (nvnQueueSubmitCommands, resolve_deferred,
submit_handle, submitted, the held submits, flatten, the dead copies' list and release_copies), the recording (BeginRecording, the deferred
texture and uniform buffer binds as the build records them, short records, nvnCommandBufferBindProgram, inline_recording)
with the command buffer's allocator, compiled as C (--cc); gpu/vk/vk_replay.cpp's NOP_BIND_PROGRAM and NOP_BIND_TEX cases (with
payload and handles_unchanged), compiled as C++ (--cxx). The back end is the fixture's: a submit is queued, and the
fixture replays the queue when a case says, as the render thread does behind the game. Cases, one child process each:

  - resubmit: a recording with deferred texture and buffer binds is submitted, the game rewrites the arrays, and submits the
    same recording again before the replay reached the first submission. Each submission must replay its own submit's
    handles and ranges; the copy made for the second is let go once the replay passed it, not before, and the game's
    recording stays. No submit asks how far the replay is (rx_nvn_replayed) while it holds resolve_lock: the back end may
    wait for a present's mutex there. HOS_NVN_DEFER_COPY=0 (the old path, rewritten in place) must fail: the first submission replays the
    second's handles. Both log the "submitted again" line.
  - held: the same with HOS_NVN_HOLD=1 (the submits held until a flush); HOS_NVN_DEFER_COPY=0 must fail too.
  - held-late: held, and another push (a present) comes before the flush: the copy is let go only once the replay passed the
    submission that names it, which the flush pushed after the present.
  - held-settle: held; after a flush the replay finished, the arrays change once, and each frame submits another recording
    before this one, then flushes: the recording is resolved in place (its own flush is gone and replayed), not copied in every
    frame because something else is held at its submit.
  - held-behind: held; the recording's flush replayed, another flush pushed and not replayed yet, then the arrays change and
    the recording is submitted again: in place (its own flush was replayed), not a copy because the last flush waits.
  - held-release: held; the flush does not write the game's recording (the game may have released it since its submit): its
    prefix is zeroed after the submit, so a flush that raised its mark would write it.
  - concurrent: another thread submits the recording, its arrays rewritten, between a submission's resolve and its push (the
    fixture's hos_vcore_away, which the submit calls between the two): the other replays a copy with its own binds, pushed
    first, and the recording keeps the first's; its mark is the first's, so a third submit with new arrays while the first
    waits gets a copy too. That copy's submission lets the other's copy go, which the replay passed by then (not only at
    AddControlMemory or the sweep). HOS_NVN_DEFER_COPY=0 must fail: the other rewrites the recording in place.
  - concurrent-same: the same with the arrays unchanged: the other still replays a copy (the first holds the recording, and
    marked by the other, whose push came first, its mark would be passed while the first waits).
  - concurrent-write: two threads. One submit resolves the recording in place (the replay passed its last submission, the
    arrays changed) and stops inside that write, between the texture and the buffer binds (the fixture's guest read). Another
    thread's submit of the recording must wait for it (resolve_lock), not compare or copy the half-written binds, and each
    replays its own.
  - release-held: held; the game releases the recording (AddControlMemory over its control memory) after its submit, and
    another push (a present) comes before the flush. The recording is let go once the replay passed its held submission,
    which the flush pushed after the present, not at what was pushed and held at the release.
  - release-submitting: the release comes from another thread between a submission's resolve and its push (the fixture's
    hos_vcore_away): the recording is let go once the replay passed that submission, not at once.
  - release-pushed: the release comes right after the push (the fixture's back end, after a push), the replay already past
    it, before the submit marks the recording: not let go then (the mark would land after the free), and let go at the next
    walk of the dead list once the mark settled, though the replay has not moved since.
  - unheld: HOS_NVN_DEFER_COPY=0, the arrays rewritten while the first submission waits: the second rewrites the recording in
    place without holding it, so after its push it does not read the recording's mark (counted by the fixture): a release once
    the replay passed both could have let it go, as on main, where the push is a submit's last access. Nor is the recording
    taken for a copy of its own: once the replay passed both, a walk of the dead list lets nothing go.
  - unheld-twice: HOS_NVN_DEFER_COPY=0, the arrays rewritten while the first submission waits, then one submission names the
    recording twice: the first rewrites it in place without holding it, the second then finds the arrays it has and holds it.
    The submission marks it at that second one, so no token stays on it (a released recording would be kept forever).
  - held-inplace: HOS_NVN_HOLD=1 and HOS_NVN_DEFER_COPY=0; the first submission is held, the arrays change, and the second
    rewrites the recording in place without its token; another thread's flush pushes the first between the second's resolve
    and its hold. The recording's mark, which a release reads with the pushes and the held count it read, must name the
    second's flush, not settle at the first: a release that read the pushes before the second flush and the held count after
    it would let the recording go once the replay passed the first.
  - held-inplace-token: the same, but the second comes between the first's resolve (its token on the recording) and its
    hold (the fixture runs it before the first takes held_lock), and a flush pushes it: it must not put its mark over the
    first's token, which then marks the recording with its own later flush.
  - twice: one submission names the recording twice; right after its push the replay passes it and the game releases the
    recording. The submission marks the recording at its first only: a second compare-and-swap of its mark, which then holds no
    token (counted by the fixture), could come after a walk of the dead list had let it go.
  - copied: a submission that replays a copy leaves the recording alone once copied: between the copy and the mark (the
    fixture's hos_vcore_away) the recording's block is used again and holds bytes that read as this submission's token, which
    a mark of the recording would overwrite (the game may release a recording while another thread submits it).
  - first: the game rewrites the arrays between the recording and its first submit: that submit's binds, with the switch on
    or off.
  - settle: a copy for the second submission; once the replay passed the first (the last that replays the recording itself),
    the third submit resolves the recording in place, no copy, and a fourth with the same arrays needs none either.
  - replayed, same (negative controls): the replay passed the first submission before the second, or the arrays did not
    change: no copy, no line, each submission its own binds, with the switch on or off.
  - program: a program is bound, the game sets the object's shaders again (a new serial and code), then the replay: the draw
    must use the program as it was at the bind, and the bind's size for GetCommandMemoryUsed stays the pointer record's.
    HOS_NVN_PROG_COPY=0 (the old path, the pointer alone) must fail.
  - program-same (negative control): nothing set again: the same program either way, no line.
  - program-released: the game sets the shaders again before the submission's replay, its release first (as
    nvnProgramSetShaders): the draw makes the old program's code again, so a present lets it go again, once, with a line; not
    while the queue's state has it bound (its next submission may draw with it, unbound again), and once a null bind let it
    go. In "program" (its release after the replay, as the game's would come) there is no such line, but the queue's state has
    the program bound at its release: that too is let go again once a null bind took it. The null bind is recorded through
    nvnCommandBufferBindProgram(nullptr).
  - program-queue: "program" on a game queue's state (qstates) rather than the replay's.
  - inline: a recording with a program bind called by another (CallCommands, CopyCommands): the call adds the bind's
    pointer record to GetCommandMemoryUsed, as the bind did, with the switch on or off.

Broken builds, one per change, each must fail its case: a recording another submission holds taken over
(concurrent-same); the submit's lock left out (concurrent-write); how far the replay is read under that lock (resubmit); a
game's recording let go at its release's after alone (release-held, release-submitting, release-pushed); a dead recording whose
mark had not settled looked at again only once the replay moves (release-pushed); a recording twice in a submission marked at
both (twice); a recording rewritten in place without its token marked, or let go as a copy (unheld); held and rewritten in place without
its token, not marked with its flush (held-inplace) or marked over another submission's token (held-inplace-token); an earlier
occurrence rewritten in place
without its token taken for the marked one (unheld-twice); the copies not let go at a submission that makes one (concurrent); the inlined bind charged its
whole record (inline); a first submit's binds not resolved (first); every handle's recording marked, a copy's too (settle); a copy's submission marking its recording (copied); a held mark read as outstanding while anything is held (held-settle) or as the last flush's (held-behind); the bind after a release not noted, let go while still
bound, or kept after a null bind (program-released); a program bound at its release not noted, or a null bind not recorded
(program); a program bound on a game queue's state not counted (program-queue). The present's call of release_rebound is checked in the source.

python -I -B tests/test_nvn_submit_own.py [--cc clang] [--cxx clang++]   (links with --cxx)
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from compiler_command import parse_compiler  # noqa: E402
from srccut import between, block  # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}", "--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

HOST = r'''#include <stdarg.h>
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
/* (a case's: a recording's mark. A compare-and-swap on it while it holds no token (SUBMIT_MARK, bit 62) is counted: a submission
   reading its recording again after its own mark settled it) */
const volatile uint64_t *fx_cas_watch;
volatile LONG fx_cas_late;
static void fx_cas_at(const volatile void *p) {
    if (p == (const volatile void *)fx_cas_watch && !(__atomic_load_n(fx_cas_watch, __ATOMIC_SEQ_CST) & (1ull << 62)))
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

/* ---- the pool: malloc'd blocks, frees counted (not freed: a block a broken build lets go early stays readable) ---- */
#define POOL_MAX 26
int fx_frees;
static volatile LONG64 seg_bytes, seg_count;
static int pool_off(void) { return 0; }
static unsigned pool_class(size_t n) { (void)n; return 0; }
static void *pool_get(size_t n, unsigned *cls, const char *what) {
    (void)what;
    *cls = 0;
    void *b = malloc(n);
    if (!b) exit(4);
    return b;
}
static void pool_put(void *b, unsigned cls) { (void)b, (void)cls; fx_frees++; }
static uint64_t held_count(void);   /* (the held submits come after the copies in this file) */
@TYPES@
static cmd_rec host_rec;
static cmd_rec *cmd_host(nvn_cmd *o) { (void)o; return &host_rec; }
static SRWLOCK cmd_lock = SRWLOCK_INIT;   /* (recording_lists': the one command buffer, slot 1) */
static uint32_t cmd_next = 2;
static cmd_rec *cmd_slot(uint32_t s) { return s == 1 ? &host_rec : NULL; }
@NVN@
static void check_handle(uint64_t h) {
    if (((const copy_prefix *)(uintptr_t)h - 1)->magic != COPY_MAGIC) die("command handle %#llx is not a live recording", (unsigned long long)h);
}

/* ---- for the replay's side ---- */
void fx_open(void) {
    fx_mem = (uint8_t *)calloc(1, WINDOW);
    if (!fx_mem) exit(4);
    fx_watched = &resolve_lock;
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
void fx_submit(uint64_t h) {   /* (the game's nvnQueueSubmitCommands of one handle) */
    Ctx c;
    memset(&c, 0, sizeof c);
    memcpy(fx_mem + LIST_G, &h, 8);
    c.x[0] = QUEUE_G, c.x[1] = 1, c.x[2] = LIST_G;
    n_nvnQueueSubmitCommands(&c, NULL);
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
    ncopies++;
    live_handle_add(h);
    ReleaseSRWLockExclusive(&copy_lock);
    release_copies(CTL_G, CTL_G + 64);
}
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
'''

REPLAY = r'''#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <chrono>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include "rx_nvn.h"
#include "longshot_env.h"

extern "C" {
void fx_open(void);
nvn_prog *fx_prog(void);
void fx_arrays(uint64_t k);
uint64_t fx_recording(void);
void fx_submit(uint64_t h);
void fx_flush(void);
const uint64_t *fx_job(uint64_t i, int *n);
void fx_free_dead(void);
int fx_live(uint64_t h);
const uint8_t *fx_bind_program(uint64_t *hw, int null_prog);
extern void (*fx_away)(void);
extern void (*fx_pushed_then)(void);
void fx_submit_twice(uint64_t h);
void fx_watch_mark(uint64_t h);
long fx_late_marks(void);
long fx_replayed_in_lock(void);
uint64_t fx_token_now(void);
void fx_token_on(uint64_t h);
uint64_t fx_mark(uint64_t h);
uint64_t fx_mark_position(uint64_t h);
void fx_before_hold(void (*f)(void));
void fx_release(uint64_t h);
void fx_pause_next_read(void);
int fx_paused_now(void);
void fx_go_on(void);
long fx_lock_waits(void);
void fx_yield(void) { std::this_thread::yield(); }
void fx_present(void);
uint64_t fx_inline_hw(void);
extern uint64_t fx_pushed, fx_replayed;
extern int fx_frees;
}

constexpr int kNvnStages = 8;
static void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::printf("log: ");
    std::vprintf(fmt, ap);
    std::printf("\n");
    va_end(ap);
}
static void log_stage_bind(uint32_t op, int stage) { (void)op, (void)stage; }
static std::mutex replay_mu;
static int fx_erased;   // (program_released's: the program codes let go)
static uint64_t fx_erased_serial;
static void program_released(const nvn_prog *p) { fx_erased++, fx_erased_serial = p->serial; }
struct KeptDropped {   // (HOS_NVN_PROG_KEEP's kept code: tests/test_nvn_program_keep.py)
    size_t programs = 0, bytes = 0, now = 0;
};
static KeptDropped program_kept_drop(bool (*)(uint64_t)) { return {}; }
struct State {
    nvn_prog prog{};
    bool has_prog = false;
    uint64_t bind_gen = 0;
    uint64_t tex[kNvnStages][128]{}, samp[kNvnStages][128]{}, img[kNvnStages][32]{};
    uint64_t tex_gen[kNvnStages]{};
    NVNbufferRange bufs[2]{};   // (the fixture's: the deferred ranges as the replay found them in the record)
};
static State state;   // (the replay's: the default queue's state and the others')
static std::unordered_map<uint64_t, State> qstates;
@PAYLOAD@
@RELEASED@
@HANDLES@
static constexpr bool kReal = true;   // (apply_state<true>: the replay, not plan_run's walk ahead of it)
static void replay(const uint8_t *p, State &s) {
    for (;;) {
        nvn_op_hdr h;
        std::memcpy(&h, p, sizeof h);
        if (h.op == NOP_END) return;
        const uint8_t *a = p + 8;
        const uint32_t avail = h.size - 8;
        const uint32_t op = h.op;   // (apply_state's name for it)
        switch (h.op) {
        @PROGRAM@
        @TEX@
        case NOP_BIND_BUFS: {   // (the fixture's: the replay's own case needs its whole state; the ranges are what it reads)
            const auto b = payload<nvn_p_bind_bufs>(a, avail);
            std::memcpy(s.bufs, b.r, sizeof s.bufs);
            break;
        }
        default: break;
        }
        p += h.size;
    }
}
static int fails;
#define CHECK(x, ...) do { if (!(x)) { std::printf(__VA_ARGS__); std::printf("\n"); fails++; } } while (0)
static State replay_job(uint64_t i) {   // (the render thread reaches submission i)
    int n = 0;
    const uint64_t *h = fx_job(i, &n);
    State s;
    for (int k = 0; k < n; k++) replay(reinterpret_cast<const uint8_t *>(h[k]), s);
    fx_replayed = i + 1;
    return s;
}
static void own(const State &s, uint64_t k, const char *which) {   // (the handles and ranges of fx_arrays(k))
    CHECK(s.tex[1][0] == 0x100 * k + 1 && s.tex[1][1] == 0x100 * k + 2,
          "FAIL: own: %s replays texture handles %#llx %#llx, its submit's were %#llx %#llx", which,
          (unsigned long long)s.tex[1][0], (unsigned long long)s.tex[1][1], (unsigned long long)(0x100 * k + 1),
          (unsigned long long)(0x100 * k + 2));
    CHECK(s.bufs[0].address == 0x10000 * k && s.bufs[1].address == 0x10000 * k + 0x100 && s.bufs[0].size == 0x40 * k &&
          s.bufs[1].size == 0x80 * k,
          "FAIL: own: %s replays buffer ranges %#llx+%#llx %#llx+%#llx, its submit's were %#llx+%#llx %#llx+%#llx", which,
          (unsigned long long)s.bufs[0].address, (unsigned long long)s.bufs[0].size, (unsigned long long)s.bufs[1].address,
          (unsigned long long)s.bufs[1].size, (unsigned long long)(0x10000 * k), (unsigned long long)(0x40 * k),
          (unsigned long long)(0x10000 * k + 0x100), (unsigned long long)(0x80 * k));
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    const char *k = argv[1];
    fx_open();
    if (!std::strcmp(k, "resubmit") || !std::strcmp(k, "held") || !std::strcmp(k, "replayed") || !std::strcmp(k, "same")) {
        const bool held = !std::strcmp(k, "held"), between = !std::strcmp(k, "replayed"), same = !std::strcmp(k, "same");
        fx_arrays(1);
        const uint64_t r = fx_recording();
        fx_submit(r);
        if (between) {
            if (held) fx_flush();
            const State s0 = replay_job(0);
            own(s0, 1, "the first submission");
        }
        if (!same) fx_arrays(2);   // (the game fills the arrays for its next frame)
        fx_submit(r);
        if (held) fx_flush();
        CHECK(fx_pushed == 2, "FAIL: %llu submissions pushed, not 2", (unsigned long long)fx_pushed);
        if (!between) own(replay_job(0), 1, "the first submission");
        int n = 0;
        const uint64_t second = fx_job(1, &n)[0];
        const bool copied = second != r;
        const bool want_copy = !between && !same && env_on_or("HOS_NVN_DEFER_COPY", 1);
        CHECK(copied == want_copy, "FAIL: the second submission %s a copy of the recording", copied ? "replays" : "does not replay");
        if (copied) {   // (the copy goes once the replay passes the second submission, not before)
            fx_free_dead();
            CHECK(fx_frees == 0, "FAIL: the copy was let go before the replay passed its submission");
        }
        own(replay_job(1), same ? 1 : 2, "the second submission");
        fx_free_dead();
        CHECK(fx_frees == (copied ? 1 : 0), "FAIL: %d blocks let go after the replay, %d wanted", fx_frees, copied ? 1 : 0);
        CHECK(fx_live(r), "FAIL: the game's recording was let go");
        CHECK(fx_replayed_in_lock() == 0, "FAIL: own: a submit asked how far the replay is while it held resolve_lock (%ld times): "
              "the back end may wait for a present's mutex there", fx_replayed_in_lock());
        if (!fails) std::printf("PASS: %s: each submission replays its own submit's binds%s\n", k, copied ? " (the second from a copy, let go after it)" : "");
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "concurrent-write")) {   // (two threads: one resolves the recording in place, paused inside the write)
        static uint64_t r;
        static std::atomic<bool> other_done{false};
        fx_arrays(1);
        r = fx_recording();
        fx_submit(r);
        own(replay_job(0), 1, "the first submission");
        fx_arrays(2);   // (the replay passed it: the next submit resolves the recording in place)
        std::thread writer([] { fx_pause_next_read(); fx_submit(r); });
        for (int t = 0; t < 20000 && !fx_paused_now(); t++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK(fx_paused_now(), "FAIL: the writer's submit did not reach its resolve's buffer read");
        std::thread other([] { fx_submit(r); other_done = true; });
        for (int t = 0; t < 20000 && !other_done && !fx_lock_waits(); t++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK(!other_done, "FAIL: own: the other thread's submit read the recording's deferred binds while the first wrote them in "
              "place (its resolve stopped between the texture and the buffer binds)");
        CHECK(other_done || fx_lock_waits(), "FAIL: the other thread's submit neither waited nor finished");
        fx_go_on();
        writer.join();
        other.join();
        CHECK(fx_pushed == 3, "FAIL: %llu submissions pushed, not 3", (unsigned long long)fx_pushed);
        if (fails) return 1;
        for (uint64_t i = 1; i < 3; i++) own(replay_job(i), 2, "a submission of the two threads");
        if (!fails) std::printf("PASS: %s: a submit waits while another writes the recording's deferred binds\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "release-held") || !std::strcmp(k, "release-submitting")) {
        static uint64_t r;
        fx_arrays(1);
        r = fx_recording();
        if (!std::strcmp(k, "release-held")) {   // (HOS_NVN_HOLD=1)
            fx_submit(r);   // (held: its mark names the next flush)
            fx_release(r);   // (AddControlMemory over its control memory: after, what is pushed and held now)
            fx_present();   // (another thread's push before the flush: the held submission comes after it)
            fx_flush();
            CHECK(fx_pushed == 2, "FAIL: %llu submissions pushed, not 2", (unsigned long long)fx_pushed);
            replay_job(0);
            fx_free_dead();
            CHECK(fx_frees == 0, "FAIL: own: the released recording was let go once the replay passed the present, before its "
                  "held submission (the second)");
        } else {
            fx_away = [] { fx_release(r); fx_free_dead(); };   // (another thread's AddControlMemory, between resolve and push)
            fx_submit(r);
            CHECK(fx_pushed == 1, "FAIL: %llu submissions pushed, not 1", (unsigned long long)fx_pushed);
            CHECK(fx_frees == 0, "FAIL: own: the released recording was let go while a submission between its resolve and its "
                  "push names it");
            fx_free_dead();
            CHECK(fx_frees == 0, "FAIL: own: the released recording was let go before the replay passed its submission");
        }
        if (fails) return 1;
        own(replay_job(fx_pushed - 1), 1, "the recording's submission");
        fx_free_dead();
        CHECK(fx_frees == 1, "FAIL: %d blocks let go after the replay passed the recording's submission, 1 wanted", fx_frees);
        if (!fails) std::printf("PASS: %s: a released recording is let go once the replay passed its own submission\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "release-pushed")) {   // (released right after the push, the replay past it, before the submit marks)
        static uint64_t r;
        fx_arrays(1);
        r = fx_recording();
        fx_pushed_then = [] {   // (another thread: the replay passes the push, the game releases the recording, a walk)
            own(replay_job(0), 1, "the submission");
            fx_release(r);
            fx_free_dead();
        };
        fx_submit(r);
        CHECK(fx_pushed == 1, "FAIL: %llu submissions pushed, not 1", (unsigned long long)fx_pushed);
        CHECK(fx_frees == 0, "FAIL: own: the released recording was let go between its submission's push and its mark (the mark "
              "lands after the free)");
        if (fails) return 1;
        fx_free_dead();   // (the replay idle at that submission, its mark settled on it)
        CHECK(fx_frees == 1, "FAIL: own: the released recording stays after the replay passed its submission and its mark "
              "settled (%d let go, 1 wanted): the walk waits for the replay to move", fx_frees);
        if (!fails) std::printf("PASS: %s: a recording released before its mark is let go at the walk after it settled\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "unheld")) {   // (HOS_NVN_DEFER_COPY=0: rewritten in place while the first waits, not held)
        static uint64_t r;
        fx_arrays(1);
        r = fx_recording();
        fx_submit(r);
        fx_arrays(2);
        fx_pushed_then = [] { fx_watch_mark(r); };   // (from the second push on, an access to its mark that holds no token counts)
        fx_submit(r);
        CHECK(fx_pushed == 2, "FAIL: %llu submissions pushed, not 2", (unsigned long long)fx_pushed);
        int n = 0;
        CHECK(fx_job(1, &n)[0] == r, "FAIL: the second submission replays a copy, though HOS_NVN_DEFER_COPY=0");
        CHECK(fx_late_marks() == 0, "FAIL: own: the second submission read the recording's mark after its push though it did not "
              "hold it (%ld times): a release once the replay passed both could have let it go", fx_late_marks());
        replay_job(0);
        replay_job(1);
        fx_free_dead();   // (the replay passed both: a copy would go now, the game's recording must not)
        CHECK(fx_frees == 0, "FAIL: own: the game's recording, rewritten in place without its token, was let go as a copy once the "
              "replay passed it (%d let go)", fx_frees);
        if (!fails) std::printf("PASS: %s: a recording rewritten in place without its token is not read after the push, nor let go\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "held-inplace") || !std::strcmp(k, "held-inplace-token")) {   // (HOS_NVN_HOLD=1, HOS_NVN_DEFER_COPY=0)
        static uint64_t r;
        fx_arrays(1);
        r = fx_recording();
        if (!std::strcmp(k, "held-inplace")) {
            fx_submit(r);   // (held: its mark names the first flush)
            fx_arrays(2);
            fx_before_hold([] { fx_flush(); });   // (another thread's flush, between the second's resolve and its hold)
            fx_submit(r);   // (rewritten in place without the token, the first waiting; held for the second flush)
        } else {
            fx_before_hold([] {   // (between the first's resolve, its token on the recording, and its hold: another thread)
                fx_arrays(2);
                fx_submit(r);   // (rewritten in place without the token: the first holds it)
                fx_flush();
            });
            fx_submit(r);
        }
        CHECK(fx_pushed == 1, "FAIL: %llu submissions pushed, not 1", (unsigned long long)fx_pushed);
        CHECK(fx_mark_position(r) == ~0ull, "FAIL: own: the recording's mark settled at the first flush's pushes (%llu) while a "
              "submission of it is still held: a release that read the pushes before the next flush and the held count after it "
              "lets it go once the replay passes the first", (unsigned long long)fx_mark_position(r));
        if (fails) return 1;
        fx_flush();
        CHECK(fx_pushed == 2, "FAIL: %llu submissions pushed, not 2", (unsigned long long)fx_pushed);
        int n = 0;
        CHECK(fx_job(0, &n)[0] == r && fx_job(1, &n)[0] == r, "FAIL: a submission replays a copy, though HOS_NVN_DEFER_COPY=0");
        CHECK(fx_mark_position(r) == 2, "FAIL: own: the recording's mark is at %llu after the last flush, not its pushes (2)",
              (unsigned long long)fx_mark_position(r));
        if (!fails) std::printf("PASS: %s: a recording rewritten in place while held waits for the flush of its last submission\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "unheld-twice")) {   // (HOS_NVN_DEFER_COPY=0: twice in one submission, the first not held)
        fx_arrays(1);
        const uint64_t r = fx_recording();
        fx_submit(r);
        fx_arrays(2);
        fx_submit_twice(r);   // (the first rewrites it in place, not held; the second finds those arrays and holds it)
        CHECK(fx_pushed == 2, "FAIL: %llu submissions pushed, not 2", (unsigned long long)fx_pushed);
        CHECK(fx_mark(r) == 2, "FAIL: own: the recording's mark is %#llx after a submission that held it at its second "
              "occurrence, its push (2) wanted: a token left on it keeps the recording once released", (unsigned long long)fx_mark(r));
        if (!fails) std::printf("PASS: %s: the occurrence that holds the recording marks it\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "twice")) {   // (one submission names the recording twice; released right after the push)
        static uint64_t r;
        fx_arrays(1);
        r = fx_recording();
        fx_pushed_then = [] {   // (another thread: the replay passes the push, the game releases the recording)
            fx_watch_mark(r);
            own(replay_job(0), 1, "the submission");
            fx_release(r);
        };
        fx_submit_twice(r);
        CHECK(fx_pushed == 1, "FAIL: %llu submissions pushed, not 1", (unsigned long long)fx_pushed);
        CHECK(fx_late_marks() == 0, "FAIL: own: the submission read the recording's mark again after its first mark settled it "
              "(%ld times): released and passed by the replay, a walk of the dead list between the two would have let it go",
              fx_late_marks());
        CHECK(fx_mark(r) == 1, "FAIL: the recording's mark is %#llx, its push (1) wanted", (unsigned long long)fx_mark(r));
        fx_free_dead();
        CHECK(fx_frees == 1, "FAIL: %d blocks let go after the replay passed the submission, 1 wanted", fx_frees);
        if (!fails) std::printf("PASS: %s: a recording twice in a submission is marked once\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "copied")) {
        static uint64_t r;
        fx_arrays(1);
        r = fx_recording();
        fx_submit(r);
        fx_arrays(2);
        fx_away = [] { fx_token_on(r); };   // (the recording's block used again, between the copy and the mark)
        fx_submit(r);   // (a copy: the first waits)
        int n = 0;
        CHECK(fx_job(1, &n)[0] != r, "FAIL: the second submission does not replay a copy");
        CHECK(fx_mark(r) == fx_token_now(), "FAIL: own: the copy's submission wrote its recording after the copy (%#llx there, "
              "%#llx wanted)", (unsigned long long)fx_mark(r), (unsigned long long)fx_token_now());
        own(replay_job(0), 1, "the first submission");
        own(replay_job(1), 2, "the second submission");
        if (!fails) std::printf("PASS: %s: a copy's submission leaves its recording alone once copied\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "first")) {
        fx_arrays(1);
        const uint64_t r = fx_recording();
        fx_arrays(2);   // (rewritten before the first submit)
        fx_submit(r);
        own(replay_job(0), 2, "the first submission");
        if (!fails) std::printf("PASS: %s: the first submit's binds\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "settle")) {
        fx_arrays(1);
        const uint64_t r = fx_recording();
        fx_submit(r);   // (the recording itself)
        fx_arrays(2);
        fx_submit(r);   // (a copy: the first waits)
        own(replay_job(0), 1, "the first submission");
        fx_submit(r);   // (the replay passed the recording's own submission: in place; the copy's still waits)
        fx_submit(r);   // (the arrays as the recording has them now)
        int n = 0;
        CHECK(fx_job(1, &n)[0] != r, "FAIL: the second submission does not replay a copy");
        CHECK(fx_job(2, &n)[0] == r, "FAIL: own copy: the third submission replays a copy, though the replay passed every "
              "submission that replays the recording itself");
        CHECK(fx_job(3, &n)[0] == r, "FAIL: own copy: the fourth submission replays a copy, its arrays unchanged");
        for (uint64_t i = 1; i < 4; i++) own(replay_job(i), 2, "a later submission");
        CHECK(fx_live(r), "FAIL: the game's recording was let go");
        if (!fails) std::printf("PASS: %s: the recording is resolved in place again once its own submission was replayed\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "held-settle")) {   // (HOS_NVN_HOLD=1)
        fx_arrays(1);
        const uint64_t r = fx_recording();
        fx_submit(r);
        fx_flush();
        own(replay_job(0), 1, "the first submission");
        fx_arrays(2);
        const uint64_t other = fx_recording();
        for (uint64_t frame = 0; frame < 2; frame++) {   // (another recording held first, then this one, a flush, the replay)
            fx_submit(other);
            fx_submit(r);
            fx_flush();
            int n = 0;
            CHECK(fx_job(2 + 2 * frame, &n)[0] == r, "FAIL: own copy: frame %llu's submission replays a copy, though the replay "
                  "passed the recording's own flush", (unsigned long long)frame);
            for (uint64_t i = 1 + 2 * frame; i < 3 + 2 * frame; i++) own(replay_job(i), 2, "a later submission");
        }
        CHECK(fx_live(r), "FAIL: the game's recording was let go");
        if (!fails) std::printf("PASS: %s: a held recording is resolved in place once its flush was replayed\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "held-behind")) {   // (HOS_NVN_HOLD=1)
        fx_arrays(1);
        const uint64_t r = fx_recording();
        fx_submit(r);
        fx_flush();
        own(replay_job(0), 1, "the first submission");
        const uint64_t other = fx_recording();
        fx_submit(other);
        fx_flush();   // (another flush, not replayed yet)
        fx_arrays(2);
        fx_submit(r);
        fx_flush();
        int n = 0;
        CHECK(fx_job(2, &n)[0] == r, "FAIL: own copy: the recording's second submission replays a copy, though the replay "
              "passed its own flush (only a later one waits)");
        own(replay_job(1), 1, "the other recording's submission");
        own(replay_job(2), 2, "the second submission");
        if (!fails) std::printf("PASS: %s: a held recording is read against its own flush\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "held-late")) {   // (HOS_NVN_HOLD=1)
        fx_arrays(1);
        const uint64_t r = fx_recording();
        fx_submit(r);
        fx_arrays(2);
        fx_submit(r);   // (a copy: the first is held)
        fx_present();   // (another thread's push before the flush: the held ones come after it)
        fx_flush();
        CHECK(fx_pushed == 3, "FAIL: %llu submissions pushed, not 3", (unsigned long long)fx_pushed);
        int n = 0;
        CHECK(fx_job(2, &n)[0] != r, "FAIL: own: the second submission does not replay a copy");
        if (fails) return 1;
        for (uint64_t i = 0; i < 2; i++) {
            const State s = replay_job(i);
            if (i == 1) own(s, 1, "the first submission");
            fx_free_dead();
            CHECK(fx_frees == 0, "FAIL: own copy: let go when the replay had passed %llu submissions, its own is the third",
                  (unsigned long long)fx_replayed);
        }
        own(replay_job(2), 2, "the second submission");
        fx_free_dead();
        CHECK(fx_frees == 1, "FAIL: %d blocks let go after the replay, 1 wanted", fx_frees);
        if (!fails) std::printf("PASS: %s: the copy is let go after its own submission\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "held-release")) {   // (HOS_NVN_HOLD=1)
        fx_arrays(1);
        const uint64_t r = fx_recording();
        fx_submit(r);
        unsigned char *pre = reinterpret_cast<unsigned char *>(r) - 32, zero[32] = {};   // (copy_prefix, before the handle)
        std::memset(pre, 0, sizeof zero);   // (released and gone on since the submit: a mark raised by the flush would show)
        fx_flush();
        own(replay_job(0), 1, "the submission");
        CHECK(!std::memcmp(zero, pre, sizeof zero),
              "FAIL: own: the flush wrote the game's recording, which the game may have released since its submit");
        if (!fails) std::printf("PASS: %s: the flush leaves the game's recording alone\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "concurrent") || !std::strcmp(k, "concurrent-same")) {
        static bool same;
        static uint64_t r;
        same = !std::strcmp(k, "concurrent-same");
        fx_arrays(1);
        r = fx_recording();
        fx_away = [] {   // (another thread, between this submission's resolve and its push)
            if (!same) fx_arrays(2);
            fx_submit(r);
        };
        fx_submit(r);
        CHECK(fx_pushed == 2, "FAIL: %llu submissions pushed, not 2", (unsigned long long)fx_pushed);
        int n = 0;
        CHECK(fx_job(0, &n)[0] != r, "FAIL: own: the other thread's submission replays the recording, which the first holds "
              "from its resolve to its mark");
        CHECK(fx_job(1, &n)[0] == r, "FAIL: the first submission does not replay the recording");
        own(replay_job(0), same ? 1 : 2, "the other thread's submission");
        fx_arrays(3);
        fx_submit(r);   // (the first still waits: a copy; the other's copy, replayed, goes now)
        CHECK(fx_job(2, &n)[0] != r, "FAIL: own: the third submission replays the recording while the first waits");
        CHECK(fx_frees == 1, "FAIL: own copies: %d let go at the next submission that made one, 1 wanted (the replayed one)",
              fx_frees);
        own(replay_job(1), 1, "the first submission");
        own(replay_job(2), 3, "the third submission");
        fx_free_dead();
        CHECK(fx_frees == 2, "FAIL: %d blocks let go after the replay, 2 wanted", fx_frees);
        CHECK(fx_live(r), "FAIL: the game's recording was let go");
        if (!fails) std::printf("PASS: %s: a submission holds the recording from its resolve to its mark\n", k);
        return fails ? 1 : 0;
    }
    const bool on_queue = !std::strcmp(k, "program-queue");   // (the program case on a game queue's state, not the replay's)
    if (on_queue) k = "program";
    if (!std::strcmp(k, "program") || !std::strcmp(k, "program-same") || !std::strcmp(k, "program-released") ||
        !std::strcmp(k, "inline")) {
        const bool released = !std::strcmp(k, "program-released");
        nvn_prog *p = fx_prog();
        p->magic = 0x474f5250, p->nstage = 2, p->serial = 0x11, p->sd[0] = {0x7000, 0x8000}, p->sd[1] = {0x7100, 0x8100};
        if (!std::strcmp(k, "inline")) {
            const uint64_t hw = fx_inline_hw();
            CHECK(hw == 8 + sizeof(nvn_p_bind_program), "FAIL: own size: the called recording's program bind adds %llu bytes "
                  "to GetCommandMemoryUsed, %zu wanted (as at the bind)", (unsigned long long)hw, 8 + sizeof(nvn_p_bind_program));
            if (!fails) std::printf("PASS: %s: a called program bind counts as at the bind\n", k);
            return fails ? 1 : 0;
        }
        uint64_t hw = 0;
        const uint8_t *rec = fx_bind_program(&hw, 0);
        uint8_t stream[512];
        nvn_op_hdr hd;
        std::memcpy(&hd, rec, sizeof hd);
        CHECK(hd.op == NOP_BIND_PROGRAM && hd.size + 8 <= sizeof stream, "FAIL: the bind's record is op %u size %u", hd.op, hd.size);
        if (fails) return 1;
        std::memcpy(stream, rec, hd.size);
        const nvn_op_hdr end{NOP_END, 8};
        std::memcpy(stream + hd.size, &end, sizeof end);
        CHECK(hw == 8 + sizeof(nvn_p_bind_program), "FAIL: the bind counts %llu bytes of command memory, %zu wanted",
              (unsigned long long)hw, 8 + sizeof(nvn_p_bind_program));
        const nvn_prog old = *p;   // (set_shaders releases the old serial before it sets the new; the release runs in submit order)
        if (released) do_program_released(&old);   // (its job before this submission's replay)
        if (!std::strcmp(k, "program") || released)   // (nvnProgramSetShaders on the same object after the bind: new code, a new serial)
            p->serial = 0x12, p->sd[0] = {0x9000, 0xa000}, p->sd[1] = {0x9100, 0xa100};
        State &s = on_queue ? qstates[7] : state;   // (the program stays bound after the submission)
        replay(stream, s);
        CHECK(s.has_prog && s.prog.serial == 0x11 && s.prog.sd[0].data == 0x7000 && s.prog.sd[1].control == 0x8100,
              "FAIL: own program: the draw uses serial %#llx (code %#llx), the bind's was serial 0x11 (code 0x7000)",
              (unsigned long long)s.prog.serial, (unsigned long long)s.prog.sd[0].data);
        if (!std::strcmp(k, "program")) do_program_released(&old);   // (its job after the replay: the draw had its code)
        release_rebound();   // (a present, do_present under replay_mu: still the queue's program)
        CHECK(fx_erased == (released ? 1 : !std::strcmp(k, "program") ? 1 : 0),
              "FAIL: own program code: let go at a present while the queue's state still names it (%d releases)", fx_erased);
        uint8_t nobind[512];   // (the queue's next submission: nvnCommandBufferBindProgram(nullptr), recorded)
        uint64_t nb_hw = 0;
        const uint8_t *nb_rec = fx_bind_program(&nb_hw, 1);
        nvn_op_hdr nb{};
        if (nb_rec) std::memcpy(&nb, nb_rec, sizeof nb);
        CHECK(nb_rec && nb.op == NOP_BIND_PROGRAM && nb.size + 8 <= sizeof nobind, "FAIL: own program: the null bind "
              "(nvnCommandBufferBindProgram(nullptr)) recorded %s op %u size %u, not a bind", nb_rec ? "" : "nothing:", nb.op,
              nb.size);
        if (fails) return 1;
        std::memcpy(nobind, nb_rec, nb.size);
        std::memcpy(nobind + nb.size, &end, sizeof end);
        replay(nobind, s);
        CHECK(!s.has_prog, "FAIL: the null bind left a program bound");
        for (int present = 0; present < 2; present++) release_rebound();
        const int want = released || !std::strcmp(k, "program") ? 2 : 0;
        CHECK(fx_erased == want && (!want || fx_erased_serial == 0x11),
              "FAIL: own program code: %d releases (the last serial %#llx), %d wanted: %s", fx_erased,
              (unsigned long long)fx_erased_serial, want, released ? "serial 0x11's at its release, and once again at a present "
              "once the null bind let it go" : want ? "the game's release, and once again at a present once the null bind let it go "
              "(the queue's state had it bound at the release)" : "none");
        if (!fails) std::printf("PASS: %s: the draw uses the program as it was at its bind\n", k);
        return fails ? 1 : 0;
    }
    std::fprintf(stderr, "unknown case %s\n", k);
    return 2;
}
'''

# (case, environment, passes, a line its output must have, a line it must not)
CASES = [
    ("resubmit", {}, True, "submitted again", None),
    ("resubmit", {"HOS_NVN_DEFER_COPY": "0"}, False, "submitted again", None),
    ("held", {"HOS_NVN_HOLD": "1"}, True, "submitted again", None),
    ("held", {"HOS_NVN_HOLD": "1", "HOS_NVN_DEFER_COPY": "0"}, False, "submitted again", None),
    ("replayed", {}, True, None, "submitted again"),
    ("replayed", {"HOS_NVN_DEFER_COPY": "0"}, True, None, "submitted again"),
    ("same", {}, True, None, "submitted again"),
    ("same", {"HOS_NVN_DEFER_COPY": "0"}, True, None, "submitted again"),
    ("program", {}, True, None, "bound after its release"),
    ("program", {"HOS_NVN_PROG_COPY": "0"}, False, "FAIL: own program", None),
    ("program-same", {}, True, None, None),
    ("program-same", {"HOS_NVN_PROG_COPY": "0"}, True, None, None),
    ("program-released", {}, True, "bound after its release", None),
    ("program-queue", {}, True, None, "bound after its release"),
    ("settle", {}, True, "submitted again", None),
    ("copied", {}, True, "submitted again", None),
    ("first", {}, True, None, "submitted again"),
    ("first", {"HOS_NVN_DEFER_COPY": "0"}, True, None, "submitted again"),
    ("held-late", {"HOS_NVN_HOLD": "1"}, True, "submitted again", None),
    ("held-release", {"HOS_NVN_HOLD": "1"}, True, None, None),
    ("held-settle", {"HOS_NVN_HOLD": "1"}, True, None, "submitted again"),
    ("held-behind", {"HOS_NVN_HOLD": "1"}, True, None, "submitted again"),
    ("concurrent", {}, True, "submitted again", None),
    ("concurrent", {"HOS_NVN_DEFER_COPY": "0"}, False, "submitted again", None),
    ("concurrent-same", {}, True, "submitted again", None),
    ("concurrent-write", {}, True, None, None),
    ("release-held", {"HOS_NVN_HOLD": "1"}, True, None, None),
    ("release-submitting", {}, True, None, None),
    ("release-pushed", {}, True, None, None),
    ("twice", {}, True, None, None),
    ("unheld", {"HOS_NVN_DEFER_COPY": "0"}, True, "submitted again", None),
    ("unheld-twice", {"HOS_NVN_DEFER_COPY": "0"}, True, "submitted again", None),
    ("held-inplace", {"HOS_NVN_HOLD": "1", "HOS_NVN_DEFER_COPY": "0"}, True, "submitted again", None),
    ("held-inplace-token", {"HOS_NVN_HOLD": "1", "HOS_NVN_DEFER_COPY": "0"}, True, "submitted again", None),
    ("inline", {}, True, None, None),
    ("inline", {"HOS_NVN_PROG_COPY": "0"}, True, None, None),
]
SWITCHES = ("HOS_NVN_DEFER_COPY", "HOS_NVN_HOLD", "HOS_NVN_PROG_COPY")
# (the broken builds, one per change: an anchor of the cut sources, the host's or the replay's, what replaces it, and the cases
# that must fail on that build)
BROKEN = [
    ("if (o & SUBMIT_MARK) break;", "if (0) break;", ["concurrent-same"]),
    ("        AcquireSRWLockExclusive(&resolve_lock);\n        r = submit_resolve(h, tok, made, done, why, sizeof why);\n"
     "        ReleaseSRWLockExclusive(&resolve_lock);\n", "        r = submit_resolve(h, tok, made, done, why, sizeof why);\n",
     ["concurrent-write"]),
    ("if (done == ~0ull) return 0;", "if (done == ~0ull) done = rx_nvn_replayed();", ["resubmit"]),
    ("const uint64_t at = mark > dead[i].after ? mark : dead[i].after;", "const uint64_t at = dead[i].after;",
     ["release-held", "release-submitting", "release-pushed"]),
    ("const uint64_t again = at == ~0ull ? done : at;", "const uint64_t again = at == ~0ull ? done + 1 : at;", ["release-pushed"]),
    ("if (!first) continue;", "(void)first;", ["twice"]),
    ("first &= made[j] || own[j] != own[i];", "first &= made[j] == 1 || own[j] != own[i];", ["unheld-twice"]),
    ("        *made = 2;\n", "", ["unheld"]),
    ("any |= made[i] == 1;\n    if (!any) return;\n    AcquireSRWLockExclusive(&copy_lock);\n    free_dead_copies(1);\n"
     "    for (int i = 0; i < n; i++)\n        if (made[i] == 1) dead_copy_add",
     "any |= made[i];\n    if (!any) return;\n    AcquireSRWLockExclusive(&copy_lock);\n    free_dead_copies(1);\n"
     "    for (int i = 0; i < n; i++)\n        if (made[i]) dead_copy_add", ["unheld"]),
    ("        if (made[i] == 1) continue;   /* (a copy's: its recording is not read again after the push) */\n"
     "        volatile uint64_t *q = &((copy_prefix *)(uintptr_t)own[i] - 1)->queued;\n        if (made[i]) {",
     "        volatile uint64_t *q = &((copy_prefix *)(uintptr_t)own[i] - 1)->queued;\n        if (0) {", ["copied", "unheld"]),
    ("            for (uint64_t o = __atomic_load_n(q, __ATOMIC_ACQUIRE); !(o & SUBMIT_MARK) && o != to;)\n"
     "                if (__atomic_compare_exchange_n(q, &o, to, 0, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) break;\n", "",
     ["held-inplace"]),
    ("!(o & SUBMIT_MARK) && o != to;)", "o != to;)", ["held-inplace-token"]),
    ("    free_dead_copies(1);\n", "", ["concurrent"]),
    ("if (hd.op == NOP_BIND_PROGRAM) hw -=", "if (0) hw -=", ["inline"]),
    ("const int same = queued && !resolve_deferred(p, 0);", "const int same = !queued || !resolve_deferred(p, 0);", ["first"]),
    ("        if (made[i] == 1) continue;   /* (a copy's: its recording is not read again after the push) */\n",
     "        __atomic_store_n(&((copy_prefix *)(uintptr_t)own[i] - 1)->queued, to, __ATOMIC_RELEASE);\n        continue;\n",
     ["settle"]),
    ("return g < done ?", "return 0 ?", ["held-settle"]),
    ("const uint64_t at = done - g > HELD_RING ? done - HELD_RING : g;", "const uint64_t at = done - 1;", ["held-behind"]),
    ("note_rebound(at);", "(void)at;", ["program-released"]),
    ("if (bound_now(it->first)) ++it;", "if (0) ++it;", ["program-released"]),
    ("return s.has_prog && s.prog.serial == serial;", "return s.prog.serial == serial;", ["program-released"]),
    ("if (bound_now(p.serial)) rebound.emplace(p.serial, p);", "(void)0;", ["program"]),
    ("    for (const auto& kv : qstates)\n        if (names(kv.second)) return true;\n", "", ["program-queue"]),
    ("    nvn_cmd *o = CB(P(0));\n    if (copy_on && c->x[1]) {", "    nvn_cmd *o = CB(P(0));\n    if (!c->x[1]) return;\n"
     "    if (copy_on && c->x[1]) {", ["program"]),
]


def sources():
    nvn = (ROOT / "host" / "nvn_native.c").read_text(encoding="utf-8")
    vk = (ROOT / "gpu" / "vk" / "vk_replay.cpp").read_text(encoding="utf-8")
    types = "\n".join((between(nvn, "#define OP_RESERVE", "\n"),   # (cmd_rec, then PSEEN)
                       between(nvn, "typedef struct { uint64_t owner;", "\n#define CMD_CHUNK_BITS")))
    parts = [
        between(nvn, "#define NV(name)", "\n"),
        between(nvn, "#define NVN_OBJ_MIN", "\n"),
        block(nvn, "static void *gw(uint64_t a, uint64_t n) {"),
        between(nvn, "#define P(i) ", "#define BOOL(i)"),   # (P, PN, I, U32, U64)
        between(nvn, "#define CB(p) ", "\n"),
        # (the copies: their lock, prefix and the dead list; flatten; the held submits)
        # (the recordings by control memory, the live set, free_dead_copies, dead_copy_add, release_copies)
        between(nvn, "typedef struct rec_node", "/* Copies whose control memory the game reused"),
        block(nvn, "static void put_hdr("),
        block(nvn, "static void cmd_reserve_rec("),
        block(nvn, "static uint8_t *cmd_alloc("),
        block(nvn, "static void hw_fix("),
        block(nvn, "static uint8_t *flatten("),
        "static void check_handle(uint64_t h);",
        between(nvn, "typedef struct { int n; uint64_t h[64]", "NV(nvnQueueFenceSync)"),   # (the held submits)
        block(nvn, "NV(nvnCommandBufferBeginRecording) {"),
        block(nvn, "static void inline_recording(nvn_cmd *o, uint64_t h) {"),
        block(nvn, "static void *rec(nvn_cmd *o, uint32_t op, size_t payload) {"),
        between(nvn, "#define REC(o, OP, T)", "\n"),
        between(nvn, "#define RECN(o, OP, T, ARR, N)", "\n"),
        block(nvn, "NV(nvnCommandBufferBindProgram) {"),
        block(nvn, "static const void *bind_span(Ctx *c, int i, int n, size_t elem) {"),
        block(nvn, "static void bind_bufs_deferred(Ctx *c, int ssbo) {"),
        between(nvn, "NV(nvnCommandBufferBindUniformBuffersDeferred)", "\n"),
        block(nvn, "static void bind_handles("),
        block(nvn, "static const uint64_t *bind_array(Ctx *c) {"),
        between(nvn, "NV(nvnCommandBufferBindSeparateTexturesDeferred)", "\n"),
        between(nvn, "/* ---- submit ---- */", "/* ---- window ---- */"),   # (resolve_deferred to nvnQueueSubmitCommands)
    ]
    host = HOST.replace("@TYPES@", types).replace("@NVN@", "\n".join(parts))
    # (the present lets the programs go that binds named after their release: the source, as the behaviour is release_rebound's)
    present = block(vk, "void do_present(const nvn_tex* t, const int crop[4], uint64_t native_generation = 0) {")
    # (the plain block that takes replay_mu, its lines in this order at one indent: a condition, a line between, an #if fails)
    call = re.search(r"[;}][ \t]*(?://[^\n]*)?\n\s*\{\n(\s*)std::lock_guard lk\(replay_mu\);\n\1bench_frame\(presents\);"
                     r"\n\1SlowWatch slow\(\"present\"\);\n\1frame_submits\.clear\(\);\n\1release_rebound\(\);[^\n]*"
                     r"\n\1PROF\(PROF_PRESENT\);", present)
    # (the block at the function's own level: the braces open before it, comments and literals left out, are the function's;
    # the line before it, without its comment, ends a statement)
    code = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', "", present[:call.start() + 1] if call else "",
                  flags=re.S)
    open_ifs = 0   # (the #if blocks open at the call: none; "# if", spaces after the #, is one too)
    for line in present[:call.start()].splitlines() if call else []:
        d = re.match(r"\s*#\s*(\w+)", line)
        open_ifs += 1 if d and d.group(1).startswith("if") else -1 if d and d.group(1) == "endif" else 0
    if not call or open_ifs or code.count("{") - code.count("}") != 1 or code.rstrip()[-1:] not in (";", "}"):
        raise SystemExit("test_nvn_submit_own: do_present does not call release_rebound() under replay_mu: the plain block "
                         "'{ std::lock_guard lk(replay_mu); bench_frame(presents); SlowWatch slow(\"present\"); "
                         "frame_submits.clear(); release_rebound(); PROF(PROF_PRESENT);', a line each at one indent, after a "
                         "finished statement at the function's own level, in no #if")
    replay = (REPLAY.replace("@PAYLOAD@", between(vk, "[[gnu::noinline, gnu::cold]] void payload_short(", "int64_t st_barriers")
                                     + between(vk, "/// (longshot) A released program", "/// The state ops"))
              .replace("@RELEASED@", block(vk, "void do_program_released(const nvn_prog* p) {"))
              .replace("@HANDLES@", block(vk, "bool handles_unchanged("))
              .replace("@PROGRAM@", block(vk, "case NOP_BIND_PROGRAM: {"))
              .replace("@TEX@", block(vk, "case NOP_BIND_TEX: case NOP_BIND_SAMP: case NOP_BIND_IMG: {")))
    return host, replay


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--cc", default=os.environ.get("CC") or "clang")
    p.add_argument("--cxx", default=os.environ.get("CXX") or "clang++")
    a = p.parse_args()
    cc_, cxx = parse_compiler(a.cc), parse_compiler(a.cxx)
    host, replay = sources()
    inc = ["-I", str(ROOT / "gpu" / "render"), "-I", str(ROOT / "gpu" / "vk" / "compat")]
    if os.name != "nt":
        inc += ["-I", str(ROOT / "host" / "posix")]
    warn = ["-Wall", "-Wextra", "-Wno-unused-function", "-Wno-unused-parameter", "-Wno-unused-variable"]
    failed = []
    with tempfile.TemporaryDirectory(prefix="nvn-submit-own-") as tmp:
        t = Path(tmp)
        def cc(name, text):   # (.c or .cpp)
            (t / name).write_text(text, encoding="utf-8")
            lang = ["-x", "c++", "-std=c++20"] if name.endswith(".cpp") else ["-x", "c", "-std=gnu11", "-fno-strict-aliasing"]
            subprocess.run((cxx if name.endswith(".cpp") else cc_) + lang + ["-O1"] + warn + inc + ["-c", str(t / name), "-o",
                           str(t / (name + ".o"))], check=True)
            return t / (name + ".o")

        def link(name, objs):
            subprocess.run(cxx + [str(o) for o in objs] + ["-o", str(t / (name + ".exe"))]
                           + ([] if os.name == "nt" else ["-pthread"]), check=True)
            return t / (name + ".exe")

        host_o, replay_o = cc("host.c", host), cc("replay.cpp", replay)
        exes = {"host": link("host", [host_o, replay_o])}
        runs = [(c, e, p, n, v, "host") for c, e, p, n, v in CASES]
        case_env = {}   # (a broken build runs a case with its passing entry's switches: HOS_NVN_HOLD=1, HOS_NVN_DEFER_COPY=0)
        for c, e, p, _, _ in CASES:
            if p:
                case_env.setdefault(c, e)
        for i, (old, new, cases) in enumerate(BROKEN):
            if host.count(old) + replay.count(old) != 1:
                raise SystemExit("test_nvn_submit_own: a broken build's anchor is not in the cut sources once: %r" % old)
            name = "broken build %d (%s)" % (i + 1, old.strip()[:48])
            objs = ([cc("broken%d.c" % i, host.replace(old, new)), replay_o] if old in host
                    else [host_o, cc("broken%d.cpp" % i, replay.replace(old, new))])
            exes[name] = link("broken%d" % i, objs)
            runs += [(c, case_env[c], False, None, None, name) for c in cases]
        for case, env_set, passes, need, never, build in runs:
            env = {k: v for k, v in os.environ.items() if k not in SWITCHES}
            env.update(env_set)
            r = subprocess.run([str(exes[build]), case], env=env, capture_output=True, text=True, timeout=60)
            out = (r.stdout + r.stderr).strip()
            tag = case + "".join(" %s=%s" % kv for kv in env_set.items()) + ("" if build == "host" else " " + build)
            bad = []
            if passes and r.returncode:
                bad.append("failed (exit %d)" % r.returncode)
            if not passes and r.returncode != 1:
                bad.append("the broken path passed (exit %d): the case does not see it" % r.returncode)
            if not passes and "FAIL: own" not in out:
                bad.append("the broken path failed, but not on a submission's own binds")
            if need and need not in out:
                bad.append("no line with %r" % need)
            if never and never in out:
                bad.append("a line with %r" % never)
            if bad:
                failed.append(tag)
                print("FAIL: %s: %s\n%s" % (tag, "; ".join(bad), out))
            else:
                print("%s: %s" % (tag, "passes" if passes else "fails as it must") + ("" if passes else ": " + next(
                    (line for line in out.splitlines() if "FAIL: own" in line), "")))
    if failed:
        raise SystemExit("test_nvn_submit_own: FAILED %d of %d: %s" % (len(failed), len(runs), ", ".join(failed)))
    print("PASS: a submission replays the deferred binds and the programs of its own submit (%d cases)" % len(runs))


if __name__ == "__main__":
    main()

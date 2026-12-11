"""A program the game releases while a recording binds it keeps its code for that recording's draws, game-free (HOS_NVN_PROG_KEEP;
BeanBot's L3 on PR 3346: the bind's copy names the program's code by address, and the game may write that memory again after the
release).

Pieces of the real source, linked into one program: host/nvn_native.c's recording (BeginRecording, nvnCommandBufferBindProgram,
the deferred texture binds, inline_recording, EndRecording's recording_copy), the programs' serials a recording binds (rec_prog,
flatten's, recording_lists, nvn_program_bound), nvnProgramSetShaders (set_shaders: the old serial's release, then a new one), the submit (with
submit_handle's copies), the dead copies' list, the virtual pools' maps and nvn_gpu_snapshot, compiled as C (--cc);
gpu/vk/vk_shader.cpp's code by serial (read_stage_bytes, dump_stage_bytes, lower_stage, codes_of, the kept code,
program_released, program_keep, kept_control, program_kept_drop), gpu/vk/vk_bank.cpp's cs_layout and gpu/vk/vk_replay.cpp's
NOP_BIND_PROGRAM case, the programs bound after their release (release_rebound, which a present calls), do_program_released and
program_released_locked (the renderer's nvn_program_released), compiled as C++ (--cxx). The fixture's own: the lowering (a stage's
code is two tags, one from its code and one from its control section), the queue the replay takes in order (submits and program
releases, replayed when a case says: the render thread behind the game), a copy's death (AddControlMemory over its block),
hos_mem_copy_out (a copy of guest memory, failing over pages a case gave back, and trying a remap while it copies). Cases, one
child process each:

  - reuse: a recording binds the program; its command buffer records again; the game sets the program's shaders again (the old
    serial released) and writes other code and another control section where the old ones were; then it submits the recording.
    Its draw must use the old code and control section, read at the release, not what the memory holds at the replay; the kept
    code stays at a present while the recording lives, and goes at the first present after the replay passed the recording's
    last submission, the recording was let go and the queue's state binds another program. HOS_NVN_PROG_KEEP=0 (the old path)
    must fail: the draw reads the memory.
  - drawn: the recording is replayed and drawn once; the game writes the program's control section again (the console reads it
    at nvnProgramSetShaders, so the game may), then sets other shaders; the recording is submitted again: its draw uses the code
    the first draw made, not the control section read at the release.
  - copy: a recording with deferred texture binds is submitted, the program released and its memory written, another recording
    binding the new program submitted, the arrays changed and the first recording submitted again: that submission replays a
    copy (PR 3346), and another thread adds the recording's control memory again between that submit's copy and its push, so
    the recording is let go once the replay passed the first two (the queue's state then binds the new program). The copy binds
    the program too: counted before the copy is made (the program's count is the recording's and the copy's when flatten takes
    the copy's block), its draw uses the old code, and the code goes once the replay passed the copy's submission.
  - race: the replay reads the program's code for its first draw (no release yet, nothing kept), and the game's thread releases
    the program and writes its memory during that read: the draw uses the bytes read at the release.
  - torn: the recording is drawn once; the game writes the program's control section (it no longer reads as one) and releases
    it: the read at the release fails, and the draw after the release (the recording again) uses the code the first draw made.
  - partial: a program of two stages; a recording binds it (no draw); the game writes one stage's control section (it no longer
    reads as one), releases the program and writes both stages' memory again: the draw uses the other stage's code read at the
    release and has no code for the one that did not read (no read of its memory at the replay).
  - gone: the game gives the program's code pages back, then releases it (a recording binds it), then uses that memory again:
    the read at the release neither commits the pages nor reads zeros as code, and the draw has no code for the stage.
  - gone_zero: the same with pages that still read, zeros (Linux keeps the window mapped; a Vulkan import's pages stay committed
    on either system): the given-back pages (hos_pages_given_back) are not taken as code.
  - gone_during: the pages given back while the release's copy reads them (the first half copied, then zeros): not taken.
  - gone_remap: the pages given back before the release and mapped again as its copy of them (zeros) ends: not taken either (the
    look before the copy).
  - vmap: the program's code in a virtual pool, across two pages apart in guest memory: the read at the release copies it with
    the pool's mapping held (a remap tried during each copy cannot run), and a remap after the release changes nothing drawn.
  - collide: a queue's state binds the program; then a recording binds a program 65536 serials later and one 65536 serials
    earlier (the same slot), all let go; then the program is released: kept, and the queue's draw uses the old code.
  - shared: a live recording binds the program 65536 serials later (the same slot); the program, which no recording bound, is
    released: its code is not kept past the next present.
  - compute: a compute program, released after a recording bound it, its control section then written with another layout: the
    first dispatch after the release has the code and the buffer layout of the control section read at the release.
  - cs_order, cs_order_live: a dispatch lowers a compute program's code; its control section is then written with another
    layout and the program released. Its layout first asked between the release and the replay's turn for it (the
    release's bytes; cs_order), or before the release (a live read of the written section; cs_order_live), then after that
    turn: the layout is the control section of the code the dispatch runs.
  - evicted: the replay forgot the release (4096 releases since: PR 3346's rebound skips the bind); the draw after the release
    makes the code by serial from the kept bytes, and the present that lets the kept bytes go lets that code go too.
  - dump: with RX_VK_DUMP_STAGES (a directory in the check's own temporary one), the read at the release writes no file; the
    draw's lowering writes the stage's.
  - queue: a recording binds the program (no draw); the replay passes it, the queue's state has the program bound, and the
    recording is let go; then the game releases the program and writes its memory. A draw on the queue's state with no new bind
    after a present uses the old code: a program a recording bound once is kept at its release, and the kept code stays while a
    queue's state binds the program.
  - inline: a recording calls another that binds the program (CallCommands: inline_recording), and the called one is let go
    before the release, a present after it: the caller binds the program, its draw uses the old code.
  - unbound (negative control): a program no recording ever bound keeps nothing at its release, with the switch on or off.
  - abandoned (negative control): a recording binds the program and its command buffer begins again before the recording's end:
    nothing binds the program at its release, nothing kept past the next present.
  - rebound, rebegun: the command buffer binds the program, then ends that recording (its copy let go) or begins again, and
    binds the program again before its release: the draw after it uses the old code (rec_prog lists a serial once a
    recording, the bind again listed for the new one).
  - midrec: the game releases the program while the recording that binds it is still being made, and a present comes before
    the recording's end: the draw after it uses the old code (the recordings being made are looked at, not only the counts).
  - deferred: a walk lets 300 copies of the program's recordings go at once (more than copy_unlock_let_go's stack takes:
    the list itself), all counted down (1); then the game releases the program after another recording's copy was let go,
    between the walk's unlock and the copy's count down (copy_unlock_let_go, every walk's caller's): copy_lock is free, the
    count still up (2), the code kept, and down after it (1). The 300 go at EndRecording's sweep (`fx_sweep`).
  - own: a submit's copy, then a later submit's copy whose walk (copies_after's) lets the first go: the next walk finds
    nothing of it still listed (counted down when copies_after let copy_lock go).
  - moved: a look at the recordings being made, then a caller (not ended) calls the recording that binds the released
    program and that recording is let go, then the look at the counts: it looks again and answers bound, and after a
    present the caller's draw uses the old code.

Broken builds, one per change, each must fail its case on the program's own code, memory, count or files, as the build says: the
bind's serial not counted, EndRecording's copy not taking the recording's serials, a recording begun again not letting its
serials go, an inlined recording's serials not the caller's, a let-go copy's serials not let go, a submit's copy without the
recording's serials, the code kept whether a recording binds the program or not, program_released not keeping the code the draws
made, the kept code never let go, let go while a queue's state binds it, kept while a recording that bound it once is let go,
the program a recording bound once not noted, the renderer's release not keeping the code, the present not letting it go, the
kept code never taken, a live read raced by the release taken, a submit's copy counted after the copy, a stage that did not read
at the release losing the others (nothing kept), the bound-once note matching one serial only, that note the last serial bound
and not the highest, the kept control section not taken for a compute layout, a kept program's layout not let go at the replay's turn for its release, the release's bytes lowered past the kept code, the release read by gpu_read (faults in, commits
and reads given-back pages; no virtual pool), the release's copy without the pool's mapping held, the code by serial left when
the kept code goes, the release's read writing a dump, the live counts by slot (another serial's recording keeps the code), the release's copy
taking pages the game gave back that still read, and taking them when given back during the copy, and a bind again by the
same command buffer after its recording's copy or a beginning again not counted, a recording's list not counted at its end,
and the recordings being made not looked at, and a look not made again when a called recording's binds moved meanwhile, and a
let-go copy's serials counted down under copy_lock (in its walk, or before its unlock). And in every run, a count down with
copy_lock held fails the case at once (progs_count's hook), whichever caller made it, and so does a walk that finds an earlier
walk's serials still listed (copy_lock let go without copy_unlock_let_go). The walks are release_copies', the sweep's and
copies_after's own.

python -I -B tests/test_nvn_program_keep.py [--cc clang] [--cxx clang++]   (links with --cxx)
"""
import argparse
import os
from pathlib import Path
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
#ifndef _WIN32   /* (host/posix/win32_posix.c's: the one function of it the cut code calls, not inline in its windows.h) */
@POSIX@
#endif

typedef struct { uint64_t x[32]; } Ctx;
#define RET(v) (c->x[0] = (uint64_t)(v))
#define WINDOW 0x100000ull
#define HOS_SYSTEM_BASE 0x1000ull   /* (the fixture's guest window: nvn_gpu_snapshot's floor) */
uint8_t *fx_mem;
#define A64_MEM fx_mem
static void *hos_guest_range(uint64_t a, uint64_t n) { return a < WINDOW && n <= WINDOW - a ? fx_mem + a : NULL; }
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
uint64_t fx_read_at;   /* (a case's, once: the game's thread while the replay reads that address) */
void (*fx_on_read)(void);
int nvn_gpu_read(uint64_t gpu, void *dst, uint64_t n) {   /* (the fixture's GPU addresses are its memory's offsets) */
    if (gpu >= WINDOW || n > WINDOW - gpu) return 0;
    if (fx_on_read && gpu == fx_read_at) {
        void (*f)(void) = fx_on_read;
        fx_on_read = NULL;
        f();
    }
    memcpy(dst, fx_mem + gpu, n);
    return 1;
}
int hos_mem_copy_out(uint64_t a, void *dst, uint64_t n);   /* (game_guest.c's: below) */
int hos_pages_given_back(uint64_t a, uint64_t n);   /* (hos_mem.c's: below) */

/* ---- the back end: the replay's queue (replay.cpp), submits and program releases in order ---- */
void fx_push(const uint64_t *h, int n);
uint64_t fx_pushed, fx_replayed;
void rx_nvn_submit(const uint64_t *h, int n) { fx_push(h, n); }
void rx_nvn_submit_q(const uint64_t *h, int n, uint64_t queue) { (void)queue; rx_nvn_submit(h, n); }
uint64_t rx_nvn_pushed(void) { return fx_pushed; }
uint64_t rx_nvn_replayed(void) { return fx_replayed; }
void program_released_locked_c(const nvn_prog *p);   /* (the renderer's nvn_program_released: replay.cpp) */
void rx_nvn_program_released(const nvn_prog *p) { program_released_locked_c(p); }
void rx_nvn_program_created(const nvn_prog *p) { (void)p; }
uint64_t fx_serial = 0x10;   /* (a case may skip serials) */
static uint64_t new_serial(void) { return ++fx_serial; }
static void dump_stage(uint64_t code, uint64_t ctl) { (void)code, (void)ctl; }
void (*fx_away)(void);   /* (a case's, once: another thread, between a submission's resolve and its push) */
static int hos_vcore_away(void) { void (*f)(void) = fx_away; fx_away = NULL; if (f) f(); return 0; }
static void hos_vcore_back(void) {}
void hos_renderer_wait(void) {}

/* ---- the pool: malloc'd blocks ---- */
#define POOL_MAX 26
static volatile LONG64 seg_bytes, seg_count;
static int pool_off(void) { return 0; }
static unsigned pool_class(size_t n) { (void)n; return 0; }
void (*fx_on_pool)(void);   /* (a case's, once: at the next pool block taken) */
static void *pool_get(size_t n, unsigned *cls, const char *what) {
    (void)what;
    if (fx_on_pool) {
        void (*f)(void) = fx_on_pool;
        fx_on_pool = NULL;
        f();
    }
    *cls = 0;
    void *b = malloc(n);
    if (!b) exit(4);
    return b;
}
static void pool_put(void *b, unsigned cls) { (void)cls; free(b); }
@TYPES@
static cmd_rec host_rec;
static cmd_rec *cmd_host(nvn_cmd *o) { (void)o; return &host_rec; }
static SRWLOCK cmd_lock = SRWLOCK_INIT;   /* (recording_lists': the one command buffer, slot 1) */
static uint32_t cmd_next = 2;
static cmd_rec *cmd_slot(uint32_t s) { return s == 1 ? &host_rec : NULL; }
void (*fx_settle)(void);   /* (a case's: once, in copy_unlock_let_go, between the unlock and the count down) */
int fx_copy_lock_free(void);
static void fx_down_locked(void) {   /* (progs_count's: a count down with copy_lock held, which no caller may make) */
    printf("FAIL: own count: serials counted down with copy_lock held (copy_unlock_let_go counts after its unlock)\n");
    fflush(stdout);
    _Exit(1);
}
static void live_handle_remove(uint64_t h) { (void)h; }   /* (release_copies' and the sweep's: no recording's block goes) */
static uint64_t held_count(void);   /* (release_copies' and the sweep's: defined with the held submits, later) */
static void fx_left_behind(void) {   /* (free_dead_copies': an earlier walk's serials still listed at a walk's start) */
    printf("FAIL: own count: an earlier walk's let-go serials still listed: copy_lock let go without copy_unlock_let_go\n");
    fflush(stdout);
    _Exit(1);
}
static void (*fx_between)(void);   /* (a case's: once, between nvn_program_bound's look at the lists and at the counts) */
int fx_remap_check, fx_remapped;   /* (a case's: another thread tries a remap during each copy, and between two) */
static int fx_mid;   /* (a copy ended at a virtual page's end: the next page's copy is to come) */
static void fx_release_shared(SRWLOCK *l) {   /* (a remap could run between the two: the snapshot let its lock go) */
    if (fx_remap_check && fx_mid) fx_remapped = 1;
    ReleaseSRWLockShared(l);
}
#define ReleaseSRWLockShared(l) fx_release_shared(l)
@NVN@
#undef ReleaseSRWLockShared
#undef vmap_lock   /* (a broken build's) */
static uint64_t fx_vpage[2];
static uint32_t fx_vrun[2];
uint64_t fx_gone_at, fx_gone_n;   /* (a case's: guest bytes the game gave back, which a copy that commits nothing fails on) */
uint64_t fx_back_at, fx_back_n, fx_back_mid;   /* (a case's: bytes given back that still read, zeros; _mid: given back mid-copy) */
uint64_t fx_map_end;   /* (a case's: the given-back bytes mapped again as their copy ends) */
int hos_pages_given_back(uint64_t a, uint64_t n) { return fx_back_n && a < fx_back_at + fx_back_n && fx_back_at < a + n; }
int hos_mem_copy_out(uint64_t a, void *dst, uint64_t n) {
    if (fx_remap_check && TryAcquireSRWLockExclusive(&vmap_lock)) fx_remapped = 1, ReleaseSRWLockExclusive(&vmap_lock);
    fx_mid = fx_remap_check && a + n == fx_vpage[0] + VPAGE;
    if (fx_gone_n && a < fx_gone_at + fx_gone_n && fx_gone_at < a + n) return 0;
    const void *src = hos_guest_range(a, n);
    if (!src) return 0;
    if (fx_back_mid && a < fx_back_mid + 0x100 && fx_back_mid < a + n) {   /* (the first half copied, then the pages given back) */
        memcpy(dst, src, n / 2);
        memset(fx_mem + fx_back_mid, 0, 0x100);
        fx_back_at = fx_back_mid, fx_back_n = 0x100, fx_back_mid = 0;
        memcpy((uint8_t *)dst + n / 2, (const uint8_t *)src + n / 2, n - n / 2);
        return 1;
    }
    if (fx_map_end && a < fx_map_end + 0x100 && fx_map_end < a + n) {   /* (the zeros copied, then the pages mapped again) */
        memcpy(dst, src, n);
        fx_back_n = fx_map_end = 0;
        return 1;
    }
    memcpy(dst, src, n);
    return 1;
}
static struct nvn_vmap fx_vm;
void fx_vmap(uint64_t g0, uint64_t g1) {   /* (a virtual pool of two pages at VBASE, each a run of its own) */
    fx_vpage[0] = g0, fx_vpage[1] = g1, fx_vrun[0] = fx_vrun[1] = 1;
    fx_vm.gpu = VBASE, fx_vm.size = 2 * VPAGE, fx_vm.page = fx_vpage, fx_vm.run = fx_vrun, fx_vm.next = NULL;
    vmaps = &fx_vm;
}
void fx_vmap_page(int i, uint64_t g) {   /* (a remap, under the lock as nvnMemoryPoolMapVirtual's) */
    AcquireSRWLockExclusive(&vmap_lock);
    fx_vpage[i] = g;
    ReleaseSRWLockExclusive(&vmap_lock);
}
static uint64_t fx_watch;
static int32_t fx_refs_at;
static void fx_note_refs(void) { const prog_ref *e = prog_at(fx_watch); fx_refs_at = e ? e->n : 0; }
void fx_watch_copy(uint64_t serial) { fx_watch = serial, fx_refs_at = -1, fx_on_pool = fx_note_refs; }   /* (the next block) */
int32_t fx_refs_at_copy(void) { return fx_refs_at; }
static void check_handle(uint64_t h) {
    if (((const copy_prefix *)(uintptr_t)h - 1)->magic != COPY_MAGIC) die("command handle %#llx is not a live recording", (unsigned long long)h);
}

#define CMD_G 0x1000ull    /* (the command buffer object) */
#define QUEUE_G 0x2000ull  /* (the queue) */
#define LIST_G 0x3000ull   /* (the submit's handle array) */
#define TEX_G 0x4000ull    /* (the deferred binds' array) */
#define PROG_G 0x6000ull   /* (the program object) */
#define PROG2_G 0x6200ull  /* (two more: REPLAY's PROG2_G, PROG3_G) */
#define PROG3_G 0x6400ull
#define SD_G 0x6800ull     /* (nvnProgramSetShaders' stage array) */
void fx_open(void) {
    fx_mem = (uint8_t *)calloc(1, WINDOW);
    if (!fx_mem) exit(4);
    const uint64_t objs[] = {PROG_G, PROG2_G, PROG3_G};
    for (int i = 0; i < 3; i++) ((nvn_prog *)(fx_mem + objs[i]))->magic = 0x474f5250;   /* (nvnProgramInitialize's) */
}
nvn_prog *fx_prog(void) { return (nvn_prog *)(fx_mem + PROG_G); }
void fx_stage(uint64_t code, uint64_t ctl, uint32_t code_tag, uint32_t ctl_tag) {   /* (a vertex stage: control section, code) */
    uint8_t *k = fx_mem + ctl;
    memset(k, 0, 0x100);
    const uint32_t magic = 0x98761234, len = 0x80, end = 0x100;
    memcpy(k, &magic, 4);
    memcpy(k + 0x38, &len, 4);
    memcpy(k + 0x44, &end, 4);
    memcpy(k + 0x60, &ctl_tag, 4);
    memset(fx_mem + code, 0, end);
    memcpy(fx_mem + code, &code_tag, 4);
}
uint64_t fx_set_shaders_obj(uint64_t obj, int n, const uint64_t *sd) {   /* (the game's nvnProgramSetShaders: n code, control
                                                                              pairs): the new serial */
    Ctx c;
    memset(&c, 0, sizeof c);
    memcpy(fx_mem + SD_G, sd, 16 * (size_t)n);
    c.x[0] = obj, c.x[1] = (uint64_t)n, c.x[2] = SD_G;
    n_nvnProgramSetShaders(&c, NULL);
    return ((nvn_prog *)(fx_mem + obj))->serial;
}
uint64_t fx_set_shaders(uint64_t code, uint64_t ctl) {   /* (the program object's, one stage) */
    const uint64_t sd[2] = {code, ctl};
    return fx_set_shaders_obj(PROG_G, 1, sd);
}
void fx_arrays(uint64_t k) {   /* (the game fills its deferred binds' array: two handles of the value k) */
    uint64_t *t = (uint64_t *)(fx_mem + TEX_G);
    t[0] = 0x100 * k + 1, t[1] = 0x100 * k + 2;
}
static void fx_begin(Ctx *c) {
    memset(c, 0, sizeof *c);
    c->x[0] = CMD_G;
    n_nvnCommandBufferBeginRecording(c, NULL);
}
static void fx_bind_obj(Ctx *c, uint64_t obj) {
    c->x[0] = CMD_G, c->x[1] = obj, c->x[2] = 0x1f;
    n_nvnCommandBufferBindProgram(c, NULL);
}
static void fx_bind(Ctx *c) { fx_bind_obj(c, PROG_G); }
static uint64_t fx_end(void) {   /* (EndRecording's END and copy; the live set and control memory are not the case's) */
    nvn_cmd *o = (nvn_cmd *)(fx_mem + CMD_G);
    put_hdr(cmd_alloc(o, 8), NOP_END, 8);
    o->hw_used -= 8;
    o->recording = 0;
    return (uint64_t)(uintptr_t)recording_copy(cmd_host(o));
}
uint64_t fx_record(int deferred) {   /* (a program bind, and with deferred: deferred texture binds of stage 1) */
    Ctx c;
    fx_begin(&c);
    fx_bind(&c);
    if (deferred) {
        c.x[1] = 1, c.x[2] = 0, c.x[3] = 2, c.x[4] = TEX_G;
        n_nvnCommandBufferBindSeparateTexturesDeferred(&c, NULL);
    }
    return fx_end();
}
uint64_t fx_record_none(void) { Ctx c; fx_begin(&c); return fx_end(); }
uint64_t fx_record_prog(uint64_t obj) { Ctx c; fx_begin(&c); fx_bind_obj(&c, obj); return fx_end(); }   /* (another program's bind) */
uint64_t fx_record_calling(uint64_t called) {   /* (CallCommands of a recording) */
    Ctx c;
    fx_begin(&c);
    inline_recording((nvn_cmd *)(fx_mem + CMD_G), called);
    return fx_end();
}
void fx_begin_bind(void) { Ctx c; fx_begin(&c); fx_bind(&c); }   /* (a recording left before its end) */
uint64_t fx_end_recording(void) { return fx_end(); }   /* (fx_begin_bind's, ended) */
void fx_bind_more(uint64_t obj) { Ctx c; memset(&c, 0, sizeof c); fx_bind_obj(&c, obj); }   /* (in the recording begun) */
void fx_list(uint64_t *list, uint32_t *n, uint32_t *cap, size_t *slot) {   /* (the command buffer's: rec_prog's list) */
    *list = (uint64_t)(uintptr_t)host_rec.progs, *n = host_rec.nprogs, *cap = host_rec.cap_progs, *slot = sizeof host_rec;
}
void fx_submit(uint64_t h) {   /* (the game's nvnQueueSubmitCommands of one handle) */
    Ctx c;
    memset(&c, 0, sizeof c);
    memcpy(fx_mem + LIST_G, &h, 8);
    c.x[0] = QUEUE_G, c.x[1] = 1, c.x[2] = LIST_G;
    n_nvnQueueSubmitCommands(&c, NULL);
}
void fx_kill(uint64_t h) {   /* (AddControlMemory over the recording's block: release_copies' lines for one copy) */
    copy_prefix *p = (copy_prefix *)(uintptr_t)h - 1;
    AcquireSRWLockExclusive(&copy_lock);
    p->magic = 0;
    dead_copy_add(p, rx_nvn_pushed() + held_count(), 0);
    ReleaseSRWLockExclusive(&copy_lock);
}
void fx_free_dead(void) {   /* (the walk: release_copies itself, over a range no recording holds) */
    if (!rec_buckets) rec_buckets = (rec_node **)calloc(REC_BUCKETS, sizeof *rec_buckets);
    release_copies(1, 2);
}
void fx_sweep(void) {   /* (EndRecording's every 1024th: the sweep under its copy_lock, let go through copy_unlock_let_go) */
    if (!rec_buckets) rec_buckets = (rec_node **)calloc(REC_BUCKETS, sizeof *rec_buckets);
    AcquireSRWLockExclusive(&copy_lock);
    sweep_overwritten_copies();
    copy_unlock_let_go();
}
size_t fx_ndead(void) { return ndead; }   /* (the copies let go, not yet freed) */
int fx_copy_lock_free(void) {   /* (copy_lock held by none) */
    if (!TryAcquireSRWLockExclusive(&copy_lock)) return 0;
    ReleaseSRWLockExclusive(&copy_lock);
    return 1;
}
static uint64_t fx_moving;
static void fx_move(void) {   /* (a caller, not ended, calls fx_moving, which is then let go) */
    Ctx c;
    fx_begin(&c);
    inline_recording((nvn_cmd *)(fx_mem + CMD_G), fx_moving);
    fx_kill(fx_moving);
    fx_free_dead();
}
void fx_arm_move(uint64_t called) { fx_moving = called, fx_between = fx_move; }
int fx_moved(void) { return !fx_between; }   /* (the armed move made: the look ran between the lists and the counts) */
'''

REPLAY = r'''#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iterator>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "rx_nvn.h"
#include "longshot_env.h"

extern "C" {
void fx_open(void);
nvn_prog *fx_prog(void);
void fx_stage(uint64_t code, uint64_t ctl, uint32_t code_tag, uint32_t ctl_tag);
uint64_t fx_set_shaders(uint64_t code, uint64_t ctl);
uint64_t fx_set_shaders_obj(uint64_t obj, int n, const uint64_t *sd);
uint64_t fx_record_prog(uint64_t obj);
extern uint64_t fx_serial;
extern int fx_remap_check, fx_remapped;
extern uint64_t fx_gone_at, fx_gone_n;
extern uint64_t fx_back_at, fx_back_n, fx_back_mid, fx_map_end;
void fx_vmap(uint64_t g0, uint64_t g1);
void fx_vmap_page(int i, uint64_t g);
void fx_arrays(uint64_t k);
uint64_t fx_record(int deferred);
uint64_t fx_record_none(void);
uint64_t fx_record_calling(uint64_t called);
void fx_begin_bind(void);
uint64_t fx_end_recording(void);
void fx_bind_more(uint64_t obj);
void fx_list(uint64_t *list, uint32_t *n, uint32_t *cap, size_t *slot);
void fx_arm_move(uint64_t called);
int fx_moved(void);
extern void (*fx_settle)(void);
void fx_submit(uint64_t h);
void fx_kill(uint64_t h);
void fx_free_dead(void);
void fx_sweep(void);
size_t fx_ndead(void);
int fx_copy_lock_free(void);
extern void (*fx_away)(void);
extern uint64_t fx_read_at;
extern void (*fx_on_read)(void);
extern uint8_t *fx_mem;
void fx_watch_copy(uint64_t serial);
int32_t fx_refs_at_copy(void);
extern uint64_t fx_pushed, fx_replayed;
int nvn_gpu_read(uint64_t gpu, void *dst, uint64_t n);
int nvn_program_bound(uint64_t serial);
int nvn_gpu_snapshot(uint64_t gpu, void *dst, uint64_t n);
}
constexpr uint64_t PROG_G = 0x6000, PROG2_G = 0x6200, PROG3_G = 0x6400;   // (HOST's program objects)

// ---- what the cut code reads of the renderer: the host's three calls, the device, the log ----
struct FxHost {
    int (*gpu_read)(uint64_t gpu, void *dst, uint64_t n);
    int (*nvn_program_bound)(uint64_t serial);
    int (*nvn_gpu_snapshot)(uint64_t gpu, void *dst, uint64_t n);
};
static const FxHost fx_host{nvn_gpu_read, nvn_program_bound, nvn_gpu_snapshot};
static const FxHost *host = &fx_host;
static struct { bool native_mma = false; } dev;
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
struct Code {   // (the fixture's: a stage's tags, from its code and its control section, for the lowering)
    int stage = -1;
    uint64_t key = 0;
    uint32_t code_tag = 0, ctl_tag = 0, tail_tag = 0;   // (tail: the code's last word)
    std::array<uint8_t, 0xd8> control{};   // (the control section it was lowered from)
    bool ok = false;
};
static uint32_t fx_parse_watch;   // (a case's: the parses of code with this tag, counted)
static int fx_parsed;
@SHADER_HEAD@
Code parse_code(const uint8_t *ctl, const std::vector<uint8_t> &area, uint64_t key) {
    Code c;
    uint16_t st;
    std::memcpy(&st, ctl + 0x56, 2);
    c.stage = st, c.key = key, c.ok = true;
    std::memcpy(&c.code_tag, area.data(), 4);
    std::memcpy(&c.tail_tag, area.data() + area.size() - 4, 4);
    fx_parsed += fx_parse_watch && c.code_tag == fx_parse_watch;
    std::memcpy(&c.ctl_tag, ctl + 0x60, 4);
    return c;
}
@LOWER@
std::mutex shader_mu;
struct State {
    nvn_prog prog{};
    bool has_prog = false;
    uint64_t bind_gen = 0;
    uint32_t cs_push_n = 0;
};
using NvnState = State;
static State state;   // (the replay's: the default queue's state and the others')
static std::unordered_map<uint64_t, State> qstates;
@CODES@
void cs_layout_forget(uint64_t serial);   // (vk_bank.cpp's, cut below)
@RELEASED@
static const uint8_t *seed_cs_control = nullptr;   // (vk_bank.cpp's: none here)
namespace {   // (vk_bank.cpp's, which the cut closes)
@BANK@
static std::mutex replay_mu;
@PAYLOAD@
@DO_RELEASED@
// ---- the queue: submits and program releases in order, replayed when a case says (the render thread behind the game) ----
enum JobKind { JOB_SUBMIT, JOB_PROGRAM_RELEASED };
struct Job {
    JobKind kind;
    nvn_prog prog{};
    std::vector<uint64_t> h;
};
static std::deque<Job> jobs;
static void enqueue(Job &&j) { jobs.push_back(std::move(j)); }
extern "C" void fx_push(const uint64_t *h, int n) {
    Job j{JOB_SUBMIT};
    j.h.assign(h, h + n);
    enqueue(std::move(j));
    fx_pushed++;
}
static void programs_freed(const nvn_prog *) {}
static bool async_on() { return true; }
static bool sync_waits_on() { return false; }
static std::atomic<int> blocked_n{0};
static std::mutex held_mu;
static std::vector<nvn_prog> held_prog_releases;
static std::atomic<int64_t> st_held_releases{0};
static void sync_drain(int) {}
@LOCKED@
extern "C" void program_released_locked_c(const nvn_prog *p) { program_released_locked(p); }
static constexpr bool kReal = true;   // (apply_state<true>: the replay, not plan_run's walk ahead of it)
static void replay(const uint8_t *p, State &s) {
    for (;;) {
        nvn_op_hdr h;
        std::memcpy(&h, p, sizeof h);
        if (h.op == NOP_END) return;
        const uint8_t *a = p + 8;
        const uint32_t avail = h.size - 8;
        switch (h.op) {
        @PROGRAM@
        default: break;
        }
        p += h.size;
    }
}
static void replay_until(uint64_t submits) {   // (the render thread, up to and with the submits-th submission)
    while (!jobs.empty() && fx_replayed < submits) {
        Job j = std::move(jobs.front());
        jobs.pop_front();
        if (j.kind == JOB_PROGRAM_RELEASED) {
            do_program_released(&j.prog);
            continue;
        }
        for (uint64_t h : j.h) replay(reinterpret_cast<const uint8_t *>(h), state);
        fx_replayed++;
    }
}
static void present() {   // (do_present's: under replay_mu)
    std::lock_guard lk(replay_mu);
    release_rebound();
}
static bool keep_off() {
    const char *e = std::getenv("HOS_NVN_PROG_KEEP");
    return e && !std::strcmp(e, "0");
}
static size_t kept_n() {
    std::lock_guard lk(kept_mu);
    return kept.size();
}
static int fails;
#define CHECK(x, ...) do { if (!(x)) { std::printf(__VA_ARGS__); std::printf("\n"); fails++; } } while (0)
static const Code *stage_code(int st) {   // (a draw now: the bound program's code of that stage; shader_mu held)
    const Code *found = nullptr;
    for (const auto &c : codes_of(state))
        if (c->stage == st) found = c.get();
    return found;
}
static void draws(uint32_t code_tag, uint32_t ctl_tag, const char *which, int st = 0) {   // (the vertex stage, or st's)
    std::lock_guard lk(shader_mu);
    const Code *vs = stage_code(st);
    CHECK(state.has_prog && vs && vs->code_tag == code_tag && vs->ctl_tag == ctl_tag,
          "FAIL: own code: %s uses program %#llx's code %#x and control section %#x, the bind's were %#x and %#x", which,
          (unsigned long long)state.prog.serial, vs ? vs->code_tag : 0, vs ? vs->ctl_tag : 0, code_tag, ctl_tag);
}
static void draws_none(int st, const char *which) {   // (no code of that stage: none read at the release, none from memory now)
    std::lock_guard lk(shader_mu);
    const Code *c = stage_code(st);
    CHECK(state.has_prog && !c, "FAIL: own code: %s uses program %#llx's stage %d code %#x and control section %#x, read from memory "
          "the game wrote or gave back", which, (unsigned long long)state.prog.serial, st, c ? c->code_tag : 0, c ? c->ctl_tag : 0);
}

constexpr uint64_t A_CODE = 0x10000, A_CTL = 0x11000, B_CODE = 0x12000, B_CTL = 0x13000, C_CODE = 0x14000, C_CTL = 0x15000,
                   D_CODE = 0x16000, D_CTL = 0x17000;
constexpr uint32_t A_TAG = 0xa0a0, A_CTL_TAG = 0xac0c, JUNK = 0xdead, JUNK_CTL = 0xdec0, B_TAG = 0xb0b0, B_CTL_TAG = 0xbc0c,
                   C_TAG = 0xc0c0, C_CTL_TAG = 0xcc0c, D_TAG = 0xd0d0, D_CTL_TAG = 0xdc0c;
static void stage_type(uint64_t ctl, uint16_t st) { std::memcpy(fx_mem + ctl + 0x56, &st, 2); }   // (1 fragment, 5 compute)

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    const char *k = argv[1];
    fx_open();
    fx_stage(A_CODE, A_CTL, A_TAG, A_CTL_TAG);
    fx_stage(B_CODE, B_CTL, B_TAG, B_CTL_TAG);
    const uint64_t a = fx_set_shaders(A_CODE, A_CTL);
    if (!std::strcmp(k, "reuse")) {
        const uint64_t r = fx_record(0);
        fx_record_none();   // (its command buffer records again)
        fx_set_shaders(B_CODE, B_CTL);   // (serial a released: kept while r binds it)
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);   // (the game writes a's memory again)
        fx_submit(r);
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the draw after the release");
        present();
        CHECK(kept_n() == 1, "FAIL: own memory: %zu programs' code kept while a live recording binds the released one, 1 wanted",
              kept_n());
        fx_kill(r);
        fx_free_dead();
        fx_submit(fx_record(0));   // (the queue's state binds the new program)
        replay_until(2);
        present();
        CHECK(kept_n() == 0, "FAIL: own memory: %zu programs' code kept at a present once the replay passed the only recording that "
              "bound them, it was let go and the queue's state binds another", kept_n());
        if (!fails) std::printf("PASS: %s: the recording draws with program %#llx as it was at its release\n", k, (unsigned long long)a);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "drawn")) {
        const uint64_t r = fx_record(0);
        fx_submit(r);
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the first draw");
        fx_stage(A_CODE, A_CTL, A_TAG, JUNK_CTL);   // (the control section written again: the code stays)
        fx_set_shaders(B_CODE, B_CTL);
        fx_submit(r);
        replay_until(2);
        draws(A_TAG, A_CTL_TAG, "the draw after the release");
        if (!fails) std::printf("PASS: %s: the draw after the release uses the code the draws before it made\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "copy")) {
        static uint64_t r;
        fx_arrays(1);
        r = fx_record(1);
        fx_submit(r);   // (the recording itself)
        fx_set_shaders(B_CODE, B_CTL);
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);
        const uint64_t rb = fx_record(0);   // (binds the new program)
        fx_submit(rb);
        fx_arrays(2);
        fx_away = [] { fx_kill(r); };   // (another thread adds its control memory again, after this submit's copy, before its push)
        fx_watch_copy(a);   // (the program's count when flatten takes the copy's block)
        fx_submit(r);   // (a copy: the first waits, the arrays changed)
        CHECK(fx_pushed == 3 && jobs.back().kind == JOB_SUBMIT && jobs.back().h.size() == 1 && jobs.back().h[0] != r,
              "FAIL: the third submission does not replay a copy (%llu pushed, %zu jobs, the last %d with %zu handles, %#llx)",
              (unsigned long long)fx_pushed, jobs.size(), jobs.empty() ? -1 : (int)jobs.back().kind,
              jobs.empty() ? (size_t)0 : jobs.back().h.size(),
              jobs.empty() || jobs.back().h.empty() ? 0ull : (unsigned long long)jobs.back().h[0]);
        if (fails) return 1;
        // (the count when flatten took the copy's block; the copy's draw below is checked either way)
        CHECK(keep_off() || fx_refs_at_copy() == 2, "FAIL: own count: the program's count was %d when the copy was made, 2 wanted (the "
              "recording's and the copy's): a let-go of the recording before the copy's count would let the kept code go",
              (int)fx_refs_at_copy());
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the first submission's draw");
        replay_until(2);   // (the release, then the other recording: the queue's state binds the new program)
        fx_free_dead();   // (the recording goes: the replay passed the submissions before its release)
        present();
        replay_until(3);
        draws(A_TAG, A_CTL_TAG, "the copy's draw after the recording was let go");
        fx_free_dead();
        fx_submit(rb);
        replay_until(4);
        present();
        CHECK(kept_n() == 0, "FAIL: own memory: %zu programs' code kept once the replay passed the copy, it was let go and the "
              "queue's state binds another", kept_n());
        if (!fails) std::printf("PASS: %s: a submit's copy binds the program as its recording did\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "inline")) {
        const uint64_t called = fx_record(0);
        const uint64_t r = fx_record_calling(called);
        fx_kill(called);
        fx_free_dead();   // (nothing submitted: the called recording is gone at once)
        fx_set_shaders(B_CODE, B_CTL);
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);
        present();   // (the called recording, let go, bound it once: the caller's own count keeps it)
        fx_submit(r);
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the caller's draw");
        if (!fails) std::printf("PASS: %s: a recording that calls another binds the programs the called one binds\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "race")) {
        fx_stage(C_CODE, C_CTL, C_TAG, C_CTL_TAG);
        stage_type(C_CTL, 1);
        const uint64_t sd[4] = {A_CODE, A_CTL, C_CODE, C_CTL};
        fx_set_shaders_obj(PROG_G, 2, sd);   // (vertex A, fragment C)
        const uint64_t r = fx_record(0);
        fx_submit(r);
        replay_until(1);
        fx_read_at = C_CODE;   // (the game's thread, while the replay reads the second stage's code for the first draw:)
        fx_on_read = [] {
            fx_set_shaders(B_CODE, B_CTL);   // (the program released while the recording lives: kept, read now)
            fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);   // (then its memory written again)
            fx_stage(C_CODE, C_CTL, JUNK, JUNK_CTL);
            stage_type(C_CTL, 1);
        };
        fx_parse_watch = JUNK;
        draws(C_TAG, C_CTL_TAG, "the first draw's fragment stage, read while the game released the program and wrote its memory", 1);
        draws(A_TAG, A_CTL_TAG, "the first draw, its code read while the game released the program and wrote its memory");
        CHECK(!fx_on_read, "FAIL: the first draw did not read the program's code");
        CHECK(!fx_parsed, "FAIL: own code: the first draw lowered %d stages of the bytes the game wrote after the release", fx_parsed);
        if (const char *dir = std::getenv("RX_VK_DUMP_STAGES")) {   // (dumps on: the stages lowered, none of the new bytes)
            int junk = 0;
            for (const auto &e : std::filesystem::directory_iterator(dir)) {
                uint32_t tag = 0;
                if (FILE *f = std::fopen(e.path().string().c_str(), "rb")) {
                    if (std::fseek(f, 0xd8, SEEK_SET) || std::fread(&tag, 4, 1, f) != 1) tag = 0;   // (the code, after the control section)
                    std::fclose(f);
                }
                junk += tag == JUNK;
            }
            CHECK(!junk, "FAIL: own files: the first draw dumped %d stages of the bytes the game wrote after the release", junk);
        }
        fx_parse_watch = 0;
        fx_submit(r);
        replay_until(2);   // (the release, then the recording again)
        draws(A_TAG, A_CTL_TAG, "the draw after the release");
        if (!fails) std::printf("PASS: %s: a draw whose live read a release overtook uses the bytes read at the release\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "torn")) {
        const uint64_t r = fx_record(0);
        fx_submit(r);
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the first draw");
        std::memset(fx_mem + A_CTL, 0, 4);   // (its control section written: no longer one)
        fx_set_shaders(B_CODE, B_CTL);   // (then the program released: its read at the release fails)
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);   // (then its memory written again, a stage again)
        fx_submit(r);
        replay_until(2);   // (the release, then the recording again)
        draws(A_TAG, A_CTL_TAG, "the draw after the release whose read failed");
        if (!fails) std::printf("PASS: %s: a release whose read fails keeps the code the draws made\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "queue")) {
        const uint64_t r = fx_record(0);   // (a bind, no draw)
        fx_submit(r);
        replay_until(1);   // (the queue's state binds the program)
        fx_kill(r);
        fx_free_dead();   // (the recording goes: the replay passed its submission)
        fx_set_shaders(B_CODE, B_CTL);   // (released: no live recording binds it, the queue's state does: kept)
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);
        replay_until(2);   // (the release, in order)
        present();
        draws(A_TAG, A_CTL_TAG, "a draw on the queue's state, the only recording that bound the program let go before its release");
        fx_submit(fx_record(0));   // (the queue's state binds the new program)
        replay_until(2);
        present();
        CHECK(kept_n() == 0, "FAIL: own memory: %zu programs' code kept once no recording binds them and the queue's state binds "
              "another", kept_n());
        if (!fails) std::printf("PASS: %s: the kept code stays while the queue's state binds the program\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "partial")) {
        fx_stage(C_CODE, C_CTL, C_TAG, C_CTL_TAG);
        stage_type(C_CTL, 1);
        const uint64_t sd[4] = {A_CODE, A_CTL, C_CODE, C_CTL};
        fx_set_shaders_obj(PROG_G, 2, sd);   // (vertex A, fragment C)
        const uint64_t r = fx_record(0);   // (a bind, no draw)
        std::memset(fx_mem + C_CTL, 0, 4);   // (C's control section written before the release: it does not read then)
        fx_set_shaders(B_CODE, B_CTL);
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);   // (both stages' memory written again, each a stage again)
        fx_stage(C_CODE, C_CTL, JUNK, JUNK_CTL);
        stage_type(C_CTL, 1);
        fx_submit(r);
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the draw after the release, its vertex stage read at the release");
        draws_none(1, "the draw after the release, its fragment stage not read at the release");
        if (!fails) std::printf("PASS: %s: a stage that did not read at the release has no code, the others theirs\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "gone")) {
        const uint64_t r = fx_record(0);   // (a bind, no draw)
        std::memset(fx_mem + A_CODE, 0, 0x100);   // (the game gives the code's pages back: a touch commits zeros, and a copy that
        fx_gone_at = A_CODE, fx_gone_n = 0x100;   //  neither faults nor commits fails)
        fx_set_shaders(B_CODE, B_CTL);
        fx_gone_n = 0;
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);   // (then the memory used again)
        fx_submit(r);
        replay_until(1);
        draws_none(0, "the draw after the release of a program whose code the game gave back before it");
        if (!fails) std::printf("PASS: %s: code given back before the release is neither read as zeros nor read again\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "gone_zero") || !std::strcmp(k, "gone_during") || !std::strcmp(k, "gone_remap")) {
        const bool during = !std::strcmp(k, "gone_during");
        const uint64_t r = fx_record(0);   // (a bind, no draw)
        if (during) fx_back_mid = A_CODE;   // (the pages given back while the release's copy reads them)
        else std::memset(fx_mem + A_CODE, 0, 0x100), fx_back_at = A_CODE, fx_back_n = 0x100;   // (given back, still read: zeros)
        if (!std::strcmp(k, "gone_remap")) fx_map_end = A_CODE;   // (and mapped again as the release's copy of them ends)
        fx_set_shaders(B_CODE, B_CTL);
        fx_back_n = fx_back_mid = fx_map_end = 0;
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);   // (then the memory used again)
        fx_submit(r);
        replay_until(1);
        draws_none(0, during ? "the draw after the release of a program whose code the game gave back during the release's copy"
                             : "the draw after the release of a program whose code the game gave back before it, still reading zeros");
        if (!fails) std::printf("PASS: %s: code given back %s the release, its pages still read, is not kept\n", k,
                                during ? "during" : "before");
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "shared")) {
        const uint64_t sd[2] = {B_CODE, B_CTL};
        fx_serial = a + 65536 - 1;   // (the next serial shares a's slot)
        const uint64_t newer = fx_set_shaders_obj(PROG3_G, 1, sd);
        const uint64_t h = fx_record_prog(PROG3_G);   // (a live recording binds the newer one)
        CHECK(newer % 65536 == a % 65536, "FAIL: the serials %#llx and %#llx do not share a slot", (unsigned long long)a,
              (unsigned long long)newer);
        fx_set_shaders(B_CODE, B_CTL);   // (a released: no recording bound it)
        present();
        CHECK(kept_n() == 0, "FAIL: own memory: program %#llx's code kept at a present after its release, no recording bound it, "
              "one binds program %#llx of its slot", (unsigned long long)a, (unsigned long long)newer);
        fx_kill(h);
        fx_free_dead();
        if (!fails) std::printf("PASS: %s: another serial's live recording keeps no code of a released program\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "vmap")) {
        constexpr uint64_t G0 = 0x20000, G1 = 0x40000, VCODE = 0x10000000000ull + 0x10000 - 0x80;   // (VBASE + a page - 0x80)
        fx_vmap(G0, G1);
        fx_stage(G0 + 0x10000 - 0x80, A_CTL, A_TAG, A_CTL_TAG);   // (the code's first half at page 0's end, its tag first)
        std::memset(fx_mem + G0 + 0x10000, 0, 0x80);   // (the second at page 1's start, its last word a tag of its own)
        std::memcpy(fx_mem + G1 + 0x7c, &D_TAG, 4);
        const uint64_t sd[2] = {VCODE, A_CTL};
        fx_set_shaders_obj(PROG_G, 1, sd);
        const uint64_t r = fx_record(0);
        fx_remap_check = 1;   // (another thread tries a remap during each copy of the release's read, and between two)
        fx_set_shaders(B_CODE, B_CTL);
        fx_remap_check = 0;
        CHECK(!fx_remapped, "FAIL: own code: a remap of the virtual pool could run during the release's copy of the program's code");
        fx_stage(0x60000 + 0x10000 - 0x80, A_CTL, JUNK, JUNK_CTL);   // (then the pool remapped over other code)
        fx_vmap_page(0, 0x60000);
        fx_submit(r);
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the draw after the release and a remap of the program's virtual pool");
        {
            std::lock_guard lk(shader_mu);
            const Code *c = stage_code(0);
            CHECK(c && c->tail_tag == D_TAG, "FAIL: own code: the code's second page read as %#x, page 1's bytes were %#x",
                  c ? c->tail_tag : 0, D_TAG);
        }
        if (!fails) std::printf("PASS: %s: a virtual pool's code is read at the release with its mapping held\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "collide")) {
        const uint64_t sd[2] = {B_CODE, B_CTL};
        const uint64_t older = fx_set_shaders_obj(PROG2_G, 1, sd);
        fx_serial = older + 65536 - 1;   // (the next serial shares its count slot)
        const uint64_t p = fx_set_shaders(A_CODE, A_CTL);
        const uint64_t r = fx_record(0);
        fx_submit(r);
        replay_until(1);   // (the queue's state binds p, no draw)
        fx_kill(r);
        fx_free_dead();
        fx_serial = p + 65536 - 1;
        const uint64_t newer = fx_set_shaders_obj(PROG3_G, 1, sd);
        uint64_t h = fx_record_prog(PROG3_G);   // (a recording binds the newer one, then the older: let go unsubmitted)
        fx_kill(h);
        h = fx_record_prog(PROG2_G);
        fx_kill(h);
        fx_free_dead();
        CHECK(newer % 65536 == p % 65536 && older % 65536 == p % 65536, "FAIL: the serials %#llx, %#llx and %#llx do not share a slot",
              (unsigned long long)older, (unsigned long long)p, (unsigned long long)newer);
        fx_set_shaders(B_CODE, B_CTL);   // (p released: bound once, the queue's state has it)
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);
        replay_until(2);
        present();
        draws(A_TAG, A_CTL_TAG, "a draw on the queue's state, other serials of the program's count slot bound since");
        if (!fails) std::printf("PASS: %s: serials that share a count slot do not hide a program a queue's state binds\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "compute")) {
        const auto cs = [](uint32_t code_tag, uint32_t ctl_tag, uint8_t ssbo) {   // (a compute stage: its storage buffer count)
            fx_stage(D_CODE, D_CTL, code_tag, ctl_tag);
            stage_type(D_CTL, 5);
            fx_mem[D_CTL + 0xb2] = ssbo;
        };
        cs(D_TAG, D_CTL_TAG, 3);
        const uint64_t p = fx_set_shaders(D_CODE, D_CTL);
        const uint64_t r = fx_record(0);
        fx_set_shaders(B_CODE, B_CTL);
        cs(JUNK, JUNK_CTL, 7);   // (its memory used again: another compute program, 7 storage buffers)
        fx_submit(r);
        replay_until(1);
        const CsLayout l = cs_layout(state);   // (asked before its code is lowered: the kept bytes' control section)
        draws(D_TAG, D_CTL_TAG, "the first dispatch after the release", 5);
        CHECK(l.ssbo == 3, "FAIL: own code: the first dispatch after the release lays program %#llx's buffers out for %u storage "
              "buffers, its control section at the release had 3", (unsigned long long)p, l.ssbo);
        if (!fails) std::printf("PASS: %s: a kept compute program's layout is its kept control section's\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "cs_torn") || !std::strcmp(k, "cs_rewritten")) {
        const bool torn = !std::strcmp(k, "cs_torn");
        fx_stage(D_CODE, D_CTL, D_TAG, D_CTL_TAG);
        stage_type(D_CTL, 5);
        fx_mem[D_CTL + 0xb2] = 3;   // (3 storage buffers)
        const uint64_t p = fx_set_shaders(D_CODE, D_CTL);
        const uint64_t r = fx_record(0);
        fx_submit(r);
        replay_until(1);
        draws(D_TAG, D_CTL_TAG, "the first dispatch", 5);
        CHECK(cs_layout(state).ssbo == 3, "FAIL: the first dispatch's layout is not its control section's");
        if (torn)
            std::memset(fx_mem + D_CTL, 0, 4);   // (its control section written: no longer one, its read at the release fails)
        else
            fx_mem[D_CTL + 0xb2] = 7;   // (its control section written, still one: the release reads 7 storage buffers)
        fx_set_shaders(B_CODE, B_CTL);   // (then the program released)
        fx_stage(D_CODE, D_CTL, JUNK, JUNK_CTL);   // (then its memory used again: another compute program, 7 storage buffers)
        stage_type(D_CTL, 5);
        fx_mem[D_CTL + 0xb2] = 7;
        for (uint64_t i = 0; i < 4098; i++) {   // (other programs' dispatches: cs_layout's cache lets the program's layout go)
            State o;
            o.prog.serial = 0x900000 + i;
            cs_layout(o);
        }
        fx_submit(r);
        replay_until(2);   // (the release, then the recording again)
        draws(D_TAG, D_CTL_TAG, "the dispatch after the release", 5);
        const CsLayout l = cs_layout(state);
        CHECK(l.ssbo == 3, "FAIL: own code: the dispatch after the release lays program %#llx's buffers out for %u storage buffers, "
              "the code it runs was lowered from a control section with 3", (unsigned long long)p, l.ssbo);
        if (!fails)
            std::printf("PASS: %s: a kept compute program's layout is the control section of the code it runs (%s)\n", k,
                        torn ? "its read at the release failed" : "a control section written before the release");
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "cs_order") || !std::strcmp(k, "cs_order_live")) {   // (a dispatch's lowering, then its section written)
        const bool live = !std::strcmp(k, "cs_order_live");   // (the first look before the release: a live read)
        fx_stage(D_CODE, D_CTL, D_TAG, D_CTL_TAG);
        stage_type(D_CTL, 5);
        fx_mem[D_CTL + 0xb2] = 3;   // (3 storage buffers)
        const uint64_t p = fx_set_shaders(D_CODE, D_CTL);
        const uint64_t r = fx_record(0);
        fx_submit(r);
        replay_until(1);
        draws(D_TAG, D_CTL_TAG, "the first dispatch", 5);   // (its code lowered, its layout not asked)
        fx_mem[D_CTL + 0xb2] = 7;   // (its control section written, still one: the release reads 7 storage buffers)
        CsLayout first;
        if (live) first = cs_layout(state);   // (the first look before the release: the written section, live)
        fx_set_shaders(B_CODE, B_CTL);   // (then the program released: the replay's turn for it still to come)
        if (!live) first = cs_layout(state);   // (the first look after it: the release's bytes)
        CHECK(first.ssbo == 7, "FAIL: the first look (%s) found %u storage buffers, not the written section's 7",
              live ? "before the release" : "between the release and the replay's turn for it", first.ssbo);
        fx_submit(r);
        replay_until(2);   // (the release, then the recording again)
        draws(D_TAG, D_CTL_TAG, "the dispatch after the release", 5);
        const CsLayout l = cs_layout(state);
        CHECK(l.ssbo == 3, "FAIL: own code: the dispatch after the release lays program %#llx's buffers out for %u storage buffers, "
              "the code it runs was lowered from a control section with 3", (unsigned long long)p, l.ssbo);
        {   // (and the code the dispatch runs is that code: its control section's layout is the dispatch's)
            std::lock_guard lk(shader_mu);
            const Code *c = stage_code(5);
            CHECK(c && c->control[0xb2] == l.ssbo, "FAIL: own code: the dispatch after the release runs code whose control "
                  "section has %u storage buffers, and lays program %#llx's buffers out for %u", c ? c->control[0xb2] : 0u,
                  (unsigned long long)p, l.ssbo);
        }
        if (!fails)
            std::printf("PASS: %s: a kept compute program's layout, first asked %s, is the control section of the code it "
                        "runs after the replay's turn for its release\n", k,
                        live ? "before its release (a live read)" : "between its release and the replay's turn for it");
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "evicted")) {
        const uint64_t r = fx_record(0);
        fx_set_shaders(B_CODE, B_CTL);
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);
        replay_until(1);   // (the release, in order)
        {
            std::lock_guard lk(replay_mu);   // (4096 releases since: PR 3346's rebound no longer knows it, its bind is not noted)
            released_serials.clear(), released_order.clear();
        }
        fx_submit(r);
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the draw after the release");
        fx_kill(r);
        fx_free_dead();
        fx_submit(fx_record(0));   // (the queue's state binds the new program)
        replay_until(2);
        present();
        bool left;
        {
            std::lock_guard lk(shader_mu);
            left = codes.count(a) != 0;
        }
        CHECK(kept_n() == 0 && !left, "FAIL: own memory: program %#llx at a present once nothing binds it: %zu programs kept, its code "
              "by serial %s", (unsigned long long)a, kept_n(), left ? "left" : "gone");
        if (!fails) std::printf("PASS: %s: the code by serial goes with the kept code\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "dump")) {
        const char *dir = std::getenv("RX_VK_DUMP_STAGES");   // (the runner's, in its temporary directory)
        if (!dir) return 2;
        const auto files = [dir] {
            size_t n = 0;
            for (const auto &e : std::filesystem::directory_iterator(dir)) (void)e, n++;
            return n;
        };
        const uint64_t r = fx_record(0);
        fx_set_shaders(B_CODE, B_CTL);   // (released: kept, its bytes read)
        CHECK(files() == 0, "FAIL: own files: the read at the release wrote %zu stage dumps", files());
        fx_submit(r);
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the draw after the release");
        CHECK(files() == 1, "FAIL: own files: %zu stage dumps once the draw lowered the program's one stage, 1 wanted", files());
        if (!fails) std::printf("PASS: %s: the release writes no dump, the lowering does\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "unbound")) {
        fx_set_shaders(B_CODE, B_CTL);   // (a released: no recording bound it)
        CHECK(kept_n() == 0, "FAIL: own memory: program %#llx's code kept at its release, no recording bound it", (unsigned long long)a);
        if (!fails) std::printf("PASS: %s: nothing kept for a program no recording bound\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "rebound") || !std::strcmp(k, "rebegun")) {   // (the same command buffer binds it again)
        if (!std::strcmp(k, "rebound")) {
            const uint64_t first = fx_record(0);
            fx_kill(first);
            fx_free_dead();   // (the first recording's copy let go: its count down)
        } else {
            fx_begin_bind();   // (begun again below before its end: its count let go)
        }
        const uint64_t r = fx_record(0);
        fx_set_shaders(B_CODE, B_CTL);   // (serial a released: kept while r binds it)
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);
        present();   // (the kept code let go here unless the count says a live recording binds it)
        fx_submit(r);
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the draw after the release");
        if (!fails) std::printf("PASS: %s: a bind again by the same command buffer is counted for its new recording\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "own")) {   // (a submit's copy let go by a later submit's walk: copies_after's)
        fx_arrays(1);
        const uint64_t r = fx_record(1);
        fx_submit(r);   // (the recording itself)
        fx_arrays(2);
        fx_submit(r);   // (a copy: the first waits, the arrays changed)
        replay_until(2);
        fx_submit(r);   // (in place: the replay passed both)
        fx_arrays(3);
        const size_t before = fx_ndead();
        fx_submit(r);   // (a copy again: copies_after's walk lets the first copy go, then lists this one)
        const size_t after = fx_ndead();
        const bool copied = !jobs.empty() && jobs.back().kind == JOB_SUBMIT && jobs.back().h.size() == 1 && jobs.back().h[0] != r;
        CHECK(copied && before == 1 && after == 1, "FAIL: own count: copies_after's walk let no copy go (the last submit %s; "
              "%zu copies let go before it, %zu after, 1 and 1 wanted)", copied ? "copied" : "did not copy", before, after);
        fx_free_dead();   // (the next walk: nothing copies_after's walk listed is left)
        if (!fails) std::printf("PASS: %s: a copy copies_after lets go is counted down when it lets copy_lock go\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "deferred")) {   // (a release between a let-go's unlock and its count down)
        static uint64_t at;
        static int q = -1, unlocked = -1;
        static size_t held = 0;
        at = a;
        for (int i = 0; i < 300; i++) fx_kill(fx_record(0));   // (one walk lets them go: the list itself taken)
        fx_sweep();   // (EndRecording's sweep walks)
        const int many = nvn_program_bound(a);
        CHECK(many == 1, "FAIL: own count: program %#llx answered %d after 300 let-go copies' count down, 1 wanted",
              (unsigned long long)a, many);
        fx_kill(fx_record(0));   // (its copy let go at the next walk: counted down after copy_lock)
        fx_settle = [] {   // (the walk's unlock passed, the count down not yet: the release, and the look)
            if (!(unlocked = fx_copy_lock_free())) return;   // (counted down under the lock: nothing more under it)
            q = nvn_program_bound(at);
            fx_set_shaders(B_CODE, B_CTL);
            held = kept_n();
        };
        fx_free_dead();
        CHECK(!fx_settle, "FAIL: own count: no count down after the let-go's unlock");
        CHECK(unlocked == 1, "FAIL: own count: the let-go copies counted down with copy_lock held");
        CHECK(q == 2, "FAIL: own count: program %#llx answered %d between the let-go's unlock and its count down, 2 wanted",
              (unsigned long long)a, q);
        CHECK(held == 1, "FAIL: own memory: program %#llx's code not kept at its release between the let-go's unlock and its count "
              "down", (unsigned long long)a);
        const int after = nvn_program_bound(a);
        CHECK(after == 1, "FAIL: own memory: program %#llx answered %d after the count down, 1 wanted", (unsigned long long)a, after);
        if (!fails) std::printf("PASS: %s: a release before a let-go copy's count down keeps the code\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "moved")) {   // (a called recording's binds move into its caller while a present looks)
        const uint64_t called = fx_record(0);
        fx_set_shaders(B_CODE, B_CTL);   // (serial a released: kept while the called recording binds it)
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);
        fx_arm_move(called);   // (the next look: after the lists, the caller calls it and it is let go, then the counts)
        // (the look itself: a present's program_kept_drop looks twice, and its second look finds the serial on the caller)
        const int q = nvn_program_bound(a);
        CHECK(fx_moved(), "FAIL: own count: the look at program %#llx made no move between the lists and the counts",
              (unsigned long long)a);
        CHECK(q == 2, "FAIL: own count: program %#llx answered %d by a look during its recording's move into a caller, 2 wanted",
              (unsigned long long)a, q);
        present();
        fx_submit(fx_end_recording());
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the caller's draw after the release");
        if (!fails) std::printf("PASS: %s: a called recording's binds that move into its caller during a look are seen\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "midrec")) {   // (released while its recording is being made, a present before that recording's end)
        fx_begin_bind();
        fx_set_shaders(B_CODE, B_CTL);
        fx_stage(A_CODE, A_CTL, JUNK, JUNK_CTL);
        present();   // (the kept code let go here unless a recording being made lists the program)
        fx_submit(fx_end_recording());
        replay_until(1);
        draws(A_TAG, A_CTL_TAG, "the draw after the release");
        if (!fails) std::printf("PASS: %s: a recording being made at the release keeps the program's code\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "abandoned")) {
        fx_begin_bind();
        fx_record_none();   // (begun again: the bind's recording never ended)
        fx_set_shaders(B_CODE, B_CTL);
        present();   // (a recording bound it once: kept at the release, if at all, until here)
        CHECK(kept_n() == 0, "FAIL: own memory: program %#llx's code kept at a present after its release, only a recording never ended "
              "bound it", (unsigned long long)a);
        if (!fails) std::printf("PASS: %s: a recording begun again lets its binds go\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "filter") || !std::strcmp(k, "filter_off")) {   // (rec_prog's filter: with the switch at 0, none)
        const char* sw = std::getenv("HOS_NVN_PROG_KEEP");
        const bool on = !sw || std::strcmp(sw, "0");
        const uint64_t sd[2] = {B_CODE, B_CTL};
        fx_set_shaders_obj(PROG2_G, 1, sd);   // (the second program, a serial of its own)
        fx_begin_bind();   // (3 binds of 2 programs in one recording)
        fx_bind_more(PROG_G);
        fx_bind_more(PROG2_G);
        uint64_t list = 0;
        uint32_t n = 0, cap = 0;
        size_t slot = 0;
        fx_list(&list, &n, &cap, &slot);
        CHECK(slot < 64 * sizeof(uint64_t), "FAIL: own memory: a command buffer's slot is %zu bytes: rec_prog's filter is in it, "
              "with HOS_NVN_PROG_KEEP=0 too", slot);
        if (on)
            CHECK(n == 2, "FAIL: own count: 3 binds of 2 programs listed %u serials on the recording, 2 wanted (the filter)", n);
        else
            CHECK(!list && !cap, "FAIL: own memory: with HOS_NVN_PROG_KEEP=0 a recording's binds made a list (%u serials, %u "
                  "words and its filter)", n, cap);
        fx_end_recording();
        fx_list(&list, &n, &cap, &slot);
        CHECK(n == 0, "FAIL: own count: %u serials still listed after the recording's end", n);
        if (!fails) std::printf("PASS: %s: %s\n", k, on ? "a program bound again is listed once" : "with the switch at 0 a "
                                "command buffer has no list and no filter");
        return fails ? 1 : 0;
    }
    std::fprintf(stderr, "unknown case %s\n", k);
    return 2;
}
'''

# (case, environment, None: it passes, or the failure it must show: "FAIL: own code" or "FAIL: own memory")
KEEP_OFF = {"HOS_NVN_PROG_KEEP": "0"}
DUMP = {"RX_VK_DUMP_STAGES": "@DUMP@"}   # (a directory of its own in the check's temporary one, made for the run)
CASES = [
    ("reuse", {}, None), ("reuse", KEEP_OFF, "code"),
    ("drawn", {}, None), ("drawn", KEEP_OFF, "code"),
    ("copy", {}, None), ("copy", KEEP_OFF, "code"),
    ("inline", {}, None), ("inline", KEEP_OFF, "code"),
    ("race", DUMP, None), ("race", KEEP_OFF, "code"),
    ("queue", {}, None), ("queue", KEEP_OFF, "code"),
    ("torn", {}, None), ("torn", KEEP_OFF, "code"),
    ("partial", {}, None), ("partial", KEEP_OFF, "code"),
    ("gone", {}, None), ("gone", KEEP_OFF, "code"),
    ("gone_zero", {}, None), ("gone_zero", KEEP_OFF, "code"),
    ("gone_during", {}, None), ("gone_during", KEEP_OFF, "code"),
    ("gone_remap", {}, None), ("gone_remap", KEEP_OFF, "code"),
    ("vmap", {}, None), ("vmap", KEEP_OFF, "code"),
    ("collide", {}, None), ("collide", KEEP_OFF, "code"),
    ("shared", {}, None), ("shared", KEEP_OFF, None),
    ("compute", {}, None), ("compute", KEEP_OFF, "code"),
    ("cs_torn", {}, None), ("cs_torn", KEEP_OFF, "code"),
    ("cs_rewritten", {}, None), ("cs_rewritten", KEEP_OFF, "code"),
    ("cs_order", {}, None), ("cs_order", KEEP_OFF, "code"),
    ("cs_order_live", {}, None), ("cs_order_live", KEEP_OFF, "code"),
    ("evicted", {}, None), ("evicted", KEEP_OFF, "code"),
    ("dump", DUMP, None),
    ("unbound", {}, None), ("unbound", KEEP_OFF, None),
    ("abandoned", {}, None), ("abandoned", KEEP_OFF, None),
    ("rebound", {}, None), ("rebound", KEEP_OFF, "code"),
    ("rebegun", {}, None), ("rebegun", KEEP_OFF, "code"),
    ("midrec", {}, None), ("midrec", KEEP_OFF, "code"),
    ("moved", {}, None),   # (no KEEP_OFF run: nothing kept, no look, the move is never made)
    ("deferred", {}, None), ("deferred", KEEP_OFF, "count"),
    ("own", {}, None),   # (no KEEP_OFF run: nothing listed, nothing to count down)
    ("filter", {}, None), ("filter_off", KEEP_OFF, None),   # (rec_prog's filter: listed once; at 0, none in a slot)
]
# (left out of every run's environment: every host and renderer switch, HOS_NVN_NO_SWEEP's kind too, and the dumps, which
# would write outside the temporary directory)
SWITCHES = ("HOS_", "RX_VK_")
# (the broken builds, one per change: an anchor of the cut sources, the host's or the renderer's, what replaces it, the case that
# must fail on that build and the failure it must show)
HOOK = "    if (fx_settle) { void (*f)(void) = fx_settle; fx_settle = NULL; f(); }\n"   # (copy_unlock_let_go's, sources())
BROKEN = [
    ("    if (r->nprogs) memset(r->progs - PSEEN, 0, PSEEN * sizeof *r->progs);   /* (rec_prog's: the next recording counts its own) */\n",
     "", "rebound", "code"),
    ("    memset(r->progs - PSEEN, 0, PSEEN * sizeof *r->progs);   /* (rec_prog's: begun again, its binds are listed anew) */\n", "",
     "rebegun", "code"),
    ("uint32_t nprogs, cap_progs; SRWLOCK plock; } cmd_rec;",   # (the filter in every slot again)
     "uint32_t nprogs, cap_progs; uint64_t in_slot[64]; SRWLOCK plock; } cmd_rec;", "filter_off", "memory"),
    ("if (keep_on && r->prog.serial) rec_prog(cmd_host(o), r->prog.serial);",   # (listed with the switch at 0)
     "if (r->prog.serial) rec_prog(cmd_host(o), r->prog.serial);", "filter_off", "memory"),
    ("    if (r->progs && (r->progs - PSEEN)[h] == serial) return;\n", "", "filter", "count"),   # (the filter never asked)
    ("    progs_count(r->progs, r->nprogs, 1);   /* (before the list empties", "    (void)0;   /* (before the list empties", "rebound",
     "code"),
    ("        if (recording_lists(serial)) return 2;", "        (void)recording_lists;", "midrec", "code"),
    ("    if (pre->nprogs) __atomic_fetch_add(&prog_moved, 1, __ATOMIC_SEQ_CST);", "    (void)0;", "moved", "count"),
    ("if (keep_on && r->prog.serial) rec_prog(cmd_host(o), r->prog.serial);", "(void)keep_on;", "reuse", "code"),
    ("flatten(r->seg, (size_t)(r->cur - r->seg), r->progs, r->nprogs);", "flatten(r->seg, (size_t)(r->cur - r->seg), NULL, 0);",
     "reuse", "memory"),
    ("    rec_progs_let_go(r);   /* (a recording begun again", "    (void)r;   /* (a recording begun again", "abandoned", "memory"),
    ("for (uint32_t i = 0; i < pre->nprogs; i++) rec_prog(r, copy_progs(pre)[i]);", "(void)0;", "inline", "code"),
    ("    if (n) progs_count(s, n, -1);", "    (void)s;", "reuse", "memory"),
    ("    free_dead_copies(0);\n    const uint64_t after = rx_nvn_pushed() + held_count();\n    size_t swept = 0;\n",   # (the sweep's)
     "    free_dead_copies(0);\n    progs_count(let_go, nlet_go, -1), nlet_go = 0;\n"
     "    const uint64_t after = rx_nvn_pushed() + held_count();\n    size_t swept = 0;\n", "deferred", "count"),
    ("    copy_unlock_let_go();\n}\n/* The mark of each recording",   # (copies_after's: copy_lock let go raw)
     "    ReleaseSRWLockExclusive(&copy_lock);\n}\n/* The mark of each recording", "own", "count"),
    ("            ncopies--;\n        }\n    }\n    copy_unlock_let_go();\n",   # (release_copies': before its drain)
     "            ncopies--;\n        }\n    }\n    progs_count(let_go, nlet_go, -1), nlet_go = 0;\n    copy_unlock_let_go();\n",
     "deferred", "count"),
    ("    ReleaseSRWLockExclusive(&copy_lock);\n%s    if (n) progs_count(s, n, -1);\n" % HOOK,
     "%s    if (n) progs_count(s, n, -1);\n    ReleaseSRWLockExclusive(&copy_lock);\n" % HOOK, "deferred", "count"),
    ("                memcpy(let_go + nlet_go, copy_progs(dead[i].p), k * sizeof *let_go);\n                nlet_go += k;\n",
     "                progs_count(copy_progs(dead[i].p), k, -1);\n", "deferred", "count"),
    ("    progs_count(copy_progs(pre), pre->nprogs, 1);", "    (void)0;", "copy", "code"),
    ("if (!p || !host->nvn_program_bound(p->serial)) return r;", "if (!p) return r;", "unbound", "memory"),
    ("k != kept.end() && k->second.lowered.empty()) k->second.lowered = it->second;", "false) (void)0;", "drawn", "code"),
    ("        if (c && c->stage == stage) return std::memcpy(ctl, c->control.data(), kControlSize), 1;\n", "        (void)c;\n", "cs_torn",
     "code"),
    ("    for (const SharedCode& c : it->second.lowered)   //",   # (the kept bytes' control section before the code's)
     "    for (const StageBytes& b : it->second.bytes) {\n        uint16_t st = 0;\n        std::memcpy(&st, b.control.data() + 0x56, 2);\n"
     "        if (st == stage) return std::memcpy(ctl, b.control.data(), kControlSize), 1;\n    }\n"
     "    for (const SharedCode& c : it->second.lowered)   //", "cs_rewritten", "code"),
    ("    code.control = bytes.control;\n", "", "cs_rewritten", "code"),   # (no control section with the code)
    ("    if (held) cs_layout_forget(p->serial);", "    (void)held;", "cs_order", "code"),   # (not let go at the turn)
    ("    if (held) cs_layout_forget(p->serial);", "    (void)held;", "cs_order_live", "code"),
    ("        if (!it->second.lowered.empty()) return v = it->second.lowered, true;\n",   # (the release's bytes lowered past the
     "        if (false) return v = it->second.lowered, true;\n", "cs_order", "code"),   # kept code: the layout the kept code's)
    ("return host->nvn_program_bound(s) == 2 || bound(s); };", "return true; };", "reuse", "memory"),
    ("return host->nvn_program_bound(s) == 2 || bound(s); };", "return host->nvn_program_bound(s) == 2; };", "queue", "code"),
    ("return host->nvn_program_bound(s) == 2 || bound(s); };", "return host->nvn_program_bound(s) || bound(s); };", "queue",
     "memory"),
    ("    while (had < serial && !__atomic_compare_exchange_n(seen, &had, serial, 1, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {}",
     "    (void)had;", "queue", "code"),
    ("const ProgramKept k = program_keep(p);", "const ProgramKept k{};", "reuse", "code"),
    ("const KeptDropped d = program_kept_drop(bound_now);", "const KeptDropped d{};", "reuse", "memory"),
    ("bool kept_codes(uint64_t serial, std::vector<SharedCode>& v) {   // (shader_mu held)",
     "bool kept_codes(uint64_t serial, std::vector<SharedCode>& v) { return false;   // (shader_mu held)", "reuse", "code"),
    ("        if (!kept_codes(s.prog.serial, v))\n", "        if (true)\n", "race", "code"),
    ("read.push_back(std::move(b));", "lower_stage(b), read.push_back(std::move(b));", "race", "code"),   # (lowered as read)
    ("    progs_count(copy_progs(pre), pre->nprogs, 1);\n    uint8_t *copy = flatten(p, (size_t)pre->bytes - sizeof *pre, "
     "copy_progs(pre), pre->nprogs);\n",
     "    uint8_t *copy = flatten(p, (size_t)pre->bytes - sizeof *pre, copy_progs(pre), pre->nprogs);\n"
     "    progs_count(copy_progs(pre), pre->nprogs, 1);\n", "copy", "count"),
    ("            r.unread++;\n            continue;", "            return r;", "partial", "code"),
    ("__ATOMIC_ACQUIRE) >= serial;", "__ATOMIC_ACQUIRE) == serial;", "collide", "code"),
    ("    while (had < serial && !__atomic_compare_exchange_n(seen, &had, serial, 1, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {}",
     "    __atomic_store_n(seen, serial, __ATOMIC_RELEASE);", "collide", "code"),
    ("int kept_control(uint64_t serial, uint16_t stage, uint8_t* ctl) {\n    std::lock_guard lk(kept_mu);",
     "int kept_control(uint64_t serial, uint16_t stage, uint8_t* ctl) {\n    return -1;\n    std::lock_guard lk(kept_mu);", "compute",
     "code"),
    ("read_stage_bytes(p->sd[i], b, host->nvn_gpu_snapshot)", "read_stage_bytes(p->sd[i], b, host->gpu_read)", "gone", "code"),
    ("    AcquireSRWLockShared(&vmap_lock);\n    while (ok && n) {",   # (the copy's pieces under a lock of their own: none)
     "    SRWLOCK fx_own = SRWLOCK_INIT;\n#define vmap_lock fx_own\n    AcquireSRWLockShared(&vmap_lock);\n    while (ok && n) {", "vmap",
     "code"),
    ("        d += k, gpu += k, n -= k;\n    }\n    ReleaseSRWLockShared(&vmap_lock);",   # (the lock per piece)
     "        d += k, gpu += k, n -= k;\n        ReleaseSRWLockShared(&vmap_lock);\n        if (n) AcquireSRWLockShared(&vmap_lock);\n    }",
     "vmap", "code"),
    ("k = (uint64_t)m->run[i] * VPAGE - in;", "k = n;", "vmap", "code"),   # (the whole length from the first page)
    ("(size_t)((s * 0x9E3779B97F4A7C15ull) >> 32) & (prog_cap - 1); }\n"   # (counted by slot: another serial's count answers)
     "static prog_ref *prog_at(uint64_t s) {   /* (prog_lock held) */\n    if (prog_cap)\n"
     "        for (size_t i = prog_home(s);; i = (i + 1) & (prog_cap - 1)) {\n            if (prog_tab[i].serial == s) return",
     "(size_t)((s % PROG_SLOTS * 0x9E3779B97F4A7C15ull) >> 32) & (prog_cap - 1); }\n"
     "static prog_ref *prog_at(uint64_t s) {   /* (prog_lock held) */\n    if (prog_cap)\n"
     "        for (size_t i = prog_home(s);; i = (i + 1) & (prog_cap - 1)) {\n"
     "            if (prog_tab[i].serial % PROG_SLOTS == s % PROG_SLOTS) return", "shared", "memory"),
    ("ok = g && !hos_pages_given_back(g, k) && hos_mem_copy_out(g, d, k) && !hos_pages_given_back(g, k);",
     "ok = g && hos_mem_copy_out(g, d, k);", "gone_zero", "code"),   # (a read that succeeds taken as the game's bytes)
    ("ok = g && !hos_pages_given_back(g, k) && hos_mem_copy_out(g, d, k) && !hos_pages_given_back(g, k);",
     "ok = g && !hos_pages_given_back(g, k) && hos_mem_copy_out(g, d, k);", "gone_during", "code"),   # (no look after the copy)
    ("ok = g && !hos_pages_given_back(g, k) && hos_mem_copy_out(g, d, k) && !hos_pages_given_back(g, k);",
     "ok = g && hos_mem_copy_out(g, d, k) && !hos_pages_given_back(g, k);", "gone_remap", "code"),   # (no look before it)
    ("read.push_back(std::move(b));", "dump_stage_bytes(b), read.push_back(std::move(b));", "race", "files"),   # (dumped as read)
    ("    for (const StageBytes& b : it->second.bytes) {\n        uint16_t st = 0;",   # (no kept bytes' control section)
     "    for (const StageBytes& b : std::vector<StageBytes>{}) {\n        uint16_t st = 0;", "compute", "code"),
    ("        codes.erase(it->first);\n", "", "evicted", "memory"),
    ("    bytes.key = code_key(bytes.control.data(), bytes.area.data(), end);\n    return true;",
     "    bytes.key = code_key(bytes.control.data(), bytes.area.data(), end);\n    void dump_stage_bytes(const StageBytes&);\n"
     "    dump_stage_bytes(bytes);\n    return true;", "dump", "files"),
]


def sources():
    nvn = (ROOT / "host" / "nvn_native.c").read_text(encoding="utf-8")
    sh = (ROOT / "gpu" / "vk" / "vk_shader.cpp").read_text(encoding="utf-8")
    shh = (ROOT / "gpu" / "vk" / "vk_shader.h").read_text(encoding="utf-8")
    bank = (ROOT / "gpu" / "vk" / "vk_bank.cpp").read_text(encoding="utf-8")
    vk = (ROOT / "gpu" / "vk" / "vk_replay.cpp").read_text(encoding="utf-8")
    types = "\n".join((between(nvn, "#define OP_RESERVE", "\n"), between(nvn, "typedef struct { uint64_t owner;", "\n#define CMD_CHUNK_BITS")))
    parts = [
        between(nvn, "#define NV(name)", "\n"),
        between(nvn, "#define NVN_OBJ_MIN", "\n"),
        block(nvn, "static void *gw(uint64_t a, uint64_t n) {"),
        between(nvn, "#define P(i) ", "#define BOOL(i)"),   # (P, PN, I, U32, U64)
        between(nvn, "#define CB(p) ", "\n"),
        block(nvn, "NV(nvnProgramFinalize) {"),
        block(nvn, "static int set_shaders(nvn_prog *o, int n, const uint8_t *sd, int stride) {"),
        between(nvn, "NV(nvnProgramSetShaders)", "\n"),
        # (the copies: their lock, prefix, the dead list and the programs' serials; flatten; the held submits)
        between(nvn, "typedef struct rec_node", "static SRWLOCK copy_lock"),   # (release_copies' buckets)
        between(nvn, "static SRWLOCK copy_lock", "/* (longshot) The live handles"),
        between(nvn, "static uint64_t dead_first", "/* Copies whose control memory"),   # (free_dead_copies, release_copies)
        between(nvn, "#define COPY_MARK", "static size_t sweep_overwritten_copies(void) {"),   # (the sweep's)
        block(nvn, "static size_t sweep_overwritten_copies(void) {"),
        block(nvn, "static void put_hdr("),
        block(nvn, "static void cmd_reserve_rec("),
        block(nvn, "static uint8_t *cmd_alloc("),
        block(nvn, "static void hw_fix("),
        block(nvn, "static uint8_t *flatten("),
        block(nvn, "static uint8_t *recording_copy("),
        "static void check_handle(uint64_t h);",
        between(nvn, "typedef struct { int n; uint64_t h[64]", "NV(nvnQueueFenceSync)"),   # (the held submits)
        block(nvn, "NV(nvnCommandBufferBeginRecording) {"),
        block(nvn, "static void inline_recording(nvn_cmd *o, uint64_t h) {"),
        block(nvn, "static void *rec(nvn_cmd *o, uint32_t op, size_t payload) {"),
        between(nvn, "#define REC(o, OP, T)", "\n"),
        between(nvn, "#define RECN(o, OP, T, ARR, N)", "\n"),
        block(nvn, "NV(nvnCommandBufferBindProgram) {"),
        block(nvn, "static const void *bind_span(Ctx *c, int i, int n, size_t elem) {"),
        block(nvn, "static void bind_handles("),
        block(nvn, "static const uint64_t *bind_array(Ctx *c) {"),
        between(nvn, "NV(nvnCommandBufferBindSeparateTexturesDeferred)", "\n"),
        between(nvn, "/* ---- submit ---- */", "/* ---- window ---- */"),   # (resolve_deferred to nvnQueueSubmitCommands)
        between(nvn, "#define VPAGE", "static uint64_t next_vbase"),   # (VBASE, the virtual pools' maps and their lock)
        block(nvn, "int nvn_gpu_snapshot("),   # (last: a broken build renames its lock to the end)
    ]
    posix = (ROOT / "host" / "posix" / "win32_posix.c").read_text(encoding="utf-8")
    settle = "    if (n) progs_count(s, n, -1);"   # (copy_unlock_let_go's: after the unlock, before the count down)
    parts = [x.replace(settle, HOOK + settle) for x in parts]
    if sum(x.count("fx_settle = NULL; f();") for x in parts) != 1:
        raise SystemExit("test_nvn_program_keep: copy_unlock_let_go's count down is not in the cut sources once")
    down = "static void progs_count(const uint64_t *s, size_t n, int32_t d) {"   # (every count down: copy_lock not held)
    parts = [x.replace(down, down + "\n    if (d < 0 && !fx_copy_lock_free()) fx_down_locked();") for x in parts]
    if sum(x.count("fx_down_locked();") for x in parts) != 1:
        raise SystemExit("test_nvn_program_keep: progs_count is not in the cut sources once")
    walk = "static void free_dead_copies(int own_only) {"   # (a walk's start: nothing of an earlier walk still listed)
    parts = [x.replace(walk, walk + "\n    if (nlet_go) fx_left_behind();", 1) for x in parts]
    if sum(x.count("fx_left_behind();") for x in parts) != 1:
        raise SystemExit("test_nvn_program_keep: free_dead_copies is not in the cut sources once")
    hook = "        AcquireSRWLockShared(&prog_lock);\n        const prog_ref *e = prog_at(serial);"   # (nvn_program_bound's)
    parts = [x.replace(hook, "        if (fx_between) { void (*f)(void) = fx_between; fx_between = NULL; f(); }\n" + hook)
             for x in parts]
    if sum(x.count("fx_between = NULL; f();") for x in parts) != 1:
        raise SystemExit("test_nvn_program_keep: nvn_program_bound's look at the counts is not in the cut sources once")
    host = (HOST.replace("@TYPES@", types).replace("@NVN@", "\n".join(parts))
            .replace("@POSIX@", block(posix, "void InitializeCriticalSection(CRITICAL_SECTION *cs) {")))
    head = "\n".join((
        between(sh, "constexpr uint32_t kControlMagic", "/// A stage's package"),   # (the control section's constants, hash_bytes)
        block(sh, "bool control_end("),
        block(sh, "uint64_t code_key("),
        block(sh, "struct StageBytes {") + ";",
        block(sh, "bool read_stage_bytes("),
        block(sh, "void dump_stage_bytes("),
        between(sh, "using SharedCode =", "\n"),
        between(shh, "struct ProgramKept {", "/// a kept program's control section"),
    ))
    lower = block(sh, "SharedCode lower_stage(")
    codes = "\n".join((between(sh, "std::unordered_map<uint64_t, std::vector<SharedCode>> codes;", "const Shader::Profile& profile()"),
                       block(sh, "const std::vector<SharedCode>& codes_of(")))
    released = "\n".join(block(sh, m) for m in ("void program_released(const nvn_prog* p) {", "ProgramKept program_keep(",
                                                "int kept_control(", "KeptDropped program_kept_drop("))
    replay = (REPLAY.replace("@SHADER_HEAD@", head).replace("@LOWER@", lower).replace("@CODES@", codes)
              .replace("@RELEASED@", released)
              .replace("@BANK@", between(bank, "struct CsLayout {", "/// (EvilOOT) where the bound compute program's storage"))
              .replace("@PAYLOAD@", between(vk, "[[gnu::noinline, gnu::cold]] void payload_short(", "int64_t st_barriers")
                                       + between(vk, "/// (longshot) A released program", "/// The state ops"))
              .replace("@DO_RELEASED@", block(vk, "void do_program_released(const nvn_prog* p) {"))
              .replace("@LOCKED@", block(vk, "void program_released_locked(const nvn_prog* p) {"))
              .replace("@PROGRAM@", block(vk, "case NOP_BIND_PROGRAM: {")))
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
    with tempfile.TemporaryDirectory(prefix="nvn-program-keep-") as tmp:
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
        runs = [(c, e, x, "host") for c, e, x in CASES]
        passing_env = {}
        for c, e, x in CASES:
            if x is None:
                passing_env.setdefault(c, e)
        for i, (old, new, case, kind) in enumerate(BROKEN):
            if host.count(old) + replay.count(old) != 1:
                raise SystemExit("test_nvn_program_keep: a broken build's anchor is not in the cut sources once: %r" % old)
            name = "broken build %d (%s)" % (i + 1, old.strip()[:48])
            objs = ([cc("broken%d.c" % i, host.replace(old, new)), replay_o] if old in host
                    else [host_o, cc("broken%d.cpp" % i, replay.replace(old, new))])
            exes[name] = link("broken%d" % i, objs)
            runs.append((case, passing_env[case], kind, name))
        for i, (case, env_set, expect, build) in enumerate(runs):
            env = {k: v for k, v in os.environ.items() if not k.upper().startswith(SWITCHES)}
            for k, v in env_set.items():
                if v == "@DUMP@":
                    v = str(t / ("dump%d" % i))
                    os.mkdir(v)
                env[k] = v
            r = subprocess.run([str(exes[build]), case], env=env, capture_output=True, text=True, timeout=60)
            out = (r.stdout + r.stderr).strip()
            tag = case + "".join(" %s=%s" % kv for kv in env_set.items()) + ("" if build == "host" else " " + build)
            want = "FAIL: own %s" % expect if expect else None
            bad = []
            if not expect and r.returncode:
                bad.append("failed (exit %d)" % r.returncode)
            if expect and r.returncode != 1:
                bad.append("the broken path passed (exit %d): the case does not see it" % r.returncode)
            if expect and want not in out:
                bad.append("the broken path failed, but not on the program's own %s" % expect)
            if bad:
                failed.append(tag)
                print("FAIL: %s: %s\n%s" % (tag, "; ".join(bad), out))
            else:
                print("%s: %s" % (tag, "passes" if not expect else
                                  "fails as it must: " + next(line for line in out.splitlines() if want in line)))
    if failed:
        raise SystemExit("test_nvn_program_keep: FAILED %d of %d: %s" % (len(failed), len(runs), ", ".join(failed)))
    print("PASS: a released program keeps its code for the recordings that bind it, and only for them (%d runs)" % len(runs))


if __name__ == "__main__":
    main()

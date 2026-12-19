// gpu/vk/vk_replay.cpp's NOP_BIND_PROGRAM and NOP_BIND_TEX cases and the programs bound after their release (cut), over
// the host's queue (submit_own_host.c): each case's replay checks that a submission replays its own submit's binds.
#include <algorithm>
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
void fx_bufs(uint64_t k);
void fx_call(uint64_t h, void (*during)(void));
int fx_slots_taken(void);
void fx_slots_fill(int on);
long fx_readers_over(void);
uint64_t fx_inline_hw(void);
const uint8_t *fx_draws(int copy, uint64_t *direct, uint64_t *inlined, uint64_t first, uint64_t second);
const uint8_t *fx_pause_stack(uint64_t page);
uint64_t fx_big(size_t bytes, int prog, uint8_t **seg, size_t *cap, size_t *n, int *calls, uint8_t *snap, size_t snap_cap);
uint8_t *fx_seg(size_t *cap);
size_t fx_handle_bytes(uint64_t h);
unsigned fx_handle_progs(uint64_t h, uint64_t *first);
int fx_handle_class(uint64_t h);
int fx_handle_inline_node(uint64_t h);
int fx_release_end_like(uint64_t h);
uint64_t fx_handle_serial(uint64_t h, unsigned i);
uint64_t fx_tail(int k, uint8_t **seg, size_t *cap, size_t *n, size_t *left, uint8_t *snap, size_t snap_cap);
uint64_t fx_small_taken(void);
extern void *fx_last_put;
size_t fx_prefix(void);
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
struct KeptDropped {   // (HOS_NVN_PROG_KEEP's kept code: host/tests/nvn/program_keep.cpp)
    size_t programs = 0, bytes = 0, now = 0;
};
static KeptDropped program_kept_drop(bool (*)(uint64_t)) { return {}; }
struct DrawArgs {
    int prim = 0, first = 0, count = 0, base_instance = 0, instances = 0, itype = 0, base_vertex = 0;
    uint64_t ibuf = 0;
    bool indexed = false;
    uint64_t pause_body = 0;
};
struct State {
    bool render_enabled = true, raster_discard = false;
    int samples_passed = 0, draws = 0;
    DrawArgs args[4]{};
    nvn_prog prog{};
    bool has_prog = false;
    uint64_t bind_gen = 0;
    uint64_t tex[kNvnStages][128]{}, samp[kNvnStages][128]{}, img[kNvnStages][32]{};
    uint64_t tex_gen[kNvnStages]{};
    NVNbufferRange bufs[2]{};   // (the fixture's: the deferred ranges as the replay found them in the record)
};
static void occ_take(State &, DrawArgs &) {}
static void draw(int, State &s, const DrawArgs &d) {
    if (s.draws < 4) s.args[s.draws] = d;
    ++s.draws;
}
static State state;   // (the replay's: the default queue's state and the others')
static std::unordered_map<uint64_t, State> qstates;
#include "cut/nvn_own_replay_head.inc"
static constexpr bool kReal = true;   // (apply_state<true>: the replay, not plan_run's walk ahead of it)
static void replay(const uint8_t *p, State &s) {
    const int cmd = 0;
    for (;;) {
        nvn_op_hdr h;
        std::memcpy(&h, p, sizeof h);
        if (h.op == NOP_END) return;
        const uint8_t *a = p + 8;
        const uint32_t avail = h.size - 8;
        const uint32_t op = h.op;   // (apply_state's name for it)
        switch (h.op) {
#include "cut/nvn_own_replay_cases.inc"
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

// (HOS_NVN_REC_HANDOVER) A finished recording's records as the replay walks them: BEGIN, `calls` deferred binds of the two kinds
// in turn (after a program bind when prog), END, n bytes in all
static bool walk_big(const uint8_t *p, size_t n, int calls, bool prog) {
    nvn_op_hdr h;
    size_t at = 0;
    int k = 0, binds = 0;
    for (;; k++) {
        if (at + sizeof h > n) return false;
        std::memcpy(&h, p + at, sizeof h);
        const uint32_t want = k == 0 ? NOP_BEGIN : (prog && k == 1) ? NOP_BIND_PROGRAM : h.op == NOP_END ? NOP_END
                              : (binds % 2 == 0 ? NOP_BIND_TEX : NOP_BIND_BUFS);
        if (h.op != want || h.size < 8 || (h.size & 7)) return false;
        at += h.size;
        if (h.op == NOP_END) return at == n && binds == calls;
        if (h.op == NOP_BIND_TEX || h.op == NOP_BIND_BUFS) binds++;
    }
}
static int handover_case(const char *k) {
    const bool on = env_on_or("HOS_NVN_REC_HANDOVER", 1);
    static uint8_t snap[1 << 18], snap2[1 << 18];
    if (!std::strcmp(k, "handover-small")) {   // (a recording that fills little of its block: copied, the block kept)
        const uint64_t a = fx_small_taken();
        size_t cap0 = 0;
        uint8_t *seg0 = fx_seg(&cap0);
        const uint64_t b = fx_small_taken();
        size_t cap1 = 0;
        CHECK(a != reinterpret_cast<uint64_t>(seg0) && b != reinterpret_cast<uint64_t>(seg0) && fx_seg(&cap1) == seg0 && cap1 == cap0,
              "FAIL: a small recording was handed over (the command buffer's block changed)");
        if (!fails) std::printf("log: copied\n");
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "handover-node-fallback")) {   // (handed over with room for serials but < sizeof(rec_node) tail space)
        nvn_prog *p = fx_prog();
        p->magic = 0x474f5250, p->nstage = 2, p->sd[0] = {0x7000, 0x8000}, p->sd[1] = {0x7100, 0x8100};
        uint8_t *seg = nullptr;
        size_t cap = 0, n = 0, left = 0;
        const uint64_t h = fx_tail(2, &seg, &cap, &n, &left, snap, sizeof snap);
        CHECK(cap == 65536u && left >= 16 && left < 16 + 32 && n > cap / 4,
              "FAIL: the setup: %zu bytes in a block of %zu, %zu left", n, cap, left);
        const bool handed = h == reinterpret_cast<uint64_t>(seg);
        std::printf("log: %s\n", handed ? "handed over" : "copied");
        CHECK(handed == on, "FAIL: expected %s for tight-tail recording", on ? "handed over" : "copied");
        CHECK(fx_handle_inline_node(h) == (on ? 0 : 1),
              "FAIL: inline rec_node flag was %d, expected %d", fx_handle_inline_node(h), on ? 0 : 1);
        fx_call(h, nullptr);   // exercises lazy recording_hw_bytes() when handed over
        fx_submit(h);
        const int was_inline = fx_release_end_like(h);   // production recording_node_alloc(): heap when handed over, inline when copied
        CHECK(was_inline == (on ? 0 : 1),
              "FAIL: production recording_node_alloc inline=%d, expected %d", was_inline, on ? 0 : 1);
        fx_replayed = fx_pushed;
        const int f0 = fx_frees;
        fx_free_dead();
        CHECK(fx_frees == f0 + 1, "FAIL: tight-tail recording was not freed cleanly after submit+retire (%d vs %d)", fx_frees, f0 + 1);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "handover-tail")) {   // (no room after the records for the serials: copied, the block kept)
        nvn_prog *p = fx_prog();
        p->magic = 0x474f5250, p->nstage = 2, p->sd[0] = {0x7000, 0x8000}, p->sd[1] = {0x7100, 0x8100};
        uint8_t *seg = nullptr;
        size_t cap = 0, n = 0, left = 0;
        const uint64_t h = fx_tail(8, &seg, &cap, &n, &left, snap, sizeof snap);
        CHECK(cap == 65536u && left < 8 * 8 && n > cap / 4, "FAIL: the setup: %zu bytes in a block of %zu, %zu left", n, cap, left);
        const bool handed = h == reinterpret_cast<uint64_t>(seg);
        std::printf("log: %s\n", handed ? "handed over" : "copied");
        CHECK(!handed, "FAIL: a recording with %zu bytes left after it for 64 bytes of serials was handed over", left);
        CHECK(fx_handle_bytes(h) == n && !std::memcmp(reinterpret_cast<const uint8_t *>(h), snap, n),
              "FAIL: the copy's %zu bytes are not the recording's %zu", fx_handle_bytes(h), n);
        uint64_t first = 0;
        const unsigned np = fx_handle_progs(h, &first);
        CHECK(np == 8, "FAIL: the copy lists %u program serials, not 8", np);
        for (unsigned i = 0; i < np && i < 8; i++)
            CHECK(fx_handle_serial(h, i) == 0x101 + i, "FAIL: the copy's serial %u is %#llx", i,
                  (unsigned long long)fx_handle_serial(h, i));
        size_t cap1 = 0;
        CHECK(fx_seg(&cap1) == seg && cap1 == cap, "FAIL: the command buffer's block changed at the end");
        const int frees0 = fx_frees;
        fx_release(h);
        fx_free_dead();
        CHECK(fx_frees == frees0 + 1 && fx_last_put == static_cast<void *>(reinterpret_cast<uint8_t *>(h) - fx_prefix()),
              "FAIL: %d blocks given back after the release, the last %p, the copy's block %p", fx_frees - frees0, fx_last_put,
              static_cast<void *>(reinterpret_cast<uint8_t *>(h) - fx_prefix()));
        if (!fails) std::printf("PASS: %s\n", k);
        return fails ? 1 : 0;
    }
    const bool grow = !std::strcmp(k, "handover-grow"), prog = !std::strcmp(k, "handover-progs"), quarter = !std::strcmp(k, "handover-quarter");
    if (prog) {
        nvn_prog *p = fx_prog();
        p->magic = 0x474f5250, p->nstage = 2, p->serial = 0x11, p->sd[0] = {0x7000, 0x8000}, p->sd[1] = {0x7100, 0x8100};
    }
    fx_arrays(1);
    uint8_t *seg = nullptr;
    size_t cap = 0, n = 0;
    int calls = 0;
    // (40 KB in the first 64 KB block: more than half; 20 KB: a quarter to a half; 100 KB: the block grows once, to 128 KB, while
    // it records)
    const uint64_t h = fx_big(grow ? 100000 : quarter ? 20000 : 40000, prog, &seg, &cap, &n, &calls, snap, sizeof snap);
    const bool handed = h == reinterpret_cast<uint64_t>(seg);
    std::printf("log: %s\n", handed ? "handed over" : "copied");
    CHECK(handed == on, "FAIL: a recording of %zu bytes in a block of %zu was %s", n, cap, handed ? "handed over" : "copied");
    CHECK(cap == (grow ? 131072u : 65536u), "FAIL: the recording's block is %zu bytes", cap);
    CHECK(fx_handle_bytes(h) == n && !std::memcmp(reinterpret_cast<const uint8_t *>(h), snap, n),
          "FAIL: the handle's %zu bytes are not the recording's %zu", fx_handle_bytes(h), n);
    CHECK(walk_big(reinterpret_cast<const uint8_t *>(h), n, calls, prog), "FAIL: the handle's records are not the recording's");
    if (handed) CHECK(fx_handle_class(h) == (grow ? 17 : 16), "FAIL: the handle gives its block back as class %d", fx_handle_class(h));
    uint64_t first = 0;
    const unsigned np = fx_handle_progs(h, &first);
    CHECK(np == (prog ? 1u : 0u) && first == (prog ? 0x11u : 0u), "FAIL: the handle lists %u program serials (first %#llx)", np,
          (unsigned long long)first);
    size_t cap1 = 0;
    uint8_t *seg1 = fx_seg(&cap1);
    CHECK(cap1 == cap && (!handed || seg1 != seg), "FAIL: the command buffer's block after the end: %zu bytes, %s", cap1,
          seg1 == seg ? "the handle's" : "its own");
    // (the command buffer records again, other arrays: the first handle keeps its bytes)
    fx_arrays(2);
    uint8_t *seg2 = nullptr;
    size_t cap2 = 0, n2 = 0;
    int calls2 = 0;
    const uint64_t h2 = fx_big(30000, 0, &seg2, &cap2, &n2, &calls2, snap2, sizeof snap2);
    CHECK(!std::memcmp(reinterpret_cast<const uint8_t *>(h), snap, n) && walk_big(reinterpret_cast<const uint8_t *>(h2), n2, calls2, false),
          "FAIL: own: the command buffer's next recording wrote over the handed-over one");
    // (submitted, replayed with the arrays of its submit, released: its block goes back to the pool once the replay passed it)
    fx_submit(h);
    own(replay_job(0), 2, "the handed-over recording");
    const int frees0 = fx_frees;
    fx_release(h);
    fx_free_dead();
    CHECK(fx_frees == frees0 + 1 && fx_last_put == static_cast<void *>(reinterpret_cast<uint8_t *>(h) - fx_prefix()),
          "FAIL: %d blocks given back after the release, the last %p, the handle's block %p", fx_frees - frees0, fx_last_put,
          static_cast<void *>(reinterpret_cast<uint8_t *>(h) - fx_prefix()));
    if (!fails) std::printf("PASS: %s\n", k);
    return fails ? 1 : 0;
}

int submit_own_case(const char *k) {
    fx_open();
    if (!std::strncmp(k, "handover", 8)) return handover_case(k);
    if (!std::strcmp(k, "draws")) {
        constexpr uint64_t pages[] = {0x100000011ULL, 0, 0x200000011ULL, 0};
        for (int copy : {0, 1}) {
            uint64_t direct, inlined;
            State s;
            replay(fx_draws(copy, &direct, &inlined, pages[0], pages[2]), s);
            // Guest accounting before the marker: 32 bytes per array draw, 48/44 for the two indexed calls, 40 inlined.
            CHECK(direct == 2 * 32 + 48 + 44, "FAIL: direct draws used %llu bytes", (unsigned long long)direct);
            CHECK(inlined == 2 * (32 + 40), "FAIL: %s draws used %llu bytes", copy ? "copied" : "called",
                  (unsigned long long)inlined);
            CHECK(s.draws == 4, "FAIL: replayed %d draws", s.draws);
            for (int i = 0; i < 4; ++i) {
                const auto &d = s.args[i];
                CHECK(d.indexed == (i >= 2) && d.prim == NVN_DRAW_PRIMITIVE_TRIANGLES && d.count == 6 &&
                      d.instances == (i == 1 ? 2 : 1) && d.base_vertex == (i == 3 ? 2 : 0) &&
                      d.pause_body == pages[i], "FAIL: replayed draw %d with the wrong payload or marker", i);
            }
        }
        State s;
        replay(fx_pause_stack(pages[0]), s);
        CHECK(s.draws == 4 && !s.args[0].pause_body && !s.args[1].pause_body, "FAIL: stale marker crossed stacks");
        CHECK(!s.args[2].pause_body && s.args[3].pause_body == pages[0], "FAIL: empty draw consumed the marker");
        return fails ? 1 : 0;
    }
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
        static std::atomic<bool> writer_done{false};
        std::thread writer([] { fx_pause_next_read(); fx_submit(r); writer_done = true; });
        for (int t = 0; t < 20000 && !fx_paused_now() && !writer_done; t++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!fx_paused_now()) {   // (its submit never read the buffer array: nothing to wait for)
            std::printf("FAIL: the writer's submit did not reach its resolve's buffer read\n");
            fx_go_on();
            writer.join();
            return 1;
        }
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
    if (!std::strcmp(k, "release-resolving")) {   // (released while a resubmit reads its arrays, before it takes its token)
        static uint64_t r;
        fx_arrays(1);
        r = fx_recording();
        fx_submit(r);
        own(replay_job(0), 1, "the first submission");
        fx_bufs(2);   // (the buffers alone: the resubmit's look at the arrays reads them, before its token)
        static std::atomic<bool> writer_done{false};
        std::thread writer([] { fx_pause_next_read(); fx_submit(r); writer_done = true; });
        for (int t = 0; t < 20000 && !fx_paused_now() && !writer_done; t++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!fx_paused_now()) {   // (its submit never read the buffer array: nothing to wait for)
            std::printf("FAIL: the resubmit did not reach its look at the buffer array\n");
            fx_go_on();
            writer.join();
            return 1;
        }
        fx_release(r);   // (another thread's AddControlMemory over it, and a walk: the replay passed its last submission)
        fx_free_dead();
        const int early = fx_frees;
        fx_go_on();
        writer.join();
        CHECK(early == 0, "FAIL: own: the released recording was let go while a resubmit read it before taking its token (%d "
              "let go): the resubmit walks a block the pool hands out again", early);
        CHECK(fx_pushed == 2, "FAIL: %llu submissions pushed, not 2", (unsigned long long)fx_pushed);
        if (fails) return 1;
        const State s = replay_job(1);
        CHECK(s.tex[1][0] == 0x101 && s.bufs[0].address == 0x20000, "FAIL: own: the resubmit replays handle %#llx and range %#llx, "
              "its submit's were 0x101 and 0x20000", (unsigned long long)s.tex[1][0], (unsigned long long)s.bufs[0].address);
        fx_free_dead();
        CHECK(fx_frees == 1, "FAIL: %d blocks let go after the replay passed the resubmit, 1 wanted", fx_frees);
        if (!fails) std::printf("PASS: %s: a recording released during a resubmit's look at it is let go after its replay\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "release-called")) {   // (released while CallCommands copies it into the caller)
        static uint64_t r;
        fx_arrays(1);
        r = fx_recording();
        fx_call(r, [] { fx_release(r); fx_free_dead(); });   // (another thread's AddControlMemory over it, and a walk)
        CHECK(fx_frees == 0, "FAIL: own: the called recording was let go between CallCommands' check of it and its copy into "
              "the caller: the call copies a block the pool hands out again");
        if (fails) return 1;
        fx_free_dead();
        CHECK(fx_frees == 1, "FAIL: %d blocks let go after the call, 1 wanted", fx_frees);
        if (!fails) std::printf("PASS: %s: a recording released during a call of it is let go after the copy\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "release-inplace")) {   // (HOS_NVN_DEFER_COPY=0: released before an in-place resubmit's push)
        static uint64_t r;
        fx_arrays(1);
        r = fx_recording();
        fx_submit(r);   // (pushed, its mark that push; the replay not past it)
        fx_arrays(2);
        fx_away = [] { fx_release(r); fx_free_dead(); };   // (another thread's AddControlMemory, before the second push)
        fx_submit(r);   // (rewritten in place: no token)
        CHECK(fx_pushed == 2, "FAIL: %llu submissions pushed, not 2", (unsigned long long)fx_pushed);
        CHECK(fx_frees == 0, "FAIL: own: the released recording was let go before its in-place resubmission was pushed");
        if (fails) return 1;
        replay_job(0);   // (the replay passes the first submission alone)
        fx_free_dead();
        CHECK(fx_frees == 0, "FAIL: own: the released recording was let go once the replay passed its first submission, "
              "while its second (rewritten in place, HOS_NVN_DEFER_COPY=0) waits for the replay");
        if (fails) return 1;
        replay_job(1);
        fx_free_dead();
        CHECK(fx_frees == 1, "FAIL: %d blocks let go after the replay passed both submissions, 1 wanted", fx_frees);
        if (!fails) std::printf("PASS: %s: a recording released before its in-place resubmit's push waits for its replay\n", k);
        return fails ? 1 : 0;
    }
    if (!std::strcmp(k, "reader-slots")) {   // (a thread's slot comes back as it ends; a reader with none keeps every copy)
        static uint64_t r;
        static int taken_in, taken_next;
        static long over;
        fx_arrays(1);
        r = fx_recording();
        std::thread([] { fx_call(r, [] { taken_in = fx_slots_taken(); }); }).join();
        CHECK(taken_in == 1, "FAIL: a call took %d reader slots, 1 wanted", taken_in);
        CHECK(fx_slots_taken() == 0, "FAIL: own: a thread's reader slot stays taken after the thread ended (%d taken): every "
              "thread that calls a recording and ends leaves one, until none is left", fx_slots_taken());
        std::thread([] { fx_call(r, [] { taken_next = fx_slots_taken(); }); }).join();
        CHECK(taken_next == 1, "FAIL: own: the next thread's call found %d slots taken, 1 wanted (its own)", taken_next);
        fx_slots_fill(1);   // (every slot taken: the next thread reads with none)
        std::thread([] { fx_call(r, [] { over = fx_readers_over(); fx_release(r); fx_free_dead(); }); }).join();
        fx_slots_fill(0);
        CHECK(over == 1, "FAIL: a reader that found no slot counted %ld readers without one, 1 wanted", over);
        CHECK(fx_frees == 0, "FAIL: own: the called recording was let go while a reader with no slot copied it");
        CHECK(fx_readers_over() == 0, "FAIL: %ld readers without a slot left after the call", fx_readers_over());
        if (fails) return 1;
        fx_free_dead();
        CHECK(fx_frees == 1, "FAIL: %d blocks let go after the call, 1 wanted", fx_frees);
        if (!fails) std::printf("PASS: %s: a thread's slot comes back as it ends; a reader with no slot keeps the copy\n", k);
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
              "hold it and was not counted as a reader (%ld times): a release once the replay passed both could have let it go",
              fx_late_marks());
        replay_job(0);
        replay_job(1);
        fx_free_dead();   // (the replay passed both: a copy would go now, the game's recording must not)
        CHECK(fx_frees == 0, "FAIL: own: the game's recording, rewritten in place without its token, was let go as a copy once the "
              "replay passed it (%d let go)", fx_frees);
        if (!fails) std::printf("PASS: %s: a recording rewritten in place without its token is read after the push only while counted, nor let go\n", k);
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
        unsigned char *pre = reinterpret_cast<unsigned char *>(r) - fx_prefix(), zero[64] = {};   // (copy_prefix, before the handle)
        std::memset(pre, 0, fx_prefix());   // (released and gone on since the submit: a mark raised by the flush would show)
        fx_flush();
        own(replay_job(0), 1, "the submission");
        CHECK(!std::memcmp(zero, pre, fx_prefix()),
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

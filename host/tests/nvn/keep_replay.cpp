// gpu/vk/vk_shader.cpp's code by serial and the kept code, vk_bank.cpp's cs_layout, vk_replay.cpp's NOP_BIND_PROGRAM and
// the releases (cut), over the host's recordings (keep_host.c): a released program's draws use the code it had at its release.
#include <algorithm>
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
extern int fx_remap_check, fx_remapped, fx_guest_held;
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
#include "cut/nvn_keep_head.inc"
#include "cut/nvn_keep_kept.inc"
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
#include "cut/nvn_keep_lower.inc"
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
#include "cut/nvn_keep_codes.inc"
void cs_layout_forget(uint64_t serial);   // (vk_bank.cpp's, cut below)
#include "cut/nvn_keep_released.inc"
static const uint8_t *seed_cs_control = nullptr;   // (vk_bank.cpp's: none here)
namespace {   // (vk_bank.cpp's, which the cut closes)
#include "cut/nvn_keep_bank.inc"
static std::mutex replay_mu;
#include "cut/nvn_keep_payload.inc"
#include "cut/nvn_keep_do_released.inc"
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
#include "cut/nvn_keep_locked.inc"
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
#include "cut/nvn_keep_program.inc"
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

int program_keep_case(const char *k) {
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
        {   // (a copy in the guest window reads no mapping: a remap need not wait for it, as the kinds read ahead's big copies)
            uint8_t buf[0x80];
            fx_guest_held = 0, fx_remap_check = 1;
            const int ok = nvn_gpu_snapshot(0x60000, buf, sizeof buf);
            fx_remap_check = 0;
            CHECK(ok && !fx_guest_held, "FAIL: own snapshot: a copy in the guest window held the virtual pools' lock");
        }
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

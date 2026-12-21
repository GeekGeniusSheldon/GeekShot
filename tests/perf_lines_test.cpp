// (PerfInstr) perf_lines.h on the CPU: L1-L6's bookkeeping, T1's timeline, B1's verdict and hash, and what a hook costs off and on.
// Built and run by tests/test_perf_lines.py. No GPU, no game.
#include <vulkan/vulkan_core.h>

#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "perf_lines.h"
#include "perf_op.h"

namespace pl = perf_lines;
static int checks = 0, failures = 0;
#define CHECK(c)                                                                     \
    do {                                                                             \
        checks++;                                                                    \
        if (!(c)) failures++, std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
    } while (0)

static int64_t get(std::atomic<int64_t>& a) { return a.load(); }
static void reset_counts() {
    for (auto& a : pl::g.ends) a = 0;
    for (auto& a : pl::g.reopened) a = 0;
    for (auto* a : {&pl::g.passes, &pl::g.load_bytes, &pl::g.unknown_formats, &pl::g.lead_clear_passes, &pl::g.dead_loads,
                    &pl::g.dead_load_bytes, &pl::g.empty_passes, &pl::g.draws, &pl::g.index8, &pl::g.fans, &pl::g.occ_passes,
                    &pl::g.fb_draws, &pl::g.fb_split, &pl::g.batchable, &pl::g.fb_writes})
        *a = 0;
    for (auto& a : pl::g.runs) a = 0;
    pl::tls = {};
}

static void texel_sizes() {
    const struct {
        VkFormat f;
        uint32_t b;
    } want[] = {{VK_FORMAT_R4G4_UNORM_PACK8, 1}, {VK_FORMAT_R5G6B5_UNORM_PACK16, 2}, {VK_FORMAT_A1R5G5B5_UNORM_PACK16, 2},
                {VK_FORMAT_R8_UNORM, 1}, {VK_FORMAT_R8_SRGB, 1}, {VK_FORMAT_R8G8_UNORM, 2}, {VK_FORMAT_R8G8_SRGB, 2},
                {VK_FORMAT_R8G8B8_UNORM, 3}, {VK_FORMAT_B8G8R8_SRGB, 3}, {VK_FORMAT_R8G8B8A8_UNORM, 4},
                {VK_FORMAT_R8G8B8A8_SRGB, 4}, {VK_FORMAT_B8G8R8A8_UNORM, 4}, {VK_FORMAT_A8B8G8R8_UNORM_PACK32, 4},
                {VK_FORMAT_A2R10G10B10_UNORM_PACK32, 4}, {VK_FORMAT_A2B10G10R10_UINT_PACK32, 4}, {VK_FORMAT_R16_SFLOAT, 2},
                {VK_FORMAT_R16G16_SFLOAT, 4}, {VK_FORMAT_R16G16B16_SFLOAT, 6}, {VK_FORMAT_R16G16B16A16_SFLOAT, 8},
                {VK_FORMAT_R32_SFLOAT, 4}, {VK_FORMAT_R32_UINT, 4}, {VK_FORMAT_R32G32_SFLOAT, 8}, {VK_FORMAT_R32G32B32_SFLOAT, 12},
                {VK_FORMAT_R32G32B32A32_SFLOAT, 16}, {VK_FORMAT_R64_UINT, 8}, {VK_FORMAT_R64G64_SFLOAT, 16},
                {VK_FORMAT_R64G64B64_SFLOAT, 24}, {VK_FORMAT_R64G64B64A64_SFLOAT, 32}, {VK_FORMAT_B10G11R11_UFLOAT_PACK32, 4},
                {VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, 4}, {VK_FORMAT_D16_UNORM, 2}, {VK_FORMAT_X8_D24_UNORM_PACK32, 4},
                {VK_FORMAT_D32_SFLOAT, 4}, {VK_FORMAT_S8_UINT, 1}, {VK_FORMAT_D16_UNORM_S8_UINT, 3}, {VK_FORMAT_D24_UNORM_S8_UINT, 4},
                {VK_FORMAT_D32_SFLOAT_S8_UINT, 5}, {VK_FORMAT_UNDEFINED, 0}, {VK_FORMAT_BC1_RGB_UNORM_BLOCK, 0},
                {VK_FORMAT_BC7_SRGB_BLOCK, 0}, {VK_FORMAT_ASTC_4x4_UNORM_BLOCK, 0}, {VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM, 0}};
    for (const auto& w : want) CHECK(pl::texel_bytes((uint32_t)w.f) == w.b);
}

static void l1_reasons() {
    reset_counts();
    pl::g_lines = true;
    CHECK(pl::of_op(NOP_BARRIER) == pl::PassEnd::GameBarrier);
    CHECK(pl::of_op(NOP_DISPATCH) == pl::PassEnd::Dispatch && pl::of_op(NOP_DISPATCH_INDIRECT) == pl::PassEnd::Dispatch);
    for (uint32_t op : {NOP_COPY_B2B, NOP_COPY_B2T, NOP_COPY_T2B, NOP_COPY_T2T, NOP_CLEAR_TEX, NOP_CLEAR_BUF})
        CHECK(pl::of_op(op) == pl::PassEnd::Copy);
    CHECK(pl::of_op(NOP_SIGNAL_EVENT) == pl::PassEnd::EventSignal);
    CHECK(pl::of_op(NOP_CLEAR_COLOR) == pl::PassEnd::ClearAfterDraws && pl::of_op(NOP_CLEAR_DS) == pl::PassEnd::ClearAfterDraws);
    for (uint32_t op : {NOP_DRAW, NOP_DRAW_IDX, NOP_DRAW_INDIRECT, NOP_DRAW_MESH}) CHECK(pl::of_op(op) == pl::PassEnd::DrawOther);
    for (uint32_t op : {NOP_END, NOP_SET_RT, NOP_UPDATE_UB, NOP_DISCARD, NOP_COUNT_}) CHECK(pl::of_op(op) == pl::PassEnd::Unnamed);
    for (int i = 0; i < pl::kEnds; i++) CHECK(std::strcmp(pl::name((pl::PassEnd)i), "?") != 0);

    const uint64_t A = 0xA, B = 0xB;
    pl::pass_begin(A, 0, false);
    pl::pass_draw({});
    pl::why(pl::PassEnd::TargetChange);   // (begin_pass: other attachments)
    CHECK(pl::pass_end(true) == pl::PassEnd::TargetChange);
    pl::pass_begin(B, 0, false);   // (not A: not reopened)
    pl::op(pl::of_op(NOP_BARRIER));
    pl::pass_draw({});
    CHECK(pl::pass_end(true) == pl::PassEnd::GameBarrier);   // (the op's reason)
    pl::pass_begin(B, 0, false);                              // (B again right after: reopened after a game barrier)
    pl::op(pl::of_op(NOP_DRAW));
    pl::why(pl::PassEnd::Hazard);   // (said: over the op's)
    pl::pass_draw({});
    CHECK(pl::pass_end(true) == pl::PassEnd::Hazard);
    pl::why(pl::PassEnd::Gathers);   // (said with no pass open: consumed, not counted)
    CHECK(pl::pass_end(false) == pl::PassEnd::Gathers);
    CHECK(pl::tls.said == pl::PassEnd::Unnamed);
    pl::pass_begin(A, 0, false);   // (a pass between: the B end's reopen is not A's)
    {
        pl::OpScope scope;
        pl::op(pl::of_op(NOP_COPY_T2T));
        CHECK(pl::tls.op == pl::PassEnd::Copy);
    }
    CHECK(pl::tls.op == pl::PassEnd::Unnamed);   // (the replay returned: no op)
    CHECK(pl::pass_end(true) == pl::PassEnd::Unnamed);
    CHECK(get(pl::g.ends[(int)pl::PassEnd::TargetChange]) == 1 && get(pl::g.ends[(int)pl::PassEnd::GameBarrier]) == 1);
    CHECK(get(pl::g.ends[(int)pl::PassEnd::Hazard]) == 1 && get(pl::g.ends[(int)pl::PassEnd::Gathers]) == 0);
    CHECK(get(pl::g.ends[(int)pl::PassEnd::Unnamed]) == 1);
    CHECK(get(pl::g.reopened[(int)pl::PassEnd::GameBarrier]) == 1 && get(pl::g.reopened[(int)pl::PassEnd::TargetChange]) == 0);
    CHECK(get(pl::g.reopened[(int)pl::PassEnd::Hazard]) == 0);
    pl::pass_begin(A, 0, false);   // (A right after A's end: reopened after an unnamed end)
    CHECK(get(pl::g.reopened[(int)pl::PassEnd::Unnamed]) == 1);
    // (off: nothing said, no op kept)
    pl::g_lines = false;
    pl::why(pl::PassEnd::Hazard);
    pl::op(pl::of_op(NOP_BARRIER));
    CHECK(pl::tls.said == pl::PassEnd::Unnamed && pl::tls.op == pl::PassEnd::Unnamed);
    pl::g_lines = true;
}

static void l2_traffic() {
    reset_counts();
    // (a 1920x1080 pass, colour RGBA8 + depth D32S8: 1920*1080*(4+5) bytes loaded, the same stored)
    pl::pass_begin(1, 1920ull * 1080 * 9, false);
    pl::pass_clear(0, true, 1920ull * 1080 * 4, 0);    // (leading, whole: a dead load)
    pl::pass_clear(0, true, 1920ull * 1080 * 4, 0);    // (the same attachment again: once)
    pl::pass_clear(8, false, 1920ull * 1080 * 5, 0);   // (partial: its load is needed)
    pl::pass_draw({});
    pl::pass_clear(8, true, 1920ull * 1080 * 5, 0);   // (after a draw: not leading)
    pl::pass_end(true);
    pl::pass_begin(2, 100, true);   // (an attachment of unknown size)
    pl::pass_clear(8, true, 64, 0);
    pl::pass_clear(1, true, 32, 0);   // (two leading whole clears: one pass)
    pl::pass_end(true);
    pl::pass_begin(3, 10, false);   // (no draw, no clear)
    pl::pass_end(true);
    pl::pass_begin(4, 10, false);
    pl::pass_clear(0, false, 4, 0);   // (a clear, partial: not empty)
    pl::pass_end(true);
    CHECK(get(pl::g.passes) == 4 && get(pl::g.load_bytes) == (int64_t)(1920ull * 1080 * 9 + 100 + 20));
    CHECK(get(pl::g.unknown_formats) == 1);
    CHECK(get(pl::g.lead_clear_passes) == 2 && get(pl::g.dead_loads) == 3);
    CHECK(get(pl::g.dead_load_bytes) == (int64_t)(1920ull * 1080 * 4 + 64 + 32));
    CHECK(get(pl::g.empty_passes) == 1);
}

static void l3_splits() {
    reset_counts();
    pl::pass_begin(1, 0, false);
    pl::DrawFacts f;
    f.index8 = true;
    pl::pass_draw(f);
    f = {};
    f.fan = true;
    pl::pass_draw(f);
    pl::pass_draw({});
    pl::pass_end(true);   // (no query: not counted)
    pl::pass_begin(2, 0, false);
    f = {};
    f.occ = true;
    pl::pass_draw(f);
    pl::pass_draw(f);
    pl::pass_end(true);
    CHECK(get(pl::g.draws) == 5 && get(pl::g.index8) == 1 && get(pl::g.fans) == 1 && get(pl::g.occ_passes) == 1);
}

static void l6_runs() {
    reset_counts();
    // (draw()'s order for a fallback draw, as vk_draw.cpp has it: an indirect one's mesh arguments converted first
    // (mesh_indirect_convert: its pass end said MeshArgs), then fallback_record's (MeshFallback), then begin_pass, which ends what
    // is open on other attachments (TargetChange) and begins its own; a plain draw only the last)
    bool open = false;
    uint64_t cur = 0;
    const auto begin = [&](uint64_t key) {
        if (open && cur == key) return;   // (begin_pass's `same`)
        pl::why(pl::PassEnd::TargetChange);
        pl::pass_end(open);
        pl::pass_begin(key, 0, false);
        open = true, cur = key;
    };
    const auto fallback_draw = [&](uint64_t key, bool indirect, bool writes) {
        if (indirect) {
            pl::why(pl::PassEnd::MeshArgs);
            pl::pass_end(open);
            open = false;
        }
        pl::why(pl::PassEnd::MeshFallback);
        pl::pass_end(open);
        open = false;
        begin(key);
        pl::DrawFacts f;
        f.fallback = true, f.writes_memory = writes;
        pl::pass_draw(f);
    };
    const auto plain_draw = [&](uint64_t key, bool writes) {
        begin(key);
        pl::DrawFacts f;
        f.writes_memory = writes;
        pl::pass_draw(f);
    };
    pl::op(pl::of_op(NOP_DRAW_MESH));
    fallback_draw(0xA, true, false);    // (F1: a run on A begins)
    plain_draw(0xA, false);             // (a draw between that writes nothing: the run goes on)
    fallback_draw(0xA, false, false);   // (F2: its pass split by its dispatches: split 1, run 2)
    fallback_draw(0xA, true, false);    // (F3: split by its mesh arguments: split 2, run 3)
    pl::op(pl::of_op(NOP_BARRIER));     // (a game barrier: the run of 3 ends)
    pl::pass_end(open);
    open = false;
    pl::op(pl::of_op(NOP_DRAW_MESH));
    fallback_draw(0xA, true, false);    // (F4: A again after the barrier, not split by itself: run 1)
    plain_draw(0xA, true);              // (a draw that may write memory: the run of 1 ends)
    fallback_draw(0xA, false, false);   // (F5: split 3, run 1)
    fallback_draw(0xA, false, false);   // (F6: split 4, run 2)
    plain_draw(0xC, false);             // (another pass between: the run of 2 ends)
    fallback_draw(0xA, false, false);   // (F7: after C's pass, not a split: run 1)
    fallback_draw(0xB, false, false);   // (F8: other attachments: the run of 1 ends; B's run begins, not a split)
    fallback_draw(0xB, false, true);    // (F9: split 5, run 2, which ends with it: it writes)
    fallback_draw(0xB, false, false);   // (F10: split 6, run 1)
    pl::op(pl::of_op(NOP_DISPATCH));
    pl::pass_end(open);   // (a dispatch: the run of 1 ends)
    open = false;
    pl::pass_end(false);  // (and one with no pass open orders too: nothing open to end)
    // runs: F1-F3 3, F4 1, F5-F6 2, F7 1, F8-F9 2, F10 1 -> 1: 3, 2: 2, 3-4: 1; batchable 3 + 2 + 2
    CHECK(get(pl::g.fb_draws) == 10 && get(pl::g.fb_writes) == 1);
    CHECK(get(pl::g.runs[0]) == 3 && get(pl::g.runs[1]) == 2 && get(pl::g.runs[2]) == 1 && get(pl::g.runs[3]) == 0 &&
          get(pl::g.runs[4]) == 0);
    CHECK(get(pl::g.batchable) == 7);
    CHECK(get(pl::g.fb_split) == 6);
    CHECK(get(pl::g.reopened[(int)pl::PassEnd::MeshFallback]) == 5 && get(pl::g.reopened[(int)pl::PassEnd::MeshArgs]) == 1 &&
          get(pl::g.reopened[(int)pl::PassEnd::GameBarrier]) == 1);
    CHECK(get(pl::g.ends[(int)pl::PassEnd::MeshFallback]) == 7 && get(pl::g.ends[(int)pl::PassEnd::MeshArgs]) == 1 &&
          get(pl::g.ends[(int)pl::PassEnd::TargetChange]) == 1);
    // (an end with no pass open counts nothing, whatever its reason)
    pl::why(pl::PassEnd::Hazard);
    pl::pass_end(false);
    CHECK(get(pl::g.ends[(int)pl::PassEnd::Hazard]) == 0);
    for (int n : {1, 2, 3, 4, 5, 8, 9, 100}) CHECK(pl::run_bucket(n) == (n <= 1 ? 0 : n == 2 ? 1 : n <= 4 ? 2 : n <= 8 ? 3 : 4));
    pl::op(pl::of_op(NOP_END));
}

static void l4_discards() {
    reset_counts();
    pl::dis.n = 0;
    pl::dis.color = pl::dis.depth = pl::dis.before_end = pl::dis.before_begin = pl::dis.cleared = pl::dis.untracked = pl::dis.renewed = 0;
    pl::dis.read[0] = pl::dis.read[1] = pl::dis.read[2] = 0;
    const uint64_t T1 = 0x1000, T2 = 0x2000, T3 = 0x3000, T4 = 0x4000;
    // T1 discarded before a pass begins, then a pass on it clears it whole first: rewritten
    pl::discard(T1, false, false, 0);
    const uint64_t s1 = pl::pass_begin(1, 0, false);
    pl::discard_attach(&T1, 1, s1);
    pl::pass_clear(0, true, 16, T1);
    pl::pass_draw({});
    pl::pass_end(true);
    // T2 (depth) discarded inside its pass, then the next pass on it draws first: loaded
    const uint64_t s2 = pl::pass_begin(2, 0, false);
    pl::discard(T2, true, true, s2);
    pl::pass_end(true);   // (still waiting)
    const uint64_t s3 = pl::pass_begin(3, 0, false);
    pl::discard_attach(&T2, 1, s3);
    pl::pass_clear(8, false, 16, T2);   // (partly cleared: its load still read)
    pl::pass_draw({});
    pl::pass_end(true);
    // T3 sampled; T4 copied from after a renewed discard
    pl::discard(T3, false, false, 0);
    pl::discard_read(T3, pl::Read::Sampled);
    pl::discard(T4, false, false, 0);
    pl::discard(T4, false, false, 0);
    pl::discard_read(T4, pl::Read::Copied);
    pl::discard_read(T4, pl::Read::Copied);   // (no longer waiting: nothing)
    CHECK(pl::dis.color == 4 && pl::dis.depth == 1 && pl::dis.before_end == 1 && pl::dis.before_begin == 4);
    CHECK(pl::dis.cleared == 1 && pl::dis.read[0] == 1 && pl::dis.read[1] == 1 && pl::dis.read[2] == 1 && pl::dis.renewed == 1);
    CHECK(pl::dis.n.load() == 0);
    // (a pass that only partly clears it, and ends: it waits on, unattached)
    pl::discard(T1, false, false, 0);
    const uint64_t s4 = pl::pass_begin(4, 0, false);
    pl::discard_attach(&T1, 1, s4);
    pl::pass_clear(0, false, 16, T1);
    pl::pass_end(true);
    CHECK(pl::dis.n.load() == 1 && pl::dis.e[0].pass == 0);
    pl::pass_begin(5, 0, false);   // (a pass without it draws: T1 untouched)
    pl::pass_draw({});
    pl::pass_end(true);
    CHECK(pl::dis.n.load() == 1);
    // (the table full: counted, not followed)
    for (uint64_t i = 0; i < pl::Discards::kMax + 5; i++) pl::discard(0x10000 + i * 0x100, false, false, 0);
    CHECK(pl::dis.n.load() == pl::Discards::kMax && pl::dis.untracked == 6);
    pl::discard(0, false, false, 0);   // (no texture bound there: counted, nothing followed)
    CHECK(pl::dis.n.load() == pl::Discards::kMax && pl::dis.color == 4 + 1 + pl::Discards::kMax + 5 + 1);
    pl::dis.n = 0;
    // (a load op that clears it, the deferred clear: rewritten, not loaded by the draw after, not a dead load; the pass not empty)
    reset_counts();
    pl::dis.cleared = 0, pl::dis.read[0] = 0;
    pl::discard(T1, false, false, 0);
    const uint64_t s6 = pl::pass_begin(6, 0, false);
    pl::discard_attach(&T1, 1, s6);
    pl::pass_load_op_clear(0, true, T1);
    pl::pass_draw({});
    pl::pass_end(true);
    CHECK(pl::dis.cleared == 1 && pl::dis.read[0] == 0 && pl::dis.n.load() == 0 && get(pl::g.dead_loads) == 0);
    pl::pass_begin(7, 0, false);   // (a pass whose only work is its load op's clear: not empty)
    pl::pass_load_op_clear(8, false, 0);
    pl::pass_end(true);
    CHECK(get(pl::g.empty_passes) == 0);
}

static void l5_readbacks() {
    pl::rb.n = 0;
    for (auto& t : pl::rb.t) t = {};
    CHECK(pl::wait_kind(false, false, 0, false) == pl::Wait::CatchUp);
    CHECK(pl::wait_kind(true, true, 7, false) == pl::Wait::Part);
    CHECK(pl::wait_kind(true, false, 0, false) == pl::Wait::WholeInPlace);
    CHECK(pl::wait_kind(true, false, 7, true) == pl::Wait::WholeHeldBack);
    CHECK(pl::wait_kind(true, false, 7, false) == pl::Wait::Whole);
    int named = 0;
    const auto name = [&](const char* n) {
        return [&named, n](char* out, size_t cap) { named++, std::snprintf(out, cap, "%s", n); };
    };
    std::thread a([&] {
        pl::readback_wait(pl::Wait::WholeInPlace, 5000000, 3000000, name("ModuleSystemWorker1"));
        pl::readback_wait(pl::Wait::WholeInPlace, 6000000, 9000000, name("x"));   // (inside clamped to the wait)
        pl::readback_wait(pl::Wait::Part, 1000000, -5, name("x"));               // (and to 0)
    });
    a.join();
    std::thread b([&] { pl::readback_wait(pl::Wait::CatchUp, 2000000, 0, name("sead::MainThread")); });
    b.join();
    CHECK(named == 2 && pl::rb.n == 2);
    CHECK(!std::strcmp(pl::rb.t[0].name, "ModuleSystemWorker1") && !std::strcmp(pl::rb.t[1].name, "sead::MainThread"));
    const pl::RbThread& t = pl::rb.t[0];
    CHECK(t.waits == 3 && t.ns == 12000000 && t.longest == 6000000 && t.inside == 9000000);
    CHECK(t.kinds[(int)pl::Wait::WholeInPlace] == 2 && t.kinds[(int)pl::Wait::Part] == 1);
    // (past kMax threads: one row for the rest)
    pl::rb.n = pl::Readbacks::kMax;
    std::thread c([&] { pl::readback_wait(pl::Wait::Whole, 1, 0, name("late")); });
    c.join();
    CHECK(pl::rb.t[pl::Readbacks::kMax].waits == 1 && !std::strcmp(pl::rb.t[pl::Readbacks::kMax].name, "(other threads)"));
}

static double field(const std::string& line, const char* after) {
    const size_t at = line.find(after);
    return at == std::string::npos ? NAN : std::atof(line.c_str() + at + std::strlen(after));
}

static void t1_timeline() {
    // Four timelines need over 3 MiB. The Windows test has a 1 MiB stack.
    std::unique_ptr<pl::Timeline[]> timelines(new pl::Timeline[4]);
    auto& tl = timelines[0];
    pl::Calibration c;
    c.ok = true, c.gpu = 1000000, c.host = 5000000000, c.period = 1.0;   // (ticks of 1 ns; the GPU's 1,000,000 is the CPU's 5 s)
    tl.calibrate(c);
    CHECK(c.to_host(1000000) == 5000000000 && c.to_host(1000500) == 5000000500 && c.to_host(999000) == 4999999000);
    const int64_t H = 5000000000 - 1000000;   // (host = gpu + H)
    // frame 1: two parts and the present's; frame 2: the same. GPU times in ns
    pl::Shape pass_a, pass_b, disp;
    pass_a.w = 2048, pass_a.h = 1152, pass_a.format = 97, pass_a.colors = 1, pass_a.depth = 1;
    pass_b.w = 1024, pass_b.h = 576, pass_b.format = 37, pass_b.colors = 1;
    disp.dispatch = 1, disp.prog = 0x1234;
    uint64_t gpu = 2000000;
    int64_t present_prev = 0;
    for (int f = 0; f < 4; f++) {
        // (the frame's spans: A, a dispatch, B; slot f*3 + k)
        CHECK(tl.span_begin(pass_a) == 0);
        tl.span_prog(0xAAAA);
        tl.span_prog(0xBBBB);   // (only the first draw's)
        CHECK(tl.span_begin(disp) == 1);
        CHECK(tl.span_begin(pass_b) == 2);
        const int s0 = (f * 3) % 48, s1 = s0 + 1, s2 = s0 + 2;
        tl.part_begin(s0);
        tl.part_submit(s0, (int64_t)gpu + H - 300000);   // (submitted 0.3 ms before it starts)
        tl.part_begin(s1);
        tl.part_submit(s1, (int64_t)gpu + H + 4000000);   // (0.5 ms before it starts: during the first part)
        pl::Timeline::FrameCpu cpu;
        const uint64_t p0b = gpu, p0e = gpu + 4000000;            // (4 ms)
        const uint64_t p1b = p0e + 500000, p1e = p1b + 6000000;   // (0.5 ms gap, 6 ms)
        cpu.present_host = (int64_t)p1e + H + 2000000;            // (the game presents 2 ms after its work ends)
        tl.part_begin(s2);                                         // (the present's own part, submitted after the present call)
        tl.part_submit(s2, cpu.present_host + 100000);
        const uint64_t p2b = p1e + 2200000, p2e = p2b + 300000;
        cpu.poll_slept = 1600000, cpu.full_barriers = 10, cpu.game_barriers = 3;
        tl.frame_end(cpu);
        const std::pair<int, double> spans0[] = {{0, 3000000.0}, {1, 500000.0}}, spans1[] = {{2, 5000000.0}};
        tl.part_done(s0, p0b, p0e, spans0, 2);
        tl.part_done(s1, p1b, p1e, spans1, 1);
        tl.part_done(s2, p2b, p2e, nullptr, 0);
        gpu = p2e + 3000000;   // (the next frame's first part 3 ms after this one's present part)
        present_prev = cpu.present_host;
    }
    (void)present_prev;
    // a frame whose parts never come back: dropped once its ring slot is needed
    tl.part_begin(40);
    tl.frame_end({});
    for (int i = 0; i < pl::Timeline::kRing; i++) tl.frame_end({});
    const std::vector<std::string> r = tl.report(2, 120);
    for (const std::string& line : r) std::printf("  %s\n", line.c_str());
    CHECK(r.size() >= 5);
    CHECK(r[0].find(" 4 frames finished on the GPU, 1 dropped") != std::string::npos);
    CHECK(r[0].find("calibrated (VK_KHR_calibrated_timestamps)") != std::string::npos);
    const std::string& m = r[1];
    CHECK(std::fabs(field(m, "GPU busy ") - 10.3) < 1e-6);   // (4 + 6 + 0.3)
    CHECK(std::fabs(field(m, " in ") - 3.0) < 1e-6);
    CHECK(std::fabs(field(m, "between its parts ") - 2.7) < 1e-6);   // (0.5 + 2.2)
    CHECK(std::fabs(field(m, "frame's first part ") - 3.0) < 1e-6);   // (the GPU idle before each frame after the first)
    CHECK(std::fabs(field(m, "the game's present ") - 2.0) < 1e-6);   // (the last part submitted before the present: s1)
    CHECK(std::fabs(field(m, "the next frame's first submit ") - (2.2 + 0.3 + 3.0 - 0.3 - 2.0)) < 1e-6);
    CHECK(std::fabs(field(m, "its first part on the GPU ") - (2.2 + 0.3 + 3.0 - 2.0)) < 1e-6);
    CHECK(std::fabs(field(m, "the present poll asleep ") - 1.6) < 1e-6);
    // (submit -> start a part: s0 0.3 ms, s1 0.5 ms, the present's 2.2 - 2.0 - 0.1 = 0.1 ms; four frames: median 0.3, longest 0.5)
    CHECK(std::fabs(field(m, "its start on the GPU ") - 0.3) < 1e-6);
    CHECK(std::fabs(field(m, "(part ") - 4.0) < 1e-6 && std::fabs(field(m, ", longest ") - 6.0) < 1e-6);   // (parts 4, 6, 0.3 ms)
    CHECK(std::fabs(field(m, "its start on the GPU 0.30 ms (longest ") - 0.5) < 1e-6);
    const std::string& t = r[2];
    CHECK(t.find("4 frames; a frame: 2.0 passes, 1.0 dispatches, 10.0 full barriers (3.0 the game's), 3.0 parts") != std::string::npos);
    CHECK(r[3].find("#2 pass 1024x576 f37 1c first prog 0000000000000000: 5.000 ms") != std::string::npos);
    CHECK(r[4].find("#0 pass 2048x1152 f97 1c+d first prog 000000000000aaaa: 3.000 ms") != std::string::npos);
    CHECK(r[5].find("#1 dispatch prog 0000000000001234: 0.500 ms") != std::string::npos);
    // (a new period: empty; not calibrated: the CPU fields n/a)
    auto& t2 = timelines[1];
    const std::vector<std::string> r2 = t2.report(1, 120);
    CHECK(r2.size() == 1 && r2[0].find("not calibrated") != std::string::npos && r2[0].find(" 0 frames") != std::string::npos);
    // (frame types: more than kTypes kept: the rest counted together)
    auto& t3 = timelines[2];
    t3.calibrate(c);
    for (int f = 0; f < pl::Timeline::kTypes + 3; f++) {
        pl::Shape s;
        s.w = 100 + f, s.h = 100;
        t3.span_begin(s);
        t3.part_begin(0);
        t3.frame_end({});
        t3.part_done(0, 1000 + f * 100, 1050 + f * 100, nullptr, 0);
    }
    const std::vector<std::string> r3 = t3.report(1, 120);
    CHECK(r3.back().find("frames of the types past these 8: 3") != std::string::npos);
    // (a slot begun again before its last part was read back: that frame finishes without it, not held up behind it)
    auto& t4 = timelines[3];
    t4.calibrate(c);
    t4.part_begin(5);   // (frame 1: slot 5, never read back)
    t4.part_begin(6);
    t4.frame_end({});
    t4.part_done(6, 100, 200, nullptr, 0);
    t4.part_begin(5);   // (frame 2 takes slot 5 again)
    t4.frame_end({});
    t4.part_done(5, 300, 450, nullptr, 0);
    const std::vector<std::string> r4 = t4.report(1, 120);
    CHECK(r4[0].find(" 2 frames finished on the GPU, 0 dropped") != std::string::npos);
}

static void b1_bench() {
    CHECK(pl::fnv1a((const uint8_t*)"", 0) == 0xCBF29CE484222325ull);
    CHECK(pl::fnv1a((const uint8_t*)"a", 1) == 0xAF63DC4C8601EC8Cull);
    CHECK(pl::fnv1a((const uint8_t*)"foobar", 6) == 0x85944171F73967E8ull);
    using V = std::vector<uint64_t>;
    CHECK(pl::bench_verdict(V{1, 2, 2}, V{3, 2, 2}, V{4, 2, 2}) == pl::Verdict::Exact);
    CHECK(pl::bench_verdict(V{2, 2}, V{3, 3}, V{2, 2}) == pl::Verdict::Differs);
    CHECK(pl::bench_verdict(V{1, 2}, V{2, 2}, V{2, 2}) == pl::Verdict::NoRepeat);   // (A's block does not repeat)
    CHECK(pl::bench_verdict(V{2, 2}, V{2, 2}, V{5, 5}) == pl::Verdict::NoRepeat);   // (A's two blocks end apart)
    CHECK(pl::bench_verdict(V{2, 2}, V{2, 0}, V{2, 2}) == pl::Verdict::NoHash);
    CHECK(pl::bench_verdict(V{2}, V{2}, V{2}) == pl::Verdict::NoRepeat);
    CHECK(pl::bench_verdict(V{2, 2}, V{2, 3}, V{2, 2}) == pl::Verdict::NoRepeat);   // (B's own block does not repeat)
    std::snprintf(pl::g_bench_ab, sizeof pl::g_bench_ab, "pass_barrier");
    pl::g_bench_b = false;
    CHECK(!pl::bench_b("pass_barrier"));
    pl::g_bench_b = true;
    CHECK(pl::bench_b("pass_barrier") && !pl::bench_b("dedupe_off") && !pl::bench_b("pass"));
    // (each yes counted: the decisions B changed; a B that changed none gives no verdict)
    pl::g_bench_b_took = 0;
    (void)pl::bench_b("pass_barrier"), (void)pl::bench_b("dedupe_off");
    CHECK(pl::g_bench_b_took == 1);
    pl::g_bench_b = false, pl::g_bench_ab[0] = 0;
    // (only the names the code under test reads, with their values)
    CHECK(!pl::bench_ab_invalid("pass_barrier", false, 0) && !pl::bench_ab_invalid("dedupe_off", false, 0) &&
          !pl::bench_ab_invalid("mesh_batch", false, 0) && !pl::bench_ab_invalid("chunk", true, 60));
    CHECK(pl::bench_ab_invalid("chunk", true, 0) && pl::bench_ab_invalid("chunk", false, 0) &&
          pl::bench_ab_invalid("pass_barier", false, 0) && pl::bench_ab_invalid("pass_barrier", true, 1) &&
          pl::bench_ab_invalid("", false, 0));
    // (the arm is the replaying thread's own: another thread never sees it)
    pl::g_bench_b = true;
    bool other = true;
    std::thread([&] { other = pl::g_bench_b; }).join();
    CHECK(!other);
    pl::g_bench_b = false;
}

// ---- what a hook costs where it sits in the replay: off (the flag clear) and on ----
__attribute__((noinline)) void site_end(bool open) {
    if (pl::lines()) [[unlikely]] pl::pass_end(open);
}
__attribute__((noinline)) void site_op(uint32_t op) {
    if (pl::lines()) [[unlikely]] pl::op(pl::of_op(op));
}
__attribute__((noinline)) void site_why() { pl::why(pl::PassEnd::Hazard); }
__attribute__((noinline)) bool site_bench() { return pl::bench_b("dedupe_off"); }
__attribute__((noinline)) void site_draw() {
    if (pl::lines()) [[unlikely]] {
        pl::DrawFacts f;
        f.fallback = true;
        pl::pass_draw(f);
    }
}
template <class F>
static double ns_per(F&& f, int n) {
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < n; i++) {
        f(i);
        asm volatile("" ::: "memory");   // (the flag is read again each time, as at a hook between other work)
    }
    return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / n;
}
static void costs(double& off_max) {
    reset_counts();
    const int n = 20000000;
    double r[2][5];
    for (int on = 0; on < 2; on++) {
        pl::g_lines = on;
        double best[5] = {1e9, 1e9, 1e9, 1e9, 1e9};
        for (int round = 0; round < 3; round++) {   // (the best of three: a shared Mac's other load is not the hook's)
            best[0] = std::min(best[0], ns_per([](int i) { site_end(i & 1); }, n));
            best[1] = std::min(best[1], ns_per([](int i) { site_op((uint32_t)i & 31); }, n));
            best[2] = std::min(best[2], ns_per([](int) { site_why(); }, n));
            best[3] = std::min(best[3], ns_per([](int) { (void)site_bench(); }, n));
            best[4] = std::min(best[4], ns_per([](int) { site_draw(); }, n));
        }
        for (int k = 0; k < 5; k++) r[on][k] = best[k];
    }
    pl::g_lines = false;
    const char* names[5] = {"end_pass hook", "replay op hook", "why()", "bench_b()", "draw hook (a fallback draw)"};
    off_max = 0;
    for (int k = 0; k < 5; k++) {
        std::printf("cost %-28s off %.2f ns, on %.2f ns a call (incl. the call itself)\n", names[k], r[0][k], r[1][k]);
        off_max = std::max(off_max, r[0][k]);
    }
    // (a frame of run #25's: about 6,000 ops replayed, 1,913 draws, 245 pass ends, 566 barriers: what the hooks cost a frame off)
    const double frame_off = 6000 * r[0][1] + 1913 * r[0][4] + 245 * r[0][0] + 566 * r[0][3] + 250 * r[0][2];
    const double frame_on = 6000 * r[1][1] + 1913 * r[1][4] + 245 * r[1][0] + 566 * r[1][3] + 250 * r[1][2];
    std::printf("cost a frame (6000 ops, 1913 draws, 245 pass ends, 566 barriers, 250 named ends): off %.1f us, on %.1f us\n",
                frame_off / 1e3, frame_on / 1e3);
}

int main(int argc, char** argv) {
    texel_sizes();
    l1_reasons();
    l2_traffic();
    l3_splits();
    l6_runs();
    l4_discards();
    l5_readbacks();
    t1_timeline();
    b1_bench();
    double off_max = 0;
    if (argc < 2 || std::strcmp(argv[1], "--no-cost")) {
        costs(off_max);
        CHECK(off_max < 5.0);   // (a flag load and a branch, with the call around it: far under this on any machine LS runs on)
    }
    std::printf("%d checks, %d failures%s\n", checks, failures, failures ? "" : ", ALL PASS");
    return failures ? 1 : 0;
}

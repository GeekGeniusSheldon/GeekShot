"""RX_VK_PART_PLAN, the part plan (gpu/vk/vk_replay.cpp plan_run; docs/dev/reference/parallel-replay.md): a walk of a command
buffer ahead of its replay, with the state alone, that says where its parts would end and the state each would begin with.
No game or GPU: plan_run, apply_state (the state ops, the replay's own), part_limits, the occlusion functions and the
check's compare are cut from vk_replay.cpp and run on op streams made here, with the real vk_state.h. A model of the
replay (the same state ops, conditions read from a fake guest memory) gives the state at each op.

  - placement: a part ends after the first dispatch past 32 draws, then past 120, and at 512 draws inside a pass (the ceiling)
  - before_draw: where a part ends only before a plain draw, the planned part begins with the next plain draw that is drawn
  - fallback batch (RX_VK_FALLBACK_OVERLAP): a mesh draw the batch takes opens no pass; a full batch, or an op that is not
    state, draws it first and the pass opens
  - same state: at every planned cut, the plan's NvnState, ubo gens and uniform update count equal the replay's
  - conditions: one the game snapped at its submit leaves the cuts exact; one that reads live memory makes the cuts after
    it inexact, and the walk reads it as memory is
  - wait: the walk stops at an event wait, and walked again from after it plans what follows
  - uniform updates: an update of no bytes, or with fewer bytes than it says, is not counted
  - occlusion: the walk takes queries in its copy of the state only (no queries noted for the part, no runs queued)
  - fault: =check-fault's walk, which leaves out the texture binds, differs from the replay
  - program copy: a program bind whose record carries the program as it was at the bind (nvn_p_bind_program_at) gives
    the walk that program, not the object as it is now; the same program again keeps bind_gen; a record of the pointer
    alone gives the object
  - fields: the compare names each NvnState member that differs; vk_state.h's members are all compared but grid

Then the controls: each with one piece of the walk broken must fail.

    python -I -B tests/test_part_plan.py [--cxx clang++]
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block, between   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def fail(msg):
    raise SystemExit("test_part_plan: FAIL: " + msg)


PRELUDE = r"""
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <vector>
#include "vk_state.h"
#include "part_adaptive_fast.h"
using namespace mkwvk;
namespace part_adaptive_fast = mkwvk::part_adaptive_fast;

// ---- what the cut code reads, made here ----
[[maybe_unused]] static void logf(const char*, ...) {}
[[maybe_unused]] static bool env_on(const char*) { return false; }
[[maybe_unused]] static bool dump_on() { return false; }
[[maybe_unused]] static int dump_seq() { return 0; }
[[maybe_unused]] static void log_stage_bind(uint32_t, int) {}
struct CondNote { int64_t present; uint64_t addr, x, y; int mode; bool on; };
[[maybe_unused]] static CondNote cond_ring[1 << 15];
[[maybe_unused]] static uint32_t cond_ring_at = 0;
[[maybe_unused]] static int64_t presents_now = 0;
static std::vector<uint8_t> mem(1 << 15);   // (the guest's memory: GPU addresses 0 to 32 KB)
struct Host {
    bool gpu_read(uint64_t a, void* d, uint64_t n) {
        if (a + n > mem.size()) return false;
        std::memcpy(d, mem.data() + a, n);
        return true;
    }
};
static Host the_host;
static Host* host = &the_host;
struct FixtureSettings { int32_t part_min_draws = 0, part_max_draws = 0, part_first_draws = 0; };
static const FixtureSettings& settings_start() { static const FixtureSettings s; return s; }
struct Recording { int adaptive_mode = 0; };
static Recording the_rec;
static Recording* rec_cur = &the_rec;
static int rec_parts = 0;
static int64_t part_work = 0;
static bool part_end_wanted = false;
static bool pass_open_now = false, before_draw = false;
static bool draw_pass_open() { return pass_open_now; }
static bool part_ends_before_draw() { return before_draw; }
typedef struct VkQueryPool_T* VkQueryPool;
#define VK_NULL_HANDLE nullptr
struct DrawArgs { VkQueryPool occ_pool = nullptr; uint32_t occ_query = 0; };
static uint64_t rec_part_next = 0;
static volatile uint64_t* occ_host = nullptr;
static uint64_t occ_part_lo = UINT64_MAX, occ_part_hi = 0;
static bool occ_on_now = false;   // (RX_VK_OCC_QUERIES: real occlusion counts, which occ_collect writes over the reports)
static bool occ_queries_on() { return occ_on_now; }
static int64_t ub_gen = 0;
static uint64_t the_gens[8] = {1, 2, 3, 4, 5, 6, 7, 8};
static const uint64_t* ubo_gen_for(const NvnState&) { return the_gens; }
static void note_rebound(const nvn_prog&) {}   // (apply_state<true>'s alone: the walk's <false> never calls it)
"""

HARNESS = r"""
// ---- streams ----
struct Stream {
    std::vector<uint8_t> b;
    size_t raw(uint32_t code, const void* p, uint32_t n, const void* extra = nullptr, uint32_t extra_n = 0) {
        const size_t at = b.size();
        const uint32_t size = (8 + n + extra_n + 7) & ~7u;
        const nvn_op_hdr h{code, size};
        b.resize(at + size);
        std::memcpy(&b[at], &h, 8);
        if (n) std::memcpy(&b[at + 8], p, n);
        if (extra_n) std::memcpy(&b[at + 8 + n], extra, extra_n);
        return at;
    }
    template <class T> size_t op(uint32_t code, const T& p) { return raw(code, &p, sizeof p); }
    size_t draw() { return op(NOP_DRAW, nvn_p_draw{0, 0, 3, 0, 1}); }
    size_t mesh() { return op(NOP_DRAW_MESH, nvn_p_draw_mesh{0, 1, 1, 0, 0, 0, 0, 0}); }
    size_t dispatch() { return op(NOP_DISPATCH, nvn_p_dispatch{2, 3, 4, 0}); }
    size_t tex(int first, uint64_t handle) {
        nvn_p_bind_handles t{};
        t.stage = 1, t.first = first, t.n = 1, t.h[0] = handle;
        return op(NOP_BIND_TEX, t);
    }
    size_t report(uint64_t addr, uint64_t type = NVN_COUNTER_TYPE_SAMPLES_PASSED) { return op(NOP_REPORT_COUNTER, nvn_p_counter{type, addr}); }
    size_t reset() { return op(NOP_RESET_COUNTER, nvn_p_counter{NVN_COUNTER_TYPE_SAMPLES_PASSED, 0}); }
    size_t cond(uint64_t addr) { return op(NOP_RENDER_COND, nvn_p_render_cond{0, 0, addr, 0, 0}); }
    size_t render_on() { return op(NOP_RENDER_COND, nvn_p_render_cond{0, 1, 0, 0, 0}); }   // (snapped, equal: drawn)
    size_t draws(int n) { size_t at = 0; for (int i = 0; i < n; i++) at = draw(); return at; }
    size_t end() { return raw(NOP_END, nullptr, 0); }
    const uint8_t* at(size_t off) const { return b.data() + off; }
};

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; std::printf("FAIL %s: ", __func__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static void put64(uint64_t a, uint64_t v) { std::memcpy(mem.data() + a, &v, 8); }

/// The replay as the state sees it, op by op. At each planned cut (exact_only: each exact one), its state against the
/// plan's (plan_differs, the check's compare). Returns the cuts that differ (-1: a cut not reached)
static int replay_model(const Stream& st, size_t from, const NvnState& s0, const uint64_t* gens0, const PartPlan& plan,
                        bool exact_only = true) {
    static NvnState r;
    std::memcpy(&r, &s0, sizeof r);
    std::array<uint64_t, 8> gens;
    std::copy_n(gens0, 8, gens.begin());
    uint64_t ub = 0;
    size_t next = 0;
    int differ = 0;
    const uint8_t* p = st.at(from);
    for (;;) {
        nvn_op_hdr h;
        std::memcpy(&h, p, 8);
        if (next < plan.n && p == plan.cuts[next].at) {
            const PlanCut& c = plan.cuts[next++];
            if (c.exact || !exact_only)
                if (const char* what = plan_differs(c, r, gens.data(), ub)) {
                    differ++;
                    std::printf("  (cut %d differs: %s)\n", (int)next, what);
                }
        }
        const uint8_t* a = p + 8;
        const uint32_t avail = h.size - 8;
        switch (h.op) {
        case NOP_END: return next == plan.n ? differ : -1;
        case NOP_WAIT_EVENT: case NOP_DISPATCH_INDIRECT: break;
        case NOP_REPORT_COUNTER:
            occ_close(r, (uint32_t)payload<nvn_p_counter>(a, avail).type == NVN_COUNTER_TYPE_SAMPLES_PASSED);
            break;
        case NOP_RESET_COUNTER:
            if (payload<nvn_p_counter>(a, avail).type == NVN_COUNTER_TYPE_SAMPLES_PASSED) {
                r.samples_passed = 0;
                occ_counter_reset(r, 0);
            }
            break;
        case NOP_UPDATE_UB: {
            const auto u = payload<nvn_p_update_ub>(a, avail);
            if (u.size && u.size <= avail - sizeof u) ub++;
            break;
        }
        case NOP_DRAW: case NOP_DRAW_IDX: case NOP_DRAW_INDIRECT: case NOP_DRAW_MESH: {
            DrawArgs da;
            occ_take(r, da);
            r.samples_passed += 16;
            break;
        }
        case NOP_DISPATCH: {   // (dispatch() writes the grid; the compare leaves it out)
            const auto d = payload<nvn_p_dispatch>(a, avail);
            r.grid[0] = (uint32_t)d.x, r.grid[1] = (uint32_t)d.y, r.grid[2] = (uint32_t)d.z;
            break;
        }
        default:
            apply_state<false>(r, h.op, a, avail, [&] { return gens.data(); }, [](uint64_t at, uint64_t& v) { host->gpu_read(at, &v, 8); });
            break;
        }
        p += h.size;
    }
}

static PartPlan plan;
static void fresh(bool want_before_draw = false) {
    std::fill(mem.begin(), mem.end(), 0);
    rec_parts = 0, part_work = 0, part_end_wanted = false, pass_open_now = false, before_draw = want_before_draw;
    occ_pending.clear();
    occ_on_now = false;
    occ_part_lo = UINT64_MAX, occ_part_hi = 0;
    plan.fallback_capacity = 0;
}
std::atomic<int64_t> st_skip_tail_splits{0};
int part_plan_mode() { return 1; }
static NvnState s0;
static const uint64_t gens0[8] = {1, 2, 3, 4, 5, 6, 7, 8};

static void placement() {
    fresh();
    Stream st;
    st.tex(0, 1);
    st.draws(40);
    st.dispatch();
    const size_t c1 = st.tex(1, 2);
    st.draws(130);
    st.dispatch();
    const size_t c2 = st.tex(2, 3);
    st.draws(512);
    const size_t c3 = st.draw();   // (the 513th: the part ended at 512 draws, inside a pass)
    st.tex(3, 4);
    st.draws(87);
    st.end();
    plan_run(plan, s0, gens0, st.at(0), nullptr, false);
    CHECK(plan.n == 3, "%d cuts planned, not 3", (int)plan.n);
    if (plan.n >= 3) {
        CHECK(plan.cuts[0].at == st.at(c1), "the first part does not end after the dispatch past 32 draws");
        CHECK(plan.cuts[1].at == st.at(c2), "the second part does not end after the dispatch past 120 draws");
        CHECK(plan.cuts[2].at == st.at(c3), "the third part does not end at 512 draws");
        CHECK(!plan.cuts[0].pass_open && !plan.cuts[1].pass_open && plan.cuts[2].pass_open, "the passes at the cuts");
        CHECK(plan.cuts[0].exact && plan.cuts[1].exact && plan.cuts[2].exact, "a cut not exact");
    }
    CHECK(plan.stop == nullptr, "a stop with no wait");
    const int d = replay_model(st, 0, s0, gens0, plan);
    CHECK(d == 0, "%d cuts differ from the replay (-1: one not reached)", d);
}

/// RX_VK_FALLBACK_OVERLAP's batch as the walk models it: a direct mesh draw it queues opens no pass; one the batch has no
/// room for, or an op that is not state, draws the batch first (the pass opens). 30 dispatches, a mesh draw, an op, a mesh
/// draw: the part's 32nd op is the second mesh draw, and it ends there only while no pass is open
static void fallback_batch_case() {
    static NvnState s;
    std::memcpy(&s, &s0, sizeof s);
    s.has_prog = true;
    const uint8_t data[16] = {1};
    const nvn_p_update_ub ub{0x500, 16};
    struct Case { uint32_t capacity; bool state_between; bool cut_at_mesh; const char* what; };
    for (const Case& c : {Case{8, true, true, "queued, a texture bind between"},
                          Case{8, false, false, "a uniform update between draws the batch"},
                          Case{1, true, false, "a batch of one: the second draws the first"},
                          Case{0, true, false, "no batching"}}) {
        fresh();
        plan.fallback_capacity = c.capacity;
        Stream st;
        for (int i = 0; i < 30; i++) st.dispatch();
        st.mesh();
        if (c.state_between) st.tex(1, 2);
        else st.raw(NOP_UPDATE_UB, &ub, sizeof ub, data, 16);
        st.mesh();
        const size_t after = st.tex(2, 3);
        st.draws(5);
        st.dispatch();
        const size_t last = st.end();
        plan_run(plan, s, gens0, st.at(0), nullptr, false);
        CHECK(plan.n == 1 && plan.cuts[0].at == st.at(c.cut_at_mesh ? after : last),
              "%s: the part does not end %s (%d cuts)", c.what, c.cut_at_mesh ? "after the second mesh draw" : "after the dispatch",
              (int)plan.n);
        const int d = replay_model(st, 0, s, gens0, plan);
        CHECK(d == 0, "%s: %d cuts differ from the replay", c.what, d);
    }
}

static void before_draw_case() {
    fresh(true);
    put64(0x3000, 1);   // (the condition below: 1 against 0, not drawn)
    Stream st;
    st.draws(40);
    st.dispatch();
    st.tex(1, 2);
    st.mesh();
    st.cond(0x3000);
    st.draw();   // (a plain draw that is not drawn: the part does not begin here)
    st.render_on();
    const size_t c1 = st.draw();
    st.draws(10);
    st.end();
    plan_run(plan, s0, gens0, st.at(0), nullptr, false);
    CHECK(plan.n == 1 && plan.cuts[0].at == st.at(c1), "the part does not begin with the next plain draw (%d cuts)", (int)plan.n);
    const int d = replay_model(st, 0, s0, gens0, plan, false);
    CHECK(d == 0, "%d cuts differ from the replay", d);
}

static size_t tail(Stream& st) {   // (a part past 32 draws, ended by a dispatch: one cut, at the bind after it)
    st.draws(40);
    st.dispatch();
    const size_t at = st.tex(1, 2);
    st.end();
    return at;
}
static bool one_exact_cut(const Stream& st, const NvnState& s = s0) {
    plan_run(plan, s, gens0, st.at(0), nullptr, false);
    return plan.n == 1 && plan.cuts[0].exact;
}
/// One cut, and inexact (no cut at all is not that: the walk stopped)
static bool one_inexact_cut(const Stream& st, const NvnState& s = s0) {
    plan_run(plan, s, gens0, st.at(0), nullptr, false);
    return plan.n == 1 && !plan.cuts[0].exact;
}
/// A condition: snapped at its submit, the cut after it exact; read from live memory, inexact, the walk reading memory as it
/// is (here nothing writes it, so the replay's state is the plan's at an inexact cut too)
static void conditions() {
    fresh();
    Stream snapped;
    snapped.render_on();
    tail(snapped);
    CHECK(one_exact_cut(snapped), "a cut after a snapped condition is not exact");
    fresh();
    Stream snapped_off;
    snapped_off.op(NOP_RENDER_COND, nvn_p_render_cond{0, 1, 0, 1, 0});   // (snapped, 1 against 0: not drawn)
    tail(snapped_off);
    CHECK(one_exact_cut(snapped_off) && !plan.cuts[0].s.render_enabled, "a snapped condition's own words not taken");
    fresh();
    put64(0x1000, 1);   // (1 against 0 at 0x1010: not drawn)
    Stream live;
    live.cond(0x1000);
    tail(live);
    CHECK(one_inexact_cut(live), "a cut after a condition on live memory is exact");
    CHECK(plan.n == 1 && !plan.cuts[0].s.render_enabled, "the walk did not read the condition's words from memory");
    const int d = replay_model(live, 0, s0, gens0, plan, false);
    CHECK(d == 0, "%d cuts differ from the replay", d);
    fresh();
    put64(0x1010, 1);   // (0 against 1: not drawn)
    Stream second;
    second.cond(0x1000);
    tail(second);
    CHECK(one_inexact_cut(second) && !plan.cuts[0].s.render_enabled, "a live condition's second word not read");
    fresh();
    Stream after;
    after.cond(0x1000);   // (0 == 0: drawn)
    after.render_on();    // (a snapped one after it: still inexact)
    tail(after);
    CHECK(one_inexact_cut(after), "a snapped condition made the cuts after a live one exact again");
}

/// A colour clear of no channels begins no pass, so a part can end after it (the walk takes a channel's target as bound:
/// where none is, the replay opens no pass, and its part ends where the plan has none: the check counts those)
static void clears() {
    fresh();
    static NvnState s;
    std::memcpy(&s, &s0, sizeof s);
    s.raster_discard = true;   // (the draws record nothing and open no pass)
    for (int mask : {0, 0xF}) {
        Stream st;
        st.op(NOP_CLEAR_COLOR, nvn_p_clear_color{0, mask, {0, 0, 0, 0}});
        st.draws(40);
        st.end();
        plan_run(plan, s, gens0, st.at(0), nullptr, false);
        CHECK((int)plan.n == (mask ? 0 : 1), "a colour clear of mask %#x: %d cuts, not %d", mask, (int)plan.n, mask ? 0 : 1);
    }
}

/// The replay's hook (plan_at) at each op, as replay() calls it. ends: the ops the replay's part ends come right before,
/// (tail: skip-tail's, made in the op before them). Returns the replay's part ends that were where the plan had one
static int64_t run_hook(const Stream& st, const std::vector<size_t>& ends, size_t tail_end = SIZE_MAX,
                        size_t want_from = SIZE_MAX) {
    plan_st = decltype(plan_st){};
    plan_start(plan, s0, st.at(0), nullptr);
    for (size_t off = 0;;) {
        const uint8_t* q = st.at(off);
        if (off == want_from) part_end_wanted = true;   // (maybe_split asked, after the op before: ended before a draw)
        if (std::find(ends.begin(), ends.end(), off) != ends.end() || off == tail_end) {   // (split_part)
            rec_parts++, part_work = 0, part_end_wanted = false, pass_open_now = false;
            if (off == tail_end) st_skip_tail_splits++;
        }
        plan_at(plan, s0, q, nullptr);
        nvn_op_hdr h;
        std::memcpy(&h, q, 8);
        if (h.op == NOP_END) break;
        off += h.size;
    }
    CHECK(plan_st.real == (int64_t)ends.size() + (tail_end != SIZE_MAX), "%lld part ends counted", (long long)plan_st.real);
    return plan_st.real_planned;
}
static void hooks() {
    fresh(true);   // (a part ends before a plain draw)
    pass_open_now = true;
    Stream st;
    st.draws(512);   // (the ceiling in a pass: the part ends before the next plain draw)
    const size_t w = st.op(NOP_WAIT_EVENT, nvn_p_wait_event{0x4000, 0, 1});
    const size_t d = st.draw();
    st.draws(3);
    st.end();
    CHECK(run_hook(st, {d}, SIZE_MAX, w) == 1, "the part end before the draw after a met wait was not planned");
    fresh();
    Stream ts;
    ts.draws(31);
    const size_t disp = ts.dispatch();   // (the 32nd: the plan ends the part after it; skip-tail ended it before it)
    ts.tex(1, 2);
    ts.draws(3);
    ts.end();
    nvn_op_hdr h;
    std::memcpy(&h, ts.at(disp), 8);
    CHECK(run_hook(ts, {}, disp + h.size) == 0, "skip-tail's part end, before its dispatch, counted where the plan's is");
    fresh();
    Stream wc;
    wc.draws(31);
    wc.dispatch();   // (the 32nd, the pass closed: the part ends after it, at the wait)
    const size_t at_wait = wc.op(NOP_WAIT_EVENT, nvn_p_wait_event{0x4000, 0, 1});
    wc.draws(3);
    wc.end();
    CHECK(run_hook(wc, {at_wait}) == 1 && plan_st.checked == 1, "a cut planned at a wait was not checked (%lld)",
          (long long)plan_st.checked);
    // (the hook hands the check s0, the state before the 31 draws the plan counted: the compare must find them)
    CHECK(plan_st.differ == 1, "the cut at the wait was not compared (%lld differ)", (long long)plan_st.differ);
}

/// RX_VK_PART_ADAPTIVE on (its default): the parts are 32, 120, 240 and then 512 long, not 32 and then 120
static void adaptive() {
    fresh();
    the_rec.adaptive_mode = 1;
    Stream st;
    st.draws(40);
    st.dispatch();
    const size_t c1 = st.tex(1, 2);
    st.draws(130);
    st.dispatch();
    const size_t c2 = st.tex(2, 3);
    st.draws(130);
    st.dispatch();   // (131: a part of 120 would end here, one of 240 goes on)
    st.draws(107);
    st.dispatch();   // (239)
    st.dispatch();   // (240: the part ends here, not one op before or after)
    const size_t c3 = st.tex(3, 4);
    st.draws(10);
    st.dispatch();   // (251)
    st.end();
    plan_run(plan, s0, gens0, st.at(0), nullptr, false);
    the_rec.adaptive_mode = 0;
    CHECK(plan.n == 3 && plan.cuts[0].at == st.at(c1) && plan.cuts[1].at == st.at(c2) && plan.cuts[2].at == st.at(c3),
          "the parts are not 32, 120 and 240 long with RX_VK_PART_ADAPTIVE on (%d cuts)", (int)plan.n);
    const int d = replay_model(st, 0, s0, gens0, plan);
    CHECK(d == 0, "%d cuts differ from the replay", d);
}

static void wait() {
    fresh();
    Stream st;
    st.draws(10);
    const size_t w = st.op(NOP_WAIT_EVENT, nvn_p_wait_event{0x4000, 0, 1});
    const size_t after = st.draws(1);
    st.draws(21);   // (10 + 22 draws and the dispatch: past 32 only with the replay's count)
    st.dispatch();
    const size_t c1 = st.tex(1, 2);
    st.end();
    plan_run(plan, s0, gens0, st.at(0), nullptr, false);
    CHECK(plan.stop == st.at(w) && plan.n == 0, "the walk did not stop at the wait (%d cuts)", (int)plan.n);
    part_work = 10;   // (the replay's count when it is past the wait)
    plan_run(plan, s0, gens0, st.at(after), nullptr, false);
    CHECK(plan.stop == nullptr && plan.n == 1 && plan.cuts[0].at == st.at(c1), "walked again after the wait: %d cuts", (int)plan.n);
    const int d = replay_model(st, after, s0, gens0, plan);
    CHECK(d == 0, "%d cuts differ from the replay", d);
}

static void uniform_updates() {
    fresh();
    Stream st;
    const uint8_t data[16] = {1};
    const nvn_p_update_ub none{0x500, 0}, one{0x500, 16}, short_one{0x500, 64};
    st.raw(NOP_UPDATE_UB, &none, sizeof none);
    st.raw(NOP_UPDATE_UB, &one, sizeof one, data, 16);
    st.raw(NOP_UPDATE_UB, &short_one, sizeof short_one, data, 16);   // (says 64 bytes, has 16)
    st.draws(40);
    st.dispatch();
    st.tex(1, 2);
    st.end();
    plan_run(plan, s0, gens0, st.at(0), nullptr, false);
    CHECK(plan.n == 1 && plan.cuts[0].ub_n == 1, "%lld uniform updates before the cut, not 1", plan.n ? (long long)plan.cuts[0].ub_n : -1ll);
    const int d = replay_model(st, 0, s0, gens0, plan);
    CHECK(d == 0, "%d cuts differ from the replay", d);
}

static void occlusion() {
    fresh();
    static volatile uint64_t host_counts[1 << 17];
    occ_host = host_counts;
    static NvnState s;
    std::memcpy(&s, &s0, sizeof s);
    s.occ_limit = 100;
    Stream st;
    st.reset();
    nvn_p_bind_state depth_only{};
    depth_only.kind = 2;   // (the channel mask: no colour written)
    st.op(NOP_BIND_STATE, depth_only);
    st.draws(40);
    st.reset();            // (a run with no report: queued to be freed, by the replay)
    st.dispatch();
    st.tex(1, 2);
    st.end();
    plan_run(plan, s, gens0, st.at(0), nullptr, false);
    CHECK(occ_pending.empty() && occ_part_lo == UINT64_MAX, "the walk queued %d runs or noted the part's queries",
          (int)occ_pending.size());
    CHECK(plan.n == 1 && plan.cuts[0].s.occ_next == 40 && plan.cuts[0].s.occ_on, "the walk's state took no queries");
    const int d = replay_model(st, 0, s, gens0, plan);
    CHECK(d == 0, "%d cuts differ from the replay", d);
    CHECK(!occ_pending.empty() && occ_part_lo == 0, "the model of the replay queued nothing (the case proves nothing)");
    occ_host = nullptr;
}

/// A program bind's record that carries the program as it was at the bind (nvn_p_bind_program_at, HOS_NVN_PROG_COPY): the
/// walk's state takes that copy, as the replay does, not the object the record points at (the game set it again since). The
/// model replay runs the same apply_state, so the program each cut must begin with is checked here as a value: serial 0x11
/// is the bind's, 0x12 the object's now
static void program_copy() {
    static nvn_prog at_bind, live;
    std::memset(&at_bind, 0, sizeof at_bind);
    std::memset(&live, 0, sizeof live);
    at_bind.nstage = 2, at_bind.serial = 0x11;
    live.nstage = 2, live.serial = 0x12;
    const nvn_p_bind_program_at with_copy{{&live, 0x1f}, at_bind};
    fresh();
    Stream st;
    st.op(NOP_BIND_PROGRAM, with_copy);
    tail(st);
    plan_run(plan, s0, gens0, st.at(0), nullptr, false);
    CHECK(plan.n == 1, "the copy: %d cuts, not 1", (int)plan.n);
    if (plan.n == 1) {
        const NvnState& c = plan.cuts[0].s;
        CHECK(c.has_prog && c.prog.serial == 0x11, "the walk begins the part with serial 0x%llx, the bind's was 0x11",
              (unsigned long long)c.prog.serial);
        CHECK(c.bind_gen == s0.bind_gen + 1, "the copy: bind_gen %llu, not %llu", (unsigned long long)c.bind_gen,
              (unsigned long long)s0.bind_gen + 1);
    }
    CHECK(replay_model(st, 0, s0, gens0, plan) == 0, "the copy: the walk's cut differs from the replay");
    // the same program bound again, its object set again since: its descriptors stand, bind_gen kept
    static NvnState bound;
    std::memcpy(&bound, &s0, sizeof bound);
    bound.prog = at_bind, bound.has_prog = true;
    fresh();
    Stream again;
    again.op(NOP_BIND_PROGRAM, with_copy);
    tail(again);
    plan_run(plan, bound, gens0, again.at(0), nullptr, false);
    CHECK(plan.n == 1 && plan.cuts[0].s.bind_gen == bound.bind_gen && plan.cuts[0].s.prog.serial == 0x11,
          "the same program again: %d cuts, bind_gen %llu (was %llu), serial 0x%llx", (int)plan.n,
          plan.n ? (unsigned long long)plan.cuts[0].s.bind_gen : 0ull, (unsigned long long)bound.bind_gen,
          plan.n ? (unsigned long long)plan.cuts[0].s.prog.serial : 0ull);
    // the pointer alone (HOS_NVN_PROG_COPY=0, or an older exe): the object as it is
    fresh();
    Stream pointer;
    pointer.op(NOP_BIND_PROGRAM, nvn_p_bind_program{&live, 0x1f});
    tail(pointer);
    plan_run(plan, s0, gens0, pointer.at(0), nullptr, false);
    CHECK(plan.n == 1 && plan.cuts[0].s.has_prog && plan.cuts[0].s.prog.serial == 0x12,
          "the pointer alone: %d cuts, serial 0x%llx, not the object's 0x12", (int)plan.n,
          plan.n ? (unsigned long long)plan.cuts[0].s.prog.serial : 0ull);
    CHECK(replay_model(pointer, 0, s0, gens0, plan) == 0, "the pointer alone: the walk's cut differs from the replay");
}

static void fault() {
    fresh();
    Stream st;
    st.draws(40);
    st.dispatch();
    st.tex(1, 2);
    st.draws(130);
    st.dispatch();
    st.tex(2, 3);
    st.end();
    plan_run(plan, s0, gens0, st.at(0), nullptr, true);
    const int d = replay_model(st, 0, s0, gens0, plan);
    CHECK(d > 0, "=check-fault's walk did not differ from the replay");
}

static void fields() {
    static PlanCut c;
    std::memcpy(&c.s, &s0, sizeof c.s);
    std::copy_n(gens0, 8, c.ubo_gen.begin());
    c.ub_n = 3;
    CHECK(plan_differs(c, s0, gens0, 3) == nullptr, "a state differs from itself");
    int named = 0;
    for (const auto& f : kPlanFields) {
        static NvnState t;
        std::memcpy(&t, &s0, sizeof t);
        reinterpret_cast<uint8_t*>(&t)[f.at + f.n - 1] ^= 0x5a;
        const char* what = plan_differs(c, t, gens0, 3);
        CHECK(what && !std::strcmp(what, f.name), "%s changed: %s", f.name, what ? what : "the same");
        named++;
    }
    uint64_t g[8];
    std::copy_n(gens0, 8, g);
    g[7]++;
    CHECK(plan_differs(c, s0, g, 3) != nullptr, "the ubo gens not compared");
    CHECK(plan_differs(c, s0, gens0, 4) != nullptr, "the uniform update count not compared");
    std::printf("%d fields named\n", named);
}

int main() {
    placement();
    adaptive();
    before_draw_case();
    fallback_batch_case();
    conditions();
    wait();
    uniform_updates();
    program_copy();
    occlusion();
    clears();
    hooks();
    fault();
    fields();
    if (failures) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    return 0;
}
"""


def cut_sources():
    replay = (VK / "vk_replay.cpp").read_text(encoding="utf-8")
    pool = "constexpr uint64_t kOccPool = 1 << 16;"
    if pool not in replay:
        fail("vk_replay.cpp: " + pool + " not found")
    pieces = [
        re.search(r"constexpr int kMaxParts = \d+;", replay).group(0),
        pool,
        re.search(r"constexpr uint64_t kOccRun = \d+;", replay).group(0),
        "static VkQueryPool occ_pool = VK_NULL_HANDLE;",
        block(replay, "struct OccReport {") + ";",
        "static std::deque<OccReport> occ_pending;",
        between(replay, "[[gnu::noinline, gnu::cold]] void payload_short(", "template <class T>\nT payload("),
        "template <class T>\n" + block(replay, "T payload(const uint8_t* a, uint32_t bytes) {"),
        block(replay, "bool handles_unchanged(const uint64_t* have"),
        block(replay, "bool buf_unchanged(int32_t stage"),
        block(replay, "void occ_counter_reset(NvnState& s, uint64_t value"),
        block(replay, "struct OccRun {") + ";",
        block(replay, "OccRun occ_close(NvnState& s, bool samples_passed) {"),
        block(replay, "bool occ_all() {"),
        block(replay, "void occ_take(NvnState& s, DrawArgs& da"),
        between(replay, "template <bool kReal, class Gens, class Cond>", "\n// ---- the part plan (RX_VK_PART_PLAN): a walk"),
        between(replay, "struct PlanCut {", "\nvoid replay(VkCommandBuffer& cmd"),
        between(replay, "struct PartLimits {", "void maybe_split(VkCommandBuffer& cmd) {"),
        between(replay, "void plan_run(PartPlan& plan, const NvnState& s0, const uint64_t* ubo_gen0, const uint8_t* p, "
                        "const uint8_t* end, bool fault) {", "struct {\n    int64_t walks"),
        between(replay, "struct {\n    int64_t walks", "\nstd::atomic<int64_t> st_early_splits"),
    ]
    return replay, pieces


# Each control breaks one piece of the walk (or of the compare), as a change of the cut source: each must fail
VARIANTS = {
    "late": ("        c.at = at, c.exact = exact,", "        c.at = at + ((const nvn_op_hdr*)at)->size, c.exact = exact,"),
    "no-wait-stop": ("        case NOP_WAIT_EVENT: plan.stop = p; return;", "        case NOP_WAIT_EVENT: break;"),
    "ub-any": ("            if (u.size && u.size <= avail - sizeof u) ub_n++;", "            (void)u;\n            ub_n++;"),
    "live-exact": ("        host->gpu_read(at, &v, 8);\n        exact = false;", "        host->gpu_read(at, &v, 8);"),
    "cond-not-read": ("        host->gpu_read(at, &v, 8);\n        exact = false;", "        v = 0;\n        exact = false;"),
    "second-word-not-read": ("            cond(r.addr + 16, y);", "            (void)0;"),
    "snapped-words-dropped": ("        uint64_t x = r.x, y = r.y;", "        uint64_t x = 0, y = 0;"),
    "never-exact": ("    bool exact = true;\n    int64_t ub_n = 0;", "    bool exact = false;\n    int64_t ub_n = 0;"),
    "draw-guard-dropped": ("(h.op == NOP_DRAW || h.op == NOP_DRAW_IDX || h.op == NOP_DRAW_INDIRECT) && drawn) cut(p);",
                           "(h.op == NOP_DRAW || h.op == NOP_DRAW_IDX || h.op == NOP_DRAW_INDIRECT)) cut(p);"),
    "work-from-zero": ("    int64_t work = part_work;", "    int64_t work = 0;"),
    "occ-side-effects": ("            occ_take(s, da, true);", "            occ_take(s, da);"),
    "check-after-the-walk": ("    if (plan.next < plan.n && p == plan.cuts[plan.next].at) plan_check(plan, s);\n"
                             "    if (plan.stop && p == plan.stop) plan_start(plan, s, p + ((const nvn_op_hdr*)p)->size, end);",
                             "    if (plan.stop && p == plan.stop) plan_start(plan, s, p + ((const nvn_op_hdr*)p)->size, end);\n"
                             "    if (plan.next < plan.n && p == plan.cuts[plan.next].at) plan_check(plan, s);"),
    "walk-after-the-wait": ("    if (plan.stop && p == plan.stop) plan_start(plan, s, p + ((const nvn_op_hdr*)p)->size, end);",
                            "    if (plan.stop && p == plan.stop + ((const nvn_op_hdr*)plan.stop)->size) plan_start(plan, s, p, end);"),
    "tail-at-the-next-op": ("plan_real_cut(plan, i < tail ? plan.op : p);", "plan_real_cut(plan, p);"),
    "clear-mask-ignored": ("(payload<nvn_p_clear_color>(a, avail).mask & 0xF)", "true"),
    "draw-no-pass": ("            else if (drawn) pass = true;", "            else (void)drawn;"),
    "queued-draw-opens-pass": ("            if (queue) deferred++;", "            if (queue) deferred++, pass = true;"),
    "batch-room-ignored": ("[&] { return deferred < plan.fallback_capacity; }", "[&] { return true; }"),
    "batch-drawn-no-pass": ("            deferred = 0;\n            pass = true;", "            deferred = 0;"),
    "no-ceiling": ("(work >= lim.max || !pass)", "(!pass)"),
    "legacy-thresholds": ("part_threshold(parts, lim.first, lim.min, lim.max, part_ramps(mode))",
                          "part_threshold(parts, lim.first, lim.min, lim.max, false)"),
    "check-compares-nothing": ("    if (const char* what = plan_differs(c, s, ubo_gen_for(s), ub_gen - plan.ub0)) {",
                               "    if (const char* what = nullptr) {"),
    "before-draw-ignored": ("            if (part_ends_before_draw()) want = true;\n            else cut(p + h.size);",
                            "            cut(p + h.size);"),
    "bind-copy-ignored": ("        if (prog && avail >= sizeof(nvn_p_bind_program_at)) {", "        if (false) {"),
    "bind-copy-unguarded": ("prog && avail >= sizeof(nvn_p_bind_program_at)", "prog"),
    "grid-compared": ("    PLAN_FIELD(occ_overflow), PLAN_FIELD(occ_color),", "    PLAN_FIELD(occ_overflow), PLAN_FIELD(occ_color), PLAN_FIELD(grid),"),
}

# The source checks' controls: the replay's source changed so, the census must fail
SOURCE_VARIANTS = {
    "member-left-out": ("PLAN_FIELD(tex), ", ""),
    "state-op-in-replay": ("        case NOP_BEGIN: case NOP_JUMP: case NOP_CALL: break;\n        // ---- memory the stream writes",
                           "        case NOP_BEGIN: case NOP_JUMP: case NOP_CALL: break;\n        case NOP_STENCIL: break;\n"
                           "        // ---- memory the stream writes"),
}


def nvn_state_members():
    """The members vk_state.h's NvnState declares, by name"""
    text = (VK / "vk_state.h").read_text(encoding="utf-8")
    body = block(text, "struct NvnState {")
    body = body[body.index("{") + 1:body.rindex("}")]
    body = re.sub(r"//[^\n]*", "", body)
    while re.search(r"\{[^{}]*\}", body):
        body = re.sub(r"\{[^{}]*\}", "", body)
    body = re.sub(r"\[[^\]]*\]", "", body)
    body = re.sub(r"=[^,;]*", "", body)
    names = []
    for stmt in body.split(";"):
        if not stmt.strip():
            continue
        for part in stmt.split(","):
            names.append(re.findall(r"\w+", part)[-1])
    return names


def source_checks(replay):
    members = nvn_state_members()
    if len(members) < 40:
        fail("vk_state.h: %d NvnState members read: the parse is broken" % len(members))
    table = re.findall(r"PLAN_FIELD\((\w+)\)", between(replay, "const struct {\n    const char* name;", "#undef PLAN_FIELD"))
    missing = [m for m in members if m not in table and m != "grid"]
    if missing:
        fail("NvnState members the check does not compare (vk_replay.cpp kPlanFields): " + ", ".join(missing))
    if "grid" in table or set(table) - set(members):
        fail("kPlanFields: grid, or a name NvnState does not have: " + ", ".join(sorted(set(table) - set(members))))
    loop = block(replay, "void replay(VkCommandBuffer& cmd, NvnState& s, const uint8_t* p, const TurfActorSnapshot& turf_actor")
    if "apply_state<true>(s, h.op, a, avail," not in loop:
        fail("replay() does not apply the state ops with apply_state")
    state_ops = re.findall(r"case (NOP_\w+):", between(replay, "inline bool apply_state(", "\n// ---- the part plan (RX_VK_PART_PLAN): a walk"))
    if len(state_ops) < 25 or [op for op in state_ops if "case %s:" % op in loop]:
        fail("a state op is still a case of replay()'s own: the plan's walk would not see it")
    walk = block(replay, "void plan_run(PartPlan& plan, const NvnState& s0, const uint64_t* ubo_gen0, const uint8_t* p, const uint8_t* end, bool fault) {")
    if [op for op in state_ops if "case %s:" % op in walk]:
        fail("plan_run applies a state op of its own, not apply_state's")
    hook = "        if (plan_on) plan_at(plan, s, p, end);"
    if loop.count(hook) != 1 or not loop.index("split_part(cmd);") < loop.index(hook) < loop.index("switch (h.op) {"):
        fail("replay() does not call plan_at once an op, after the part end a draw asks for and before the op")
    if "const PartLimits& lim = part_limits();" not in block(replay, "void maybe_split(VkCommandBuffer& cmd) {"):
        fail("maybe_split does not take its limits from part_limits (plan_run's)")
    if "part_ramps(mode)" not in block(replay, "void maybe_split(VkCommandBuffer& cmd) {"):
        fail("maybe_split does not ask part_ramps whether its parts ramp (plan_run does)")
    if "SW(RX_VK_PART_PLAN," not in (VK / "switches.def").read_text(encoding="utf-8"):
        fail("gpu/vk/switches.def has no RX_VK_PART_PLAN row")
    return len(members)


def build_and_run(cxx, pieces, tmp, variant=None):
    src = "\n".join(pieces)
    if variant:
        old, new = VARIANTS[variant]
        if src.count(old) != 1:
            fail("control %s: its text is in the cut source %d times" % (variant, src.count(old)))
        src = src.replace(old, new)
    cpp = tmp / ("plan_%s.cpp" % (variant or "good"))
    cpp.write_text(PRELUDE + src + HARNESS, encoding="utf-8")
    exe = tmp / ("plan_%s.exe" % (variant or "good"))
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    cmd = [cxx, "-std=c++20", "-O1", "-Wall", "-Wno-unused-function", "-Wno-unused-variable", "-I" + str(VK), str(cpp), "-o", str(exe)]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=300, creationflags=flags)
    if r.returncode:
        print(r.stdout + r.stderr)
        fail("compile failed for " + (variant or "the walk"))
    r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120, creationflags=flags)
    return r.returncode, (r.stdout + r.stderr).strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "clang++"))
    args = parser.parse_args()
    replay, pieces = cut_sources()
    members = source_checks(replay)
    for name, (old, new) in SOURCE_VARIANTS.items():
        if replay.count(old) != 1:
            fail("control %s: its text is in vk_replay.cpp %d times" % (name, replay.count(old)))
        try:
            source_checks(replay.replace(old, new))
        except SystemExit:
            continue
        fail("control %s passed: the source checks would not see it" % name)
    with tempfile.TemporaryDirectory() as d:
        tmp = Path(d)
        rc, out = build_and_run(args.cxx, pieces, tmp)
        if rc:
            print(out)
            fail("the walk")
        for name in VARIANTS:
            rc, vout = build_and_run(args.cxx, pieces, tmp, name)
            if not rc:
                print(vout)
                fail("control %s passed: the check would not see it" % name)
    print("test_part_plan: ok (%d NvnState members, %s; %d controls fail)" % (members, out.splitlines()[-1] if out else "",
                                                                         len(VARIANTS) + len(SOURCE_VARIANTS)))


if __name__ == "__main__":
    main()

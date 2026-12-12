// RX_VK_PART_PLAN (vk_replay.cpp plan_run, cut; parallel-replay.md): a walk of a command buffer ahead of its replay, with the
// state alone, that says where its parts end and the state each begins with, against a model of the replay on made-up op
// streams; its mutants are the old controls. And the replay applies every state op through apply_state, which the walk shares.
#include "check.h"
#include "source_text.h"
#include "std_all.h"
#include <array>
#include <cstddef>
#include "gpu/vk/vk_state.h"
#include "gpu/vk/part_adaptive_fast.h"
#include <regex>
using namespace mkwvk;
namespace part_adaptive_fast = mkwvk::part_adaptive_fast;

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
#include "cut/part_max_parts.inc"
;
constexpr uint64_t kOccPool = 1 << 16;
#include "cut/part_occ_run.inc"
;
static VkQueryPool occ_pool = VK_NULL_HANDLE;
#include "cut/part_occ_report.inc"
;
static std::deque<OccReport> occ_pending;
#include "cut/part_payload.inc"
#include "cut/part_occ_struct.inc"
;
#include "cut/part_walk.inc"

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
#define PCHECK(cond, ...) do { if (!(cond)) { failures++; std::printf("FAIL %s: ", __func__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static void put64(uint64_t a, uint64_t v) { std::memcpy(mem.data() + a, &v, 8); }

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
    PCHECK(plan.n == 3, "%d cuts planned, not 3", (int)plan.n);
    if (plan.n >= 3) {
        PCHECK(plan.cuts[0].at == st.at(c1), "the first part does not end after the dispatch past 32 draws");
        PCHECK(plan.cuts[1].at == st.at(c2), "the second part does not end after the dispatch past 120 draws");
        PCHECK(plan.cuts[2].at == st.at(c3), "the third part does not end at 512 draws");
        PCHECK(!plan.cuts[0].pass_open && !plan.cuts[1].pass_open && plan.cuts[2].pass_open, "the passes at the cuts");
        PCHECK(plan.cuts[0].exact && plan.cuts[1].exact && plan.cuts[2].exact, "a cut not exact");
    }
    PCHECK(plan.stop == nullptr, "a stop with no wait");
    const int d = replay_model(st, 0, s0, gens0, plan);
    PCHECK(d == 0, "%d cuts differ from the replay (-1: one not reached)", d);
}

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
        PCHECK(plan.n == 1 && plan.cuts[0].at == st.at(c.cut_at_mesh ? after : last),
              "%s: the part does not end %s (%d cuts)", c.what, c.cut_at_mesh ? "after the second mesh draw" : "after the dispatch",
              (int)plan.n);
        const int d = replay_model(st, 0, s, gens0, plan);
        PCHECK(d == 0, "%s: %d cuts differ from the replay", c.what, d);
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
    PCHECK(plan.n == 1 && plan.cuts[0].at == st.at(c1), "the part does not begin with the next plain draw (%d cuts)", (int)plan.n);
    const int d = replay_model(st, 0, s0, gens0, plan, false);
    PCHECK(d == 0, "%d cuts differ from the replay", d);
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
static bool one_inexact_cut(const Stream& st, const NvnState& s = s0) {
    plan_run(plan, s, gens0, st.at(0), nullptr, false);
    return plan.n == 1 && !plan.cuts[0].exact;
}
static void conditions() {
    fresh();
    Stream snapped;
    snapped.render_on();
    tail(snapped);
    PCHECK(one_exact_cut(snapped), "a cut after a snapped condition is not exact");
    fresh();
    Stream snapped_off;
    snapped_off.op(NOP_RENDER_COND, nvn_p_render_cond{0, 1, 0, 1, 0});   // (snapped, 1 against 0: not drawn)
    tail(snapped_off);
    PCHECK(one_exact_cut(snapped_off) && !plan.cuts[0].s.render_enabled, "a snapped condition's own words not taken");
    fresh();
    put64(0x1000, 1);   // (1 against 0 at 0x1010: not drawn)
    Stream live;
    live.cond(0x1000);
    tail(live);
    PCHECK(one_inexact_cut(live), "a cut after a condition on live memory is exact");
    PCHECK(plan.n == 1 && !plan.cuts[0].s.render_enabled, "the walk did not read the condition's words from memory");
    const int d = replay_model(live, 0, s0, gens0, plan, false);
    PCHECK(d == 0, "%d cuts differ from the replay", d);
    fresh();
    put64(0x1010, 1);   // (0 against 1: not drawn)
    Stream second;
    second.cond(0x1000);
    tail(second);
    PCHECK(one_inexact_cut(second) && !plan.cuts[0].s.render_enabled, "a live condition's second word not read");
    fresh();
    Stream after;
    after.cond(0x1000);   // (0 == 0: drawn)
    after.render_on();    // (a snapped one after it: still inexact)
    tail(after);
    PCHECK(one_inexact_cut(after), "a snapped condition made the cuts after a live one exact again");
}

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
        PCHECK((int)plan.n == (mask ? 0 : 1), "a colour clear of mask %#x: %d cuts, not %d", mask, (int)plan.n, mask ? 0 : 1);
    }
}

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
    PCHECK(plan_st.real == (int64_t)ends.size() + (tail_end != SIZE_MAX), "%lld part ends counted", (long long)plan_st.real);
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
    PCHECK(run_hook(st, {d}, SIZE_MAX, w) == 1, "the part end before the draw after a met wait was not planned");
    fresh();
    Stream ts;
    ts.draws(31);
    const size_t disp = ts.dispatch();   // (the 32nd: the plan ends the part after it; skip-tail ended it before it)
    ts.tex(1, 2);
    ts.draws(3);
    ts.end();
    nvn_op_hdr h;
    std::memcpy(&h, ts.at(disp), 8);
    PCHECK(run_hook(ts, {}, disp + h.size) == 0, "skip-tail's part end, before its dispatch, counted where the plan's is");
    fresh();
    Stream wc;
    wc.draws(31);
    wc.dispatch();   // (the 32nd, the pass closed: the part ends after it, at the wait)
    const size_t at_wait = wc.op(NOP_WAIT_EVENT, nvn_p_wait_event{0x4000, 0, 1});
    wc.draws(3);
    wc.end();
    PCHECK(run_hook(wc, {at_wait}) == 1 && plan_st.checked == 1, "a cut planned at a wait was not checked (%lld)",
          (long long)plan_st.checked);
    PCHECK(plan_st.differ == 1, "the cut at the wait was not compared (%lld differ)", (long long)plan_st.differ);
}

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
    PCHECK(plan.n == 3 && plan.cuts[0].at == st.at(c1) && plan.cuts[1].at == st.at(c2) && plan.cuts[2].at == st.at(c3),
          "the parts are not 32, 120 and 240 long with RX_VK_PART_ADAPTIVE on (%d cuts)", (int)plan.n);
    const int d = replay_model(st, 0, s0, gens0, plan);
    PCHECK(d == 0, "%d cuts differ from the replay", d);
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
    PCHECK(plan.stop == st.at(w) && plan.n == 0, "the walk did not stop at the wait (%d cuts)", (int)plan.n);
    part_work = 10;   // (the replay's count when it is past the wait)
    plan_run(plan, s0, gens0, st.at(after), nullptr, false);
    PCHECK(plan.stop == nullptr && plan.n == 1 && plan.cuts[0].at == st.at(c1), "walked again after the wait: %d cuts", (int)plan.n);
    const int d = replay_model(st, after, s0, gens0, plan);
    PCHECK(d == 0, "%d cuts differ from the replay", d);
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
    PCHECK(plan.n == 1 && plan.cuts[0].ub_n == 1, "%lld uniform updates before the cut, not 1", plan.n ? (long long)plan.cuts[0].ub_n : -1ll);
    const int d = replay_model(st, 0, s0, gens0, plan);
    PCHECK(d == 0, "%d cuts differ from the replay", d);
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
    PCHECK(occ_pending.empty() && occ_part_lo == UINT64_MAX, "the walk queued %d runs or noted the part's queries",
          (int)occ_pending.size());
    PCHECK(plan.n == 1 && plan.cuts[0].s.occ_next == 40 && plan.cuts[0].s.occ_on, "the walk's state took no queries");
    const int d = replay_model(st, 0, s, gens0, plan);
    PCHECK(d == 0, "%d cuts differ from the replay", d);
    PCHECK(!occ_pending.empty() && occ_part_lo == 0, "the model of the replay queued nothing (the case proves nothing)");
    occ_host = nullptr;
}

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
    PCHECK(plan.n == 1, "the copy: %d cuts, not 1", (int)plan.n);
    if (plan.n == 1) {
        const NvnState& c = plan.cuts[0].s;
        PCHECK(c.has_prog && c.prog.serial == 0x11, "the walk begins the part with serial 0x%llx, the bind's was 0x11",
              (unsigned long long)c.prog.serial);
        PCHECK(c.bind_gen == s0.bind_gen + 1, "the copy: bind_gen %llu, not %llu", (unsigned long long)c.bind_gen,
              (unsigned long long)s0.bind_gen + 1);
    }
    PCHECK(replay_model(st, 0, s0, gens0, plan) == 0, "the copy: the walk's cut differs from the replay");
    static NvnState bound;
    std::memcpy(&bound, &s0, sizeof bound);
    bound.prog = at_bind, bound.has_prog = true;
    fresh();
    Stream again;
    again.op(NOP_BIND_PROGRAM, with_copy);
    tail(again);
    plan_run(plan, bound, gens0, again.at(0), nullptr, false);
    PCHECK(plan.n == 1 && plan.cuts[0].s.bind_gen == bound.bind_gen && plan.cuts[0].s.prog.serial == 0x11,
          "the same program again: %d cuts, bind_gen %llu (was %llu), serial 0x%llx", (int)plan.n,
          plan.n ? (unsigned long long)plan.cuts[0].s.bind_gen : 0ull, (unsigned long long)bound.bind_gen,
          plan.n ? (unsigned long long)plan.cuts[0].s.prog.serial : 0ull);
    fresh();
    Stream pointer;
    pointer.op(NOP_BIND_PROGRAM, nvn_p_bind_program{&live, 0x1f});
    tail(pointer);
    plan_run(plan, s0, gens0, pointer.at(0), nullptr, false);
    PCHECK(plan.n == 1 && plan.cuts[0].s.has_prog && plan.cuts[0].s.prog.serial == 0x12,
          "the pointer alone: %d cuts, serial 0x%llx, not the object's 0x12", (int)plan.n,
          plan.n ? (unsigned long long)plan.cuts[0].s.prog.serial : 0ull);
    PCHECK(replay_model(pointer, 0, s0, gens0, plan) == 0, "the pointer alone: the walk's cut differs from the replay");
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
    PCHECK(d > 0, "=check-fault's walk did not differ from the replay");
}

static void fields() {
    static PlanCut c;
    std::memcpy(&c.s, &s0, sizeof c.s);
    std::copy_n(gens0, 8, c.ubo_gen.begin());
    c.ub_n = 3;
    PCHECK(plan_differs(c, s0, gens0, 3) == nullptr, "a state differs from itself");
    int named = 0;
    for (const auto& f : kPlanFields) {
        static NvnState t;
        std::memcpy(&t, &s0, sizeof t);
        reinterpret_cast<uint8_t*>(&t)[f.at + f.n - 1] ^= 0x5a;
        const char* what = plan_differs(c, t, gens0, 3);
        PCHECK(what && !std::strcmp(what, f.name), "%s changed: %s", f.name, what ? what : "the same");
        named++;
    }
    uint64_t g[8];
    std::copy_n(gens0, 8, g);
    g[7]++;
    PCHECK(plan_differs(c, s0, g, 3) != nullptr, "the ubo gens not compared");
    PCHECK(plan_differs(c, s0, gens0, 4) != nullptr, "the uniform update count not compared");
    PCHECK(named > 0, "no field named");
}

TEST_CASE("the part plan's walk against a model of the replay") {
    for (void (*c)() : {placement, adaptive, before_draw_case, fallback_batch_case, conditions, wait, uniform_updates, program_copy,
                        occlusion, clears, hooks, fault, fields})
        c();
    CHECK(failures == 0);
}

static std::vector<std::string> state_members() {   // (vk_state.h's NvnState members, by name)
    std::string body = src_block(read_repo_file("gpu/vk/vk_state.h"), "struct NvnState {");
    body = body.substr(body.find('{') + 1, body.rfind('}') - body.find('{') - 1);
    body = std::regex_replace(body, std::regex("//[^\n]*"), "");
    for (std::string was; was != body;) was = body, body = std::regex_replace(body, std::regex("\\{[^{}]*\\}"), "");
    body = std::regex_replace(std::regex_replace(body, std::regex("\\[[^\\]]*\\]"), ""), std::regex("=[^,;]*"), "");
    std::vector<std::string> names;
    const std::regex word("\\w+");
    const std::regex sep("[;,]");
    for (std::sregex_token_iterator s(body.begin(), body.end(), sep, -1), e; s != e; ++s) {
        const std::string part = *s;
        std::string last;
        for (std::sregex_iterator w(part.begin(), part.end(), word), we; w != we; ++w) last = w->str();
        if (!last.empty()) names.push_back(last);
    }
    return names;
}

static std::string source_problem(const std::string& replay) {   // ("" when the replay's source is as the walk needs it)
    const auto members = state_members();
    if (members.size() < 40) return "the NvnState parse is broken";
    const size_t at = replay.find("const struct {\n    const char* name;");
    const std::string table = replay.substr(at, replay.find("#undef PLAN_FIELD", at) - at);
    std::vector<std::string> fields;
    const std::regex field("PLAN_FIELD\\((\\w+)\\)");
    for (std::sregex_iterator m(table.begin(), table.end(), field), e; m != e; ++m) fields.push_back((*m)[1]);
    for (const auto& m : members)
        if (m != "grid" && std::find(fields.begin(), fields.end(), m) == fields.end()) return "not compared: " + m;
    for (const auto& f : fields)
        if (f == "grid" || std::find(members.begin(), members.end(), f) == members.end()) return "kPlanFields has " + f;
    const std::string loop = src_block(replay, "void replay(VkCommandBuffer& cmd, NvnState& s, const uint8_t* p, const TurfActorSnapshot& turf_actor");
    if (!src_has(loop, "apply_state<true>(s, h.op, a, avail,")) return "replay() does not apply the state ops with apply_state";
    const size_t from = replay.find("inline bool apply_state(");
    const std::string apply = replay.substr(from, replay.find("\n// ---- the part plan (RX_VK_PART_PLAN): a walk", from) - from);
    const std::string walk = src_block(replay, "void plan_run(PartPlan& plan, const NvnState& s0, const uint64_t* ubo_gen0, const uint8_t* p, const uint8_t* end, bool fault) {");
    int ops = 0;
    const std::regex op("case (NOP_\\w+):");
    for (std::sregex_iterator m(apply.begin(), apply.end(), op), e; m != e; ++m, ops++)
        if (src_has(loop, "case " + (*m)[1].str() + ":") || src_has(walk, "case " + (*m)[1].str() + ":")) return "a state op of its own: " + (*m)[1].str();
    if (ops < 25) return "too few state ops";
    const std::string hook = "        if (plan_on) plan_at(plan, s, p, end);";
    if (src_count(loop, hook) != 1 || !(loop.find("split_part(cmd);") < loop.find(hook) && loop.find(hook) < loop.find("switch (h.op) {")))
        return "plan_at is not called once an op, after the part end a draw asks for, before the op";
    const std::string split = src_block(replay, "void maybe_split(VkCommandBuffer& cmd) {");
    if (!src_has(split, "const PartLimits& lim = part_limits();") || !src_has(split, "part_ramps(mode)")) return "maybe_split's limits";
    return "";
}

TEST_CASE("the replay's state ops are apply_state's, every NvnState member compared but grid") {
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp");
    CHECK(source_problem(replay) == "");
    CHECK(src_has(replay, "constexpr uint64_t kOccPool = 1 << 16;"));
    const std::pair<const char*, const char*> controls[] = {   // (the source check has teeth)
        {"PLAN_FIELD(tex), ", ""},
        {"        case NOP_BEGIN: case NOP_JUMP: case NOP_CALL: break;\n        // ---- memory the stream writes",
         "        case NOP_BEGIN: case NOP_JUMP: case NOP_CALL: break;\n        case NOP_STENCIL: break;\n        // ---- memory the stream writes"}};
    for (const auto& [from, to] : controls) {
        REQUIRE(src_count(replay, from) == 1);
        std::string broken = replay;
        broken.replace(broken.find(from), std::strlen(from), to);
        CHECK(source_problem(broken) != "");
    }
}

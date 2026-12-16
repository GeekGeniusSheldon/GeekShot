// Quick pipelines for draws whose full build is not done (quick_pipe.h, vk_draw.cpp quick_pipeline, cut; ported from Mako by
// sharkiix): a budget a frame, the caches asked first, one per entry, a busy driver-fault gate tried again, the full build
// replacing it; vk_draw.cpp's own per driver and RX_VK_QUICK_MS (one process each), and build_graphics/draw read in the source.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include "gpu/vk/quick_pipe.h"
namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) std::printf("FAIL: %s\n", what), failures++;
}
}  // namespace
using VkPipeline = uintptr_t;
constexpr VkPipeline VK_NULL_HANDLE = 0;
using VkPrimitiveTopology = int;
enum VkDriverId { VK_DRIVER_ID_AMD_PROPRIETARY = 1, VK_DRIVER_ID_NVIDIA_PROPRIETARY = 4, VK_DRIVER_ID_MESA_RADV = 3 };
struct {
    VkDriverId driver_id = VK_DRIVER_ID_NVIDIA_PROPRIETARY;
    struct { bool pipelineCreationCacheControl = true; } vk13;
    void* device = nullptr;
} dev;
struct Program { uint64_t key = 0x1234; bool mesh = false, fallback = false; };
bool program_modules_dropped(const Program&) { return false; }
struct NvnState {};
struct Targets {};
std::vector<std::string> logs;
void logf(const char* f, ...) {
    char line[512];
    va_list a;
    va_start(a, f);
    std::vsnprintf(line, sizeof line, f, a);
    va_end(a);
    logs.push_back(line);
}
uint64_t frame_no = 1;
uint64_t texture_frame_no() { return frame_no; }
thread_local bool ask_start_first = false;
thread_local bool quick_build = false;
thread_local bool gate_busy = false;
struct Call { bool asked, quick, start_first; };
std::vector<Call> calls;
bool cache_has = false, gate_held = false, throws = false;
VkPipeline next_handle = 100;
VkPipeline build_graphics(const Program&, const NvnState&, const Targets&, VkPrimitiveTopology, int part = -1, bool* cold = nullptr) {
    calls.push_back({cold != nullptr, quick_build, ask_start_first});
    check(part == -1, "a whole pipeline is asked for");
    if (throws) throw 996;
    if (gate_held) return gate_busy = true, cold ? (*cold = true, VK_NULL_HANDLE) : VK_NULL_HANDLE;
    if (cold) return cache_has ? next_handle++ : (*cold = true, VK_NULL_HANDLE);
    return next_handle++;
}
std::vector<VkPipeline> destroyed;
void vkDestroyPipeline(void*, VkPipeline pl, void*) { destroyed.push_back(pl); }

#include "cut/quick_pipe_entry.inc"
;
#include "cut/quick_pipe_code.inc"

namespace {

struct FakeEntry {
    std::atomic<bool> ready{false};
    std::atomic<int> pipeline{0};
    std::atomic<uint8_t> quick{quick_pipe::kNone};
};

}  // namespace

TEST_CASE("quick_pipe.h's rules, with fake handles") {
    bool bad = false;
    check(quick_pipe::quick_ms(nullptr, &bad) == 0 && !bad, "unset: no numeric budget for skippable draws");
    check(quick_pipe::quick_ms("250", &bad) == 250 && !bad, "a number sets it anywhere");
    check(quick_pipe::quick_ms("8", &bad) == quick_pipe::kQuickSuggestedMs && !bad, "the suggested value");
    check(quick_pipe::kQuickSuggestedMs > 0 && quick_pipe::kQuickSuggestedMs <= 16, "the suggested budget is under a 60 fps frame");
    check(quick_pipe::quick_ms(" 0 ", &bad) == 0 && !bad, "0 turns it off");
    check(quick_pipe::quick_ms("-5", &bad) == 0 && !bad, "a negative number is off");
    for (const char* v : {"", "8ms", "off", "nan", "inf", "1e999"}) {
        check(quick_pipe::quick_ms(v, &bad) == 0 && bad, "a non-number is off, said");
        check(quick_pipe::wait_ms(v, &bad) == 0 && bad, "a non-number wait is off, said");
    }
    check(quick_pipe::wait_ms(nullptr, &bad) == 0 && !bad, "the brief wait is off unless set");
    check(quick_pipe::wait_ms("100", &bad) == 100 && !bad, "the brief wait's budget");
    check(quick_pipe::slow_ms("8000", &bad) == 8000 && !bad, "the slow-build test");
    check(quick_pipe::slow_ms("999999", &bad) == 60000, "the slow-build test is at most a minute");
    check(quick_pipe::slow_ms("8s", &bad) == 0 && bad, "the slow-build test is strict");

    const auto none = [](bool&) { return 0; };
    int built = 0, asked = 0;
    std::vector<int> gone;
    double clock = 0;
    const auto ask_none = [&](bool&) { return asked++, 0; };
    const auto build_slow = [&](bool&) { return clock += 400, ++built, 50 + built; };   // (each quick build: 400 ms)
    const auto destroy = [&](int pl) { gone.push_back(pl); };
    const auto now = [&] { return clock; };
    const auto poll = [&] { clock += 1; };
    quick_pipe::FrameBudget budget;
    FakeEntry e[6];
    int got = 0;
    for (int i = 0; i < 3; i++)
        got += quick_pipe::take(e[i], false, 1000, budget, 7, ask_none, build_slow, destroy, now, poll) == quick_pipe::Got::kQuick;
    check(got == 2 && built == 2 && budget.used == 800, "a frame's quick builds stop before one that would overrun its budget");
    check(e[2].quick.load() == quick_pipe::kNone, "an entry left out for the budget can be given one in a later frame");
    check(quick_pipe::take(e[4], true, 1000, budget, 7, ask_none, build_slow, destroy, now, poll) == quick_pipe::Got::kQuick,
          "a draw that cannot be left out is not held to the budget");
    check(quick_pipe::take(e[2], false, 1000, budget, 8, ask_none, build_slow, destroy, now, poll) == quick_pipe::Got::kQuick,
          "the next frame has its budget again");
    check(quick_pipe::take(e[5], false, 0, budget, 9, ask_none, build_slow, destroy, now, poll) == quick_pipe::Got::kNothing,
          "a budget of 0 is off");
    {
        quick_pipe::FrameBudget small;
        FakeEntry s[3];
        built = 0;
        check(quick_pipe::take(s[0], false, 8, small, 1, ask_none, build_slow, destroy, now, poll) == quick_pipe::Got::kQuick,
              "a frame's first quick build is made whatever it is expected to take");
        check(quick_pipe::take(s[1], false, 8, small, 1, ask_none, build_slow, destroy, now, poll) == quick_pipe::Got::kNothing &&
                  built == 1,
              "no second build in a frame its first overran");
        check(quick_pipe::take(s[1], false, 8, small, 2, ask_none, build_slow, destroy, now, poll) == quick_pipe::Got::kQuick &&
                  built == 2,
              "the next frame makes one again");
        FakeEntry r[2];
        const auto ask_busy = [&](bool& busy) { clock += 1; busy = true; return 0; };
        check(quick_pipe::take(r[0], false, 8, small, 3, ask_busy, build_slow, destroy, now, poll) == quick_pipe::Got::kNothing &&
                  r[0].quick.load() == quick_pipe::kNone,
              "a busy gate's retry builds nothing and leaves the entry to try again");
        check(quick_pipe::take(r[1], false, 8, small, 3, ask_none, build_slow, destroy, now, poll) == quick_pipe::Got::kQuick &&
                  built == 3,
              "a frame's first build still comes after a busy retry took some of its time");
        FakeEntry q[2];
        const auto build_busy_slow = [&](bool& busy) { clock += 1; busy = true; return 0; };
        check(quick_pipe::take(q[0], false, 8, small, 4, ask_none, build_busy_slow, destroy, now, poll) ==
                      quick_pipe::Got::kNothing &&
                  q[0].quick.load() == quick_pipe::kNone && small.used > 0 && small.build_ms > 8,
              "a build that met the gate busy builds nothing and leaves the entry to try again");
        check(quick_pipe::take(q[1], false, 8, small, 4, ask_none, build_slow, destroy, now, poll) == quick_pipe::Got::kQuick &&
                  built == 4,
              "a frame's first build still comes after a build that met the gate busy took some of its time");
    }
    {
        quick_pipe::FrameBudget tb;
        FakeEntry x[2];
        const auto ask_throws = [&](bool&) -> int { throw 1; };
        const auto build_throws = [&](bool&) -> int { throw 2; };
        bool thrown = false;
        try { quick_pipe::take(x[0], false, 8, tb, 1, ask_throws, build_slow, destroy, now, poll); } catch (int) { thrown = true; }
        check(thrown && x[0].quick.load() == quick_pipe::kTried, "a throw at the cache ask leaves the entry tried, not kMaking");
        thrown = false;
        try { quick_pipe::take(x[1], true, 8, tb, 1, ask_none, build_throws, destroy, now, poll) ; } catch (int) { thrown = true; }
        check(thrown && x[1].quick.load() == quick_pipe::kTried, "a throw at the quick build leaves the entry tried, not kMaking");
        bool flag = false;
        try { const quick_pipe::Raise r(flag); check(flag, "Raise sets its flag"); throw 3; } catch (int) {}
        check(!flag, "Raise clears its flag on a throw");
    }
    FakeEntry c;
    const int before = built;
    check(quick_pipe::take(c, false, 1000, budget, 10, [](bool&) { return 9; }, build_slow, destroy, now, poll) ==
                  quick_pipe::Got::kCached &&
              c.pipeline.load() == 9 && built == before,
          "the caches' full pipeline first, without a quick build");
    asked = 0;
    check(quick_pipe::take(c, false, 1000, budget, 10, ask_none, build_slow, destroy, now, poll) == quick_pipe::Got::kOther &&
              asked == 0 && built == before,
          "an entry is given one once");
    FakeEntry during_ask;
    const auto published = [&](bool&) { during_ask.pipeline.store(1); during_ask.ready.store(true); return 0; };
    check(quick_pipe::take(during_ask, true, 8, budget, 11, published, build_slow, destroy, now, poll) ==
              quick_pipe::Got::kOther && built == before,
          "a full pipeline published during a cache miss avoids a second compile on the draw thread");
    FakeEntry f;
    const auto build_racing = [&](bool&) { f.pipeline.store(1); f.ready.store(true); return 77; };
    check(quick_pipe::take(f, false, 1000, budget, 11, ask_none, build_racing, destroy, now, poll) == quick_pipe::Got::kOther &&
              f.pipeline.load() == 1 && gone == std::vector<int>{77},
          "a quick one that loses to the full build is destroyed, the full one kept");
    FakeEntry r;
    quick_pipe::take(r, false, 1000, budget, 12, ask_none, build_slow, destroy, now, poll);
    r.pipeline.store(1), r.ready.store(true);
    check(r.pipeline.load() == 1, "the full build's pipeline replaces the quick one");
    FakeEntry m;
    m.quick.store(quick_pipe::kMaking);
    double t0 = clock;
    check(quick_pipe::take(m, false, 1000, budget, 13, none, none, destroy, now, poll) == quick_pipe::Got::kNothing && clock == t0,
          "a skippable draw does not wait for another thread's quick one");
    int polls = 0;
    const auto poll_then_made = [&] { if (++polls == 3) m.pipeline.store(5); };
    check(quick_pipe::take(m, true, 1000, budget, 13, none, none, destroy, now, poll_then_made) == quick_pipe::Got::kOther &&
              polls == 3,
          "a draw that must wait takes another thread's quick one once made");
    FakeEntry t;
    t.quick.store(quick_pipe::kTried);
    polls = 0;
    check(quick_pipe::take(t, true, 1000, budget, 13, none, none, destroy, now, [&] { polls++; }) == quick_pipe::Got::kNothing &&
              polls == 0,
          "an attempt that is over without one is not waited for");
    {
        FakeEntry h;
        h.quick.store(quick_pipe::kMaking);
        for (const double step : {1.0, 15.6}) {
            polls = 0;
            const double from = clock;
            check(quick_pipe::take(h, true, 1000, budget, 14, none, none, destroy, now, [&] { polls++, clock += step; }) ==
                          quick_pipe::Got::kNothing &&
                      clock - from >= quick_pipe::kOtherQuickWaitMs && clock - from < quick_pipe::kOtherQuickWaitMs + step + 1 &&
                      polls == (int)((quick_pipe::kOtherQuickWaitMs + step - 1) / step),
                  "a draw that must wait polls another thread's attempt for kOtherQuickWaitMs, by the clock");
        }
    }

    {
        FakeEntry g;
        int asks = 0, builds = 0;
        const auto ask_busy = [&](bool& busy) { return asks++, busy = true, 0; };
        const auto build_busy = [&](bool& busy) { return builds++, busy = true, 0; };
        const auto build_ok = [&](bool&) { return builds++, 42; };
        quick_pipe::FrameBudget gb;
        check(quick_pipe::take(g, false, 8, gb, 1, ask_busy, build_ok, destroy, now, poll) == quick_pipe::Got::kNothing &&
                  asks == 1 && builds == 0 && g.quick.load() == quick_pipe::kNone,
              "a busy gate at the cache ask: no quick build, the entry tried again later");
        check(quick_pipe::take(g, true, 8, gb, 1, ask_none, build_busy, destroy, now, poll) == quick_pipe::Got::kNothing &&
                  builds == 1 && g.quick.load() == quick_pipe::kNone,
              "a busy gate at the quick build: the entry tried again later, a must draw goes on to wait for the full build");
        check(quick_pipe::take(g, false, 8, gb, 1, ask_none, build_ok, destroy, now, poll) == quick_pipe::Got::kQuick &&
                  g.pipeline.load() == 42 && g.quick.load() == quick_pipe::kTried,
              "once the gate is free, the entry gets its quick pipeline");
        FakeEntry n;   // (one that will not be made, the gate free: tried, not asked again)
        const auto build_never = [&](bool&) { return builds++, 0; };
        check(quick_pipe::take(n, false, 8, gb, 2, ask_none, build_never, destroy, now, poll) == quick_pipe::Got::kNothing &&
                  n.quick.load() == quick_pipe::kTried,
              "a quick pipeline that will not be made is tried once");
    }

    std::atomic<bool> ready{false};
    quick_pipe::FrameBudget wb;
    int hurried = 0;
    double asked_ms = -1;
    const auto wait_none = [&](double ms) { asked_ms = ms, clock += ms; return false; };
    check(!quick_pipe::brief(ready, 0, wb, 1, [&] { hurried++; }, wait_none, now) && hurried == 0, "the brief wait is off at 0");
    check(!quick_pipe::brief(ready, 100, wb, 1, [&] { hurried++; }, wait_none, now) && hurried == 1 && asked_ms == 100,
          "the brief wait hurries the build and waits for the frame's budget");
    asked_ms = -1;
    check(!quick_pipe::brief(ready, 100, wb, 1, [&] { hurried++; }, wait_none, now) && hurried == 1 && asked_ms == -1,
          "a frame's brief waits stop once its budget is spent");
    check(quick_pipe::brief(ready, 100, wb, 2, [&] { hurried++; }, [&](double) { clock += 3; return true; }, now) && hurried == 2,
          "the next frame waits again, and a build done in time is drawn");
    check(wb.used == 3, "only the time waited comes off the budget");
    CHECK(failures == 0);
}

namespace {
int cut_code(const char* driver, double want_ms) {
    dev.driver_id = !std::strcmp(driver, "amd") ? VK_DRIVER_ID_AMD_PROPRIETARY : VK_DRIVER_ID_NVIDIA_PROPRIETARY;
    PipeEntry e;
    Program p;
    NvnState s;
    Targets at;
    if (const char* mode = std::getenv("RX_VK_QUICK_MS"); !mode || std::strcmp(mode, "required") == 0) {
        check(!quick_pipeline(e, p, s, at, 0, false) && calls.empty(),
              "required mode: a skippable draw leaves all compilation to its worker");
        check(quick_pipeline(e, p, s, at, 0, true) && e.pipeline.load() && !e.ready.load(),
              "required mode: a later mandatory draw gets a usable temporary pipeline");
        check(calls.size() == 2 && calls[0].asked && calls[1].quick, "required mode: cache first, then unoptimized build");
        dev.driver_id = VK_DRIVER_ID_MESA_RADV;
        p.mesh = true;
        PipeEntry mesh;
        calls.clear();
        check(!quick_pipeline(mesh, p, s, at, 0, true) && calls.size() == 1 && calls[0].asked,
              "RADV mesh draws can probe the cache but keep their optimized shaders on a miss");
        return failures;
    }
    check(quick_budget_ms() == want_ms, "RX_VK_QUICK_MS comes to what it should on this driver");
    if (want_ms <= 0) {
        check(!quick_pipeline(e, p, s, at, 0, true) && calls.empty(), "off: nothing asked, nothing built");
        return failures;
    }
    cache_has = true;
    check(quick_pipeline(e, p, s, at, 0, false) && e.pipeline.load() == 100 && !e.ready.load(), "from the caches, not ready");
    check(calls.size() == 1 && calls[0].asked && !calls[0].quick && calls[0].start_first, "asked of the caches without compiling");
    check(!ask_start_first && !quick_build, "the thread's flags are left as they were");
    PipeEntry q;
    cache_has = false, calls.clear();
    check(quick_pipeline(q, p, s, at, 0, false) && q.pipeline.load() != 0 && !q.ready.load(), "a quick one, not ready");
    check(calls.size() == 2 && calls[0].asked && !calls[0].quick && !calls[1].asked && calls[1].quick && !calls[1].start_first,
          "the caches first, then a quick build (no optimizer, no cache: build_graphics's quick_build)");
    check(!quick_build, "quick_build is cleared after the quick build");
    bool logged = false;
    for (const std::string& l : logs) logged |= l.find("quick pipeline (no optimizer)") != std::string::npos;
    check(logged, "a quick build is logged");
    PipeEntry n;
    dev.vk13.pipelineCreationCacheControl = false, calls.clear();
    check(quick_pipeline(n, p, s, at, 0, false) && calls.size() == 1 && calls[0].quick,
          "without pipelineCreationCacheControl the caches are not asked (the flag needs it)");
    dev.vk13.pipelineCreationCacheControl = true;
    PipeEntry b;
    gate_held = true, calls.clear();
    check(!quick_pipeline(b, p, s, at, 0, true) && b.quick.load() == quick_pipe::kNone && calls.size() == 1 && calls[0].asked,
          "a busy gate at the cache ask: nothing, no quick build, the entry tried again later");
    dev.vk13.pipelineCreationCacheControl = false, calls.clear();
    check(!quick_pipeline(b, p, s, at, 0, true) && b.quick.load() == quick_pipe::kNone && calls.size() == 1 && calls[0].quick,
          "a busy gate at the quick build: nothing, the entry tried again later");
    dev.vk13.pipelineCreationCacheControl = true;
    gate_held = false, calls.clear();
    check(quick_pipeline(b, p, s, at, 0, true) && b.pipeline.load() != 0 && b.quick.load() == quick_pipe::kTried,
          "the gate free again: the entry gets one");
    PipeEntry t;
    throws = true, calls.clear();
    bool thrown = false;
    try { quick_pipeline(t, p, s, at, 0, true); } catch (int) { thrown = true; }
    check(thrown && !ask_start_first && !quick_build && t.quick.load() == quick_pipe::kTried,
          "a throw at the cache ask: ask_start_first cleared, the entry not left kMaking");
    PipeEntry u;
    dev.vk13.pipelineCreationCacheControl = false, thrown = false;
    try { quick_pipeline(u, p, s, at, 0, true); } catch (int) { thrown = true; }
    check(thrown && !quick_build && u.quick.load() == quick_pipe::kTried,
          "a throw at the quick build: quick_build cleared, the entry not left kMaking");
    dev.vk13.pipelineCreationCacheControl = true, throws = false;
    check(pipe_wait_budget_ms() == quick_pipe::wait_ms(std::getenv("RX_VK_PIPE_WAIT_MS"), nullptr), "RX_VK_PIPE_WAIT_MS as read");
    return failures;
}

}  // namespace


static int run_case(const char* c) {   // "<driver> <RX_VK_QUICK_MS's value>"
    double want = 0;
    char driver[16];
    return std::sscanf(c, "%15s %lf", driver, &want) == 2 ? cut_code(driver, want) : 2;
}

TEST_CASE("vk_draw.cpp's quick_pipeline on each driver and RX_VK_QUICK_MS") {
    const struct { const char *driver, *value, *want; } runs[] = {{"amd", nullptr, "0"}, {"nvidia", nullptr, "0"}, {"amd", "0", "0"},
        {"nvidia", "250", "250"}, {"nvidia", "required", "0"}, {"amd", "8", "8"}, {"amd", "8ms", "0"}, {"nvidia", "fast", "0"}};
    ScopedEnv wait("RX_VK_PIPE_WAIT_MS", nullptr);
    for (const auto& r : runs) {
        INFO(r.driver, " ", r.value ? r.value : "(unset)");
        ScopedEnv quick("RX_VK_QUICK_MS", r.value);
        const SelfRun got = run_self(std::string(r.driver) + " " + r.want);
        CHECK_MESSAGE(got.status == 0, got.out);
    }
}

static std::string between(const std::string& t, const std::string& a, const std::string& b, size_t from = 0) {
    const size_t at = src_at(t, a, from);
    return t.substr(at, src_at(t, b, at) - at);
}

TEST_CASE("build_graphics and draw() take the quick path as they should") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string build = between(draw, "VkPrimitiveTopology topo, int part, bool* cold) {", "\n}\n");
    const std::string quick = between(build, "    if (quick_build) {", "\n    }\n");
    CHECK(src_has(quick, "if (part >= 0 || (ci.flags & VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT)) return VK_NULL_HANDLE;"));
    CHECK(src_has(quick, "ci.flags |= VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT;"));
    const size_t at = src_at(build, "    if (quick_build) {");   // (decided after the full build's optimizer rules, before the driver)
    for (const char* rule : {"env_on(\"RX_VK_NOOPT\")", "if (amd && !mesh_opt)", "VK_DRIVER_ID_AMD_PROPRIETARY"}) CHECK(src_at(build, rule) < at);
    CHECK(at < src_at(build, "fault_quarantine().begin("));
    CHECK(at < src_at(build, "graphics_with("));
    for (const char* n : {"fault_quarantine().begin(p.key, !cold && !quick_build)", "if (gate == driver_faults::Quarantine::kBusy) return gate_busy = true,",
                          "const VkPipelineCache cache = quick_build ? VK_NULL_HANDLE", "pcache_built_since_save += !driver_cache_only && !quick_build;"})
        CHECK_MESSAGE(src_has(build, n), n);
    const size_t slow = src_at(build, "if (slow_full_build && test_slow_ms() > 0) std::this_thread::sleep_for(");
    CHECK((src_at(build, "fault_quarantine().begin(") < slow && slow < src_at(build, "graphics_with(")));
    CHECK(src_at(build, "if (!quick_build) {   // (longshot: quick builds are counted apart") < src_at(build, "st_pipelines++;"));
    const std::string job = between(draw, "    auto build = [job] {\n        // (over a linked one", "    auto failed = [job]() noexcept {");
    CHECK(src_has(job, "if (full) {\n            job->e->pipeline = full;"));
    CHECK(src_at(job, "const quick_pipe::Raise slow(slow_full_build);") < src_at(job, "build_graphics("));
    CHECK_FALSE(src_has(job, "slow_full_build = "));
    const std::string slow_fn = between(draw, "int test_slow_ms() {", "\n}\n");
    CHECK((src_has(slow_fn, "getenv(\"RX_VK_TEST_SLOW_MS\")") && src_has(slow_fn, "quick_pipe::slow_ms(")));
    std::string body = draw.substr(src_at(draw, "void draw(VkCommandBuffer"));
    body = body.substr(0, src_at(body, "    dlss_trace_draw(s, p, d, at);"));
    const std::string translating = between(body, "    if (!cp->ready.load(std::memory_order_acquire)) {", "\n    }\n");
    for (const char* n : {"quick_pipeline(", "pipe_wait_budget_ms(", "jobs_hurry("}) CHECK_FALSE(src_has(translating, n));   // (Hookshot #1573)
    const std::string pipe = between(body, "    if (!pe->ready.load(std::memory_order_acquire)) {", "\n    if (use.on) use.pipeline_made(");
    for (const char* n : {"quick_pipeline(*pe, plain, s, at, topo, !may_skip)", "pipe_wait_budget_ms()", "jobs_hurry(pe->ready)", "wait_for(pe->ready)"})
        CHECK_MESSAGE(src_has(pipe, n), n);
    CHECK(src_has(pipe, "if (always_wait) {\n            wait_for(pe->ready);\n        } else if ("));
    CHECK(src_at(pipe, "if (always_wait) {") < src_at(pipe, "quick_pipeline("));
    for (const std::string sw : {"RX_VK_QUICK_MS", "RX_VK_PIPE_WAIT_MS", "RX_VK_TEST_SLOW_MS"}) {   // read strictly (quick_pipe.h)
        CHECK(src_has(draw, "getenv(\"" + sw + "\")"));
        CHECK_FALSE(src_has(draw, "atoi(getenv(\"" + sw));
        CHECK_FALSE(src_has(draw, "atof(getenv(\"" + sw));
    }
}

LS_SELF_MAIN(run_case)

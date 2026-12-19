// RX_VK_READBACK_EARLY's end after a writer keeps RX_VK_SPLIT_BEFORE_DRAW's rule: where a part ends only before a plain
// draw (Intel by default) the writer's part ends at the next plain draw, so no part begins with a mesh draw or a dispatch;
// elsewhere right after the writer (the Steam Deck). The replay loop's steps cut from vk_replay.cpp run on op streams.
#include "gpu/vk/perf_lines.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include "part_adaptive_fast.h"
namespace part_adaptive_fast = mkwvk::part_adaptive_fast;
struct {
    std::atomic<uint64_t> parts{0}, lazy_skips{0}, mismatches{0};
    std::atomic<bool> active{false};
} part_adaptive_check;   // (vk_replay.cpp: RX_VK_PART_ADAPTIVE=check)
typedef int VkCommandBuffer;   // (the part's index)
enum : uint32_t { NOP_DRAW = 1, NOP_DRAW_IDX, NOP_DRAW_INDIRECT, NOP_DRAW_MESH, NOP_DISPATCH, NOP_DISPATCH_INDIRECT };
static bool env_value_off(const char* e) {
    return !*e || !strcmp(e, "0") || !strcmp(e, "off") || !strcmp(e, "false") || !strcmp(e, "no");
}
[[maybe_unused]] static bool env_on(const char* n) { const char* e = getenv(n); return e && !env_value_off(e); }
[[maybe_unused]] static int64_t env_int(const char* n, int64_t d) { const char* e = getenv(n); return e ? atoll(e) : d; }
// (the game's settings as the start had them: every hidden one Auto, 0, as with no game. part_min_draws, part_max_draws,
// part_first_draws and readback_early_gap: RX_VK_PART_MIN, _MAX, _FIRST and RX_VK_READBACK_EARLY_GAP before)
struct FixtureSettings { int32_t part_min_draws = 0, part_max_draws = 0, part_first_draws = 0, readback_early_gap = 0; };
static const FixtureSettings& settings_start() { static const FixtureSettings s; return s; }
// (dev.policy's two fields that part_ends_before_draw and split_part read. gpu/vk/device_policy.h makes them, of the GPU
// and the switches, and gpu/vk/tests/device/device_policy.cpp checks that; this fixture's command buffers are not Vulkan's, so it
// cannot take that header and says them itself: the part ends before a plain draw on Intel (VENDOR) or as
// RX_VK_SPLIT_BEFORE_DRAW says, and the uniform updates are written at each part's end but on Intel, whose pools have no
// mirrors here)
static bool policy_flag(const char* name, bool by_gpu) { const char* e = getenv(name); return e && *e ? !env_value_off(e) : by_gpu; }
static const uint32_t the_vendor = (uint32_t)strtoul(getenv("VENDOR") ? getenv("VENDOR") : "0", nullptr, 0);
static struct {
    struct { uint32_t vendorID; } props;
    struct { bool split_before_draw, split_ub_flush; } policy;
    int device = 0;
} dev = {{the_vendor}, {policy_flag("RX_VK_SPLIT_BEFORE_DRAW", the_vendor == 0x8086), policy_flag("RX_VK_SPLIT_UBFLUSH", the_vendor != 0x8086)}};
[[maybe_unused]] static bool pools_mirrored() { return false; }
static bool dump_on() { return false; }
// (maybe_split ends a part where the game has ended its render pass, from RX_VK_PART_MIN draws, and at RX_VK_PART_MAX
// wherever it is: here a pass is always open, so a part ends at the ceiling, by its count, as it did every RX_VK_CHUNK)
static bool pass_open = true;
static bool draw_pass_open() { return pass_open; }
static struct { int64_t at_pass_end = 0, ceiling = 0; } part_st;
static void logf(const char*, ...) {}
// (RX_VK_PART_ADAPTIVE, the run's: 0 off, 1 on, 2 on and checked)
static int part_adaptive_mode() { static const int m = part_adaptive_fast::parse_part_adaptive_mode(getenv("RX_VK_PART_ADAPTIVE")); return m; }
struct Recording { VkCommandBuffer cmd = 0; uint64_t part = 0; int adaptive_mode = 1; };
static std::vector<std::vector<uint32_t>> parts;   // (the ops each part recorded)
static Recording recs[64];
static Recording& begin_recording(uint64_t) {
    const int i = (int)parts.size();
    parts.emplace_back();
    recs[i].cmd = i, recs[i].part = (uint64_t)i + 1, recs[i].adaptive_mode = part_adaptive_mode();
    return recs[i];
}
static void end_pass(VkCommandBuffer&) {}
static bool fallback_batch_pending() { return false; }   // (RX_VK_FALLBACK_OVERLAP: no batch here)
static void fallback_batch_flush(VkCommandBuffer&) {}
static void flush_ub_updates(VkCommandBuffer&) {}
static void memory_end_submission(VkCommandBuffer&, uint64_t) {}
static void memory_begin_submission() {}
static void mesh_conv_part_end() {}   // (RX_VK_MESH_CONV=3: the batch handed over the part's end)
static void mesh_conv_part_begin(VkCommandBuffer) {}
static void ub_tell_mesh_batch() {}   // (the part's uniform updates, told to the plants' batch before they are written)
static void full_barrier(VkCommandBuffer&, const char*) {}
static void occ_copy_part(VkCommandBuffer&) {}
static void submit_recording(Recording&, bool) {}
size_t ub_first_of_recording = 0;   // (not static: written only, as split_part does)
static std::vector<int> ub_updates;
static bool early_on = true;
static bool readback_early_on() { return early_on; }
static bool split_asked = false;   // (vk_memory.cpp: a write of a waited-for range asks for its part to end)
static bool memory_split_wanted() { const bool w = split_asked; split_asked = false; return w; }

Recording* rec_cur = nullptr;
uint64_t rec_cur_value = 0;
int rec_parts = 0;
int64_t part_work = 0;
constexpr int kMaxParts = 32;
bool part_end_wanted = false;
bool early_split_pending = false;
void split_part(VkCommandBuffer& cmd);
void early_split(VkCommandBuffer& cmd);
constexpr bool plan_on = false;   // (RX_VK_PART_PLAN's hook in replay()'s loop: off here)
[[maybe_unused]] static int plan;
template <class... A> static void plan_at(A&&...) {}
#include "cut/replay_split_counters.inc"
namespace rec {
static bool threaded = false;
static bool parts_wanted() { return threaded; }
}
static uint64_t rec_seq = 10;
static std::atomic<uint64_t> rec_seq_sent{0};
static int rec_timeline = 1;
static constexpr int VK_SUCCESS = 0;
static int samples = 0;
static bool planning = false;
static int part_plan_mode() { return planning; }
static std::atomic<uint64_t> failed_submit_epoch{0};
namespace vkx {
static int vkGetSemaphoreCounterValue(int, int, uint64_t* done) {
    ++samples;
    *done = 5;
    return VK_SUCCESS;
}
}
static int drains = 0;
#define vkGetSemaphoreCounterValue(...) (++drains, ::vkx::vkGetSemaphoreCounterValue(__VA_ARGS__))
#include "cut/replay_split_parts.inc"
#undef vkGetSemaphoreCounterValue

static const char* name(uint32_t op) {
    return op == NOP_DRAW ? "draw" : op == NOP_DRAW_MESH ? "mesh" : op == NOP_DISPATCH ? "dispatch" : "?";
}
// (a stream: 'd' a plain draw, 'm' a mesh draw, 'c' a dispatch, 'W' a dispatch writing a range a read has waited for).
// Returns the part the writer was recorded in
static int replay_stream(const std::string& stream) {
    parts.clear(), part_work = 0, rec_parts = 0, part_end_wanted = false, early_split_pending = false, split_asked = false;
    st_early_splits = 0, early_end_asked = false;
    Recording& first = begin_recording(1);
    rec_cur = &first, rec_cur_value = 1;
    VkCommandBuffer cmd = first.cmd;
    int writer_part = -1;
    struct { bool render_enabled = true, raster_discard = false; } s;
    const bool early = early_on;
    for (char c : stream) {
        struct { uint32_t op; } h = {c == 'd' ? (uint32_t)NOP_DRAW : c == 'm' ? (uint32_t)NOP_DRAW_MESH : (uint32_t)NOP_DISPATCH};
        bool split_after = false;
        [[maybe_unused]] const char *p = nullptr, *end = nullptr;
#include "cut/replay_split_loop_before.inc"
        parts[cmd].push_back(h.op);   // (the op, recorded in the part being recorded)
        if (c == 'W') writer_part = cmd, split_asked = true;
        maybe_split(cmd);   // (replay(): after every draw or dispatch)
#include "cut/replay_split_loop_after.inc"
        (void)split_after;
    }
    return writer_part;
}
static int fails = 0;
static void expect(bool ok, const std::string& what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    fails += !ok;
}
constexpr size_t kEvery = 512;   // (maybe_split's ceiling, RX_VK_PART_MAX unset: the check stops when the source says another)
static bool begins_plain(size_t i) { return parts[i].empty() || parts[i][0] == NOP_DRAW; }
static int run_case(const char* m) {
    const std::string mode = m;
    const std::string gap(20, 'd');   // (past RX_VK_READBACK_EARLY_GAP's 16 draws)
    if (mode == "feedback" || mode == "direct" || mode == "ramp" || mode == "plan" || mode == "failed" || mode == "cap") {
        // Five submitted directly are still outstanding. With hand-off by part
        // only five have reached the recorder's submit, and all five are done.
        pass_open = false;
        planning = mode == "plan";
        failed_submit_epoch = mode == "failed" ? 1 : 0;
        rec::threaded = mode != "direct";
        rec_seq_sent = rec::threaded ? 5 : 0;
        if (mode == "cap") {
            replay_stream(std::string(32 + 120 * kMaxParts, 'd'));
            expect(parts.size() == kMaxParts && samples == kMaxParts - 3, "no sample on the last allowed part");
            return fails;
        }
        replay_stream(std::string(32 + 120 + 240 + 1, 'd'));
        expect(drains == 0, "a progress read leaves deferred commands queued");
        const size_t third = mode == "feedback" ? 120 : 240;
        expect(parts.size() >= 4 && parts[0].size() == 32 && parts[1].size() == 120 && parts[2].size() == third,
               "the third cut follows submitted work on the active path");
        expect(samples == (mode == "direct" ? 1 : mode == "feedback" ? 2 : 0), "one timeline read per eligible part");
    } else if (mode == "before-draw") {   // (Intel, or RX_VK_SPLIT_BEFORE_DRAW=1)
        int w = replay_stream(gap + "W" + "ccmmd" + "ddd");
        expect(parts.size() == 2, "the writer's part ended once");
        expect(w == 0 && parts[0].size() == 25, "it ran on over the dispatches and mesh draws after the writer, to the plain draw");
        expect(parts.size() == 2 && begins_plain(1), "and the next part begins with that plain draw, not a mesh draw or a dispatch");
        expect(st_early_splits == 1, "counted once, as a part ended after a readback's writer");
        replay_stream(gap + "W" + "cccmm");
        expect(parts.size() == 1, "no plain draw after the writer: no part ends, the submission's end comes first");
        expect(st_early_splits == 0, "and nothing is counted");
        replay_stream(std::string(kEvery + 10, 'd') + "mmccd");
        expect(parts.size() == 2 && parts[0].size() == kEvery,"maybe_split's end by its count, before a plain draw, is as before");
        expect(st_early_splits == 0, "and is not counted as an early end");
        replay_stream(std::string(kEvery - 2, 'd') + "W" + "mmmmmd" + "dd");   // (the count's end and the writer's at one draw)
        expect(parts.size() == 2 && parts[0].size() == kEvery + 4,"the count's end and the writer's are one end, at the plain draw");
        for (size_t i = 0; i < parts.size(); i++) expect(begins_plain(i), "part " + std::to_string(i) + " begins with a plain draw");
    } else if (mode == "at-once") {   // (elsewhere: right after the writer, as measured on the Steam Deck)
        int w = replay_stream(gap + "W" + "ccmmd" + "ddd");
        expect(parts.size() == 2 && w == 0 && parts[0].size() == 21, "the writer's part ends right after the writer");
        expect(parts.size() == 2 && parts[1][0] == NOP_DISPATCH, "the next part begins with the op after it, whatever it is");
        expect(st_early_splits == 1, "counted once");
        replay_stream("dddd" + std::string("W") + gap);
        expect(parts.size() == 2 && parts[0].size() == 16, "a writer before the gap's 16 draws ends its part at the 16th");
    } else if (mode == "off") {   // (RX_VK_READBACK_EARLY off: the parts maybe_split makes, nothing else)
        early_on = false;
        replay_stream(gap + "W" + "ccmmd" + "ddd");
        expect(parts.size() == 1 && st_early_splits == 0, "no part ends after the writer");
        replay_stream(std::string(2 * kEvery + 10, 'd'));
        expect(parts.size() == 3 && parts[0].size() == kEvery && parts[1].size() == kEvery, "maybe_split's ends, every 512 draws with a pass open");
    } else {
        expect(false, "a mode: before-draw, at-once or off");
    }
    for (size_t i = 0; i < parts.size() && fails; i++) {
        printf("  part %zu:", i);
        for (uint32_t op : parts[i]) printf(" %s", name(op));
        printf("\n");
    }
    expect(part_adaptive_check.mismatches == 0, "the adaptive thresholds in their bounds");
    return fails ? 1 : 0;
}

#ifndef environ   // (mingw's stdlib.h has it as a macro of its own)
extern char** environ;
#endif

TEST_CASE("a writer's part ends at the next plain draw where parts end only there, at once elsewhere") {
    // (none of the run's own RX_VK_ switches: each run says its own)
    std::vector<std::string> mine;
    for (char** e = environ; *e; e++)
        if (!std::strncmp(*e, "RX_VK_", 6)) mine.push_back(std::string(*e).substr(0, std::strchr(*e, '=') - *e));
    std::vector<ScopedEnv> cleared;
    cleared.reserve(mine.size());
    for (const std::string& n : mine) cleared.emplace_back(n.c_str(), nullptr);
    struct Run { const char* mode; const char* vendor; const char* before_draw; };
    const Run runs[] = {{"before-draw", "0x8086", nullptr},   // (Intel: the rule by default)
                        {"before-draw", "0x1002", "1"},       // (asked for elsewhere)
                        {"at-once", "0x1002", nullptr},       // (the Steam Deck's AMD APU)
                        {"at-once", "0x8086", "0"},           // (Intel with the rule off)
                        {"off", "0x8086", nullptr}, {"off", "0x1002", nullptr}};
    // (a pass is always open here, so a part ends at the ceiling whichever threshold asked: the same with the adaptive
    // ones off, on and checked)
    for (const char* adaptive : {"0", "1", "2", "feedback"})
        for (const Run& r : runs) {
            CAPTURE(r.mode);
            CAPTURE(r.vendor);
            CAPTURE(adaptive);
            ScopedEnv v("VENDOR", r.vendor), a("RX_VK_PART_ADAPTIVE", adaptive), b("RX_VK_SPLIT_BEFORE_DRAW", r.before_draw);
            const SelfRun out = run_self(r.mode);
            CAPTURE(out.out);
            CHECK(out.status == 0);
        }
}

TEST_CASE("feedback counts direct submits and ignores recordings still waiting for hand-off") {
    ScopedEnv before("RX_VK_SPLIT_BEFORE_DRAW", "0");
    for (const char* mode : {"feedback", "direct", "ramp", "plan", "failed", "cap"}) {
        CAPTURE(mode);
        ScopedEnv setting("RX_VK_PART_ADAPTIVE", !strcmp(mode, "ramp") ? "1" : nullptr);
        const SelfRun out = run_self(mode);
        CAPTURE(out.out);
        CHECK(out.status == 0);
    }
}

TEST_CASE("maybe_split's ceiling with part_max_draws Auto is the fixture's 512") {
    const std::string limits = src_block(read_repo_file("gpu/vk/vk_replay.cpp"), "const PartLimits& part_limits() {");
    CHECK(src_has(limits, "settings_start().part_max_draws > 0 ? settings_start().part_max_draws : 512"));
}

LS_SELF_MAIN(run_case)

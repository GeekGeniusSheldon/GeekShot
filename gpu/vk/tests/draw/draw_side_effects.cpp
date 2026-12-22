// A draw's readiness decision (vk_draw.cpp draw(), its block from always_wait on, cut whole) over a fake worker: no metadata
// read before publication, a translated writer waited for, a hot draw scanning no stages, an unknown translation waited out
// by default and, with RX_VK_TRANSLATE_WAIT_MS, within a frame's bound and then left out on persistent targets (0: no
// wait; a non-number ignored); RX_VK_PIPE_SKIP=0 waits for every pipeline, 2 restores the old skip; and the quick path
// (RX_VK_PIPE_WAIT_MS's brief wait). The switches are read once into statics: each combination a process of its own.
#include "std_all.h"
#include "gpu/vk/translate_wait.h"
#include "gpu/vk/quick_pipe.h"
#include "self_run.h"
#define PROF_EXACT() ((void)0)
#define PROF_HOT(x) ((void)0)
int skips;   // (every SKIP_HERE: counted in vk_draw.cpp too)
#define SKIP_HERE() do { ++skips; return; } while (0)
constexpr int lean_mode = 0;
inline void draw_lean_note_check(const char*, bool, bool = false, uint64_t = 0, uint64_t = 0) {}
using VkPipeline = int;
struct Desc { bool is_written = false; };
struct Info {
    bool stores_global_memory = false;
    std::vector<Desc> storage_buffers_descriptors, image_buffer_descriptors, image_descriptors;
};
struct Stage { Info info; };
int scans, early_reads, translation_waits, bounded_waits, pipeline_waits, draws, output, st_waits, st_pending_skips;
bool fast_translation, actor_turf;   // (whether the bounded wait sees translation finish; whether this draw is Longshot turf)
double st_wait_ms;
void logf(const char*, ...) {}
// Instrument only fixture iteration: reject inspecting ordinary stages before acquire-ready publication.
struct Stages {
    std::atomic<bool>* ready;
    std::vector<Stage> values;
    auto begin() const {
        if (!ready->load(std::memory_order_acquire)) ++early_reads;
        ++scans;
        return values.begin();
    }
    auto end() const { return values.end(); }
};
struct Program {
    std::atomic<bool> ready{false};
    bool failed = false, fallback = false, fallback_task = false, compute = false;
    int coat_set = 0;   // (a lit variant's: none here)
    int layout = 1, fallback_topology = 0;
    Stages stages{&ready, {}};
};
struct PipeEntry {
    std::atomic<bool> ready{false};
    std::atomic<VkPipeline> pipeline{0};
    std::atomic<unsigned char> how{0}, quick{0};
};
// (the census's first-use report, gpu/vk/vk_programs.h: off here)
struct { bool on = false; void skipped() {} void pipeline(bool, bool) {} void pipeline_made(unsigned char) {} } use;
struct { long long pipes_new = 0; } use_counters;
struct Targets {
    bool persistent = true;
    int n = 0, color_format[1] = {}, width = 0, height = 0;   // (what coat::takes is asked with: never here)
};
struct NvnState {};
struct DrawArgs { bool indirect = true; uint64_t count_addr = 0; int max = 1; int groups[3]{1, 1, 1}; int first_task = 0; void* occ_pool = nullptr; };
#define VK_NULL_HANDLE nullptr
enum OccNotBegun { kOccTaskBatches };   // (vk_draw.cpp's occlusion query guard: the task batches leave it unbegun)
struct OccGuard { OccGuard(int, const DrawArgs&) {} void drop(OccNotBegun) {} };
int fallback_task_groups(const Program&) { std::abort(); }
struct { std::atomic<long long> batched{0}, batches{0}; } mesh_tally;   // (MeshCountDraws: log-only)
thread_local bool mesh_in_batch = false;
void draw(int, NvnState&, const DrawArgs&) { std::abort(); }
// (the ray tracing scene's capture pass of a native mesh draw, vk_draw.cpp rt_capture_*: never taken here)
bool rt_capture_only = false;
bool rt_capture_unready(const Program&) { return false; }
void rt_capture_drop() { std::abort(); }
void rt_capture_draw(int, NvnState&, const Program&, const DrawArgs&, const Targets&) { std::abort(); }
// (the Ray tracing rows' lit variants, vk_rt_lit.cpp: no row on here)
namespace rt {
enum : int { kGI = 4, kRefl = 8 };
inline bool on() { return false; }
inline int mode() { return 0; }
inline Program* lit_choice(const Program&, bool, bool, int) { std::abort(); }
inline void lit_drawn(const Program&, Program&) { std::abort(); }
}
// (a mod's coat, vk_coat.h: none here)
namespace coat {
inline bool wanted() { return false; }
inline bool drawable() { std::abort(); }
inline bool takes(const NvnState&, int, int, int, int) { std::abort(); }
}
bool fallback_pipelines_made_late(Program&) { std::abort(); }
Program* current;
PipeEntry pipe_entry;
int effect;
Stage shader_stage(int kind) {
    Stage s;
    if (kind == 1) s.info.stores_global_memory = true;
    if (kind == 2) s.info.storage_buffers_descriptors.push_back({true});
    if (kind == 3) s.info.image_buffer_descriptors.push_back({true});
    if (kind == 4) s.info.image_descriptors.push_back({true});
    // Nonempty read-only descriptors must still qualify for the color-only control.
    if (kind == 0) s.info.storage_buffers_descriptors.push_back({false});
    return s;
}
void publish() {
    // Put the write in a later stage, not stages[0].
    current->stages.values = {Stage{}, shader_stage(effect)};
    current->ready.store(true, std::memory_order_release);
}
// (SegBind, after the seam: the draw's segmented variant, as seg_sig_of and program_segmented give it; mode 0: no descriptor in
// pieces, 1: a variant, 2: one that does not translate)
struct SegSig { uint64_t hash = 0; std::vector<int> entries; };
int seg_mode, seg_waits, seg_lost_logs;
Program seg_program;
PipeEntry seg_pipe;
bool seg_variants_on() { return true; }
SegSig seg_sig_of(const NvnState&, const Program&, bool* refused) {
    *refused = false;
    SegSig sig;
    if (seg_mode) sig.hash = 7, sig.entries = {1};
    return sig;
}
const Program* program_segmented(const NvnState&, const Program&, const SegSig&, const unsigned char*) {
    return seg_mode == 1 ? &seg_program : nullptr;
}
void seg_variant_lost(const Program&, const SegSig&) { ++seg_lost_logs; }
bool jobs_wait(const std::atomic<bool>& ready) {
    if (&ready == &current->ready) { ++translation_waits; publish(); }
    else if (&ready == &seg_pipe.ready) { ++seg_waits; seg_pipe.pipeline.store(3); seg_pipe.ready.store(true, std::memory_order_release); }
    else { ++pipeline_waits; pipe_entry.pipeline.store(1); pipe_entry.ready.store(true, std::memory_order_release); }
    return true;
}
int jobs_pending() { return 0; }
// (the quick path: what the fake quick_pipeline gives, the brief wait's budget, whether the build finishes within it)
bool quick_gives, fast_pipeline, last_must;
double brief_ms;
int quick_calls, hurries, brief_waits;
bool quick_pipeline(PipeEntry& e, const Program&, const NvnState&, const Targets&, int, bool must) {
    ++quick_calls, last_must = must;
    if (quick_gives) e.pipeline.store(7);
    return quick_gives;
}
double pipe_wait_budget_ms() { return brief_ms; }
bool jobs_hurry(const std::atomic<bool>&) { return ++hurries, true; }
bool jobs_wait_for(const std::atomic<bool>& ready, double) {
    if (&ready == &pipe_entry.ready) {
        ++brief_waits;
        if (fast_pipeline) pipe_entry.pipeline.store(1), pipe_entry.ready.store(true, std::memory_order_release);
        return ready.load(std::memory_order_acquire);
    }
    ++bounded_waits;
    if (&ready == &current->ready && fast_translation) publish();
    return ready.load(std::memory_order_acquire);
}
uint64_t texture_frame_no() { return 1; }
bool targets_persistent(const Targets& at) { return at.persistent; }
bool exposure_log_on() { return false; }
void exposure_note(NvnState&, const Program&) {}
void ensure_layout(Program&) {}
// These cases use non-fallback programs, whose topology stays unchanged.
int pipeline_topology(const Program&, int drawn) { return drawn; }
// (ProvokingFirst, vk_draw.cpp provoking_list, provoking_room: on a device without provokingVertexLast a direct triangle draw depending
// on the provoking vertex is decided here, its list's room taken after the admission, and drawn as a triangle list. The fixture's device
// has it: no list, no room, the topology unchanged. Reads nothing)
using VkPrimitiveTopology = int;
constexpr int VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST = 3;
struct ProvokingList { bool made = false; };
ProvokingList provoking_list(int, const Program&, const DrawArgs&, int) { return {}; }
bool provoking_may(const Program&, const DrawArgs&, int) { return false; }
struct ProvokingRoom { explicit operator bool() const { return false; } };
ProvokingRoom provoking_room(int, const DrawArgs&) { std::abort(); }
PipeEntry* graphics_pipeline(const Program& p, NvnState&, const Targets&, int, const unsigned char*) {
    return &p == &seg_program ? &seg_pipe : &pipe_entry;
}
// (longshot: the operation's admission seam, vk_internal.h memory_admit, on as on macOS: counted, the buffers not modeled. A
// draw admits its buffers once its pipeline is known and before it binds any, so exactly the draws that are drawn admit)
struct BufferDemand { uint64_t gpu = 0, size = 0; int cls = 0; bool written = false; };
using DemandList = std::vector<BufferDemand>;
int admissions;
bool memory_admission_on() { return true; }
DemandList& demand_scratch() { static DemandList list; return list; }
void draw_demands(const NvnState&, const DrawArgs&, const Program&, DemandList&) {}
int replay_admit(int cmd, const BufferDemand*, size_t) { return ++admissions, cmd; }
int replay_handoff_cmd(int cmd) { return cmd; }
#include "cut/draw_writes_memory.inc"
void decision(const Program* cp, const Targets& at) {
    NvnState s; DrawArgs d; int cmd = 0, topo = 0; unsigned char types[8]{};
#include "cut/draw_readiness.inc"
    // Fake draw/consumer witness only: not actual GPU shader execution or resource binding.
    ++draws;
    if (effect) output = 42;
}
int failures;
void fx_check(bool ok, const char* label) { if (!ok) { ++failures; std::printf("FAIL %s\n", label); } }
void scenario(int kind, bool translated, bool pipeline_hot, bool persistent, bool fast = true, bool checked = true) {
    scans = early_reads = translation_waits = bounded_waits = pipeline_waits = draws = output = st_pending_skips = st_waits = admissions = 0;
    Program p; current = &p; effect = kind; fast_translation = fast;
    if (translated) publish();
    pipe_entry.ready.store(pipeline_hot, std::memory_order_release);
    pipe_entry.pipeline.store(pipeline_hot ? 1 : 0), pipe_entry.quick.store(0);
    quick_calls = hurries = brief_waits = 0;
    const bool force = std::getenv("RX_VK_PIPE_SKIP") && std::atoi(std::getenv("RX_VK_PIPE_SKIP")) == 0;
    const bool legacy = std::getenv("RX_VK_PIPE_SKIP") && std::atoi(std::getenv("RX_VK_PIPE_SKIP")) == 2;
    // (RX_VK_TRANSLATE_WAIT_MS set to a number of 0 or more, default and mode 1: an unknown translation on persistent targets
    // is waited for within a frame's bound, then left out; unset, negative or not a number: waited out, as #1573)
    double wait_ms = -1;
    const char* w = std::getenv("RX_VK_TRANSLATE_WAIT_MS");
    if (!w || !translate_wait::parse(w, wait_ms)) wait_ms = -1;
    const bool bounded = !actor_turf && wait_ms >= 0 && !force && !legacy && !translated && persistent;
    const bool spent = wait_ms <= 0;   // (a bound of 0: no wait at all, and none counted)
    const bool skip_unknown = (!actor_turf && legacy && !translated && persistent) || (bounded && (!fast || spent));
    const bool should_draw = !skip_unknown && (actor_turf || pipeline_hot || force || !persistent || kind != 0);
    // (RX_VK_PIPE_SKIP=0 waits for every pipeline: a quick one on offer is not asked for, nor drawn with)
    const bool offered = quick_gives;
    if (force) quick_gives = true;
    decision(&p, {persistent});
    quick_gives = offered;
    if (force) fx_check(quick_calls == 0, "RX_VK_PIPE_SKIP=0 asks for no quick pipeline");
    if (!checked) return;
    char label[120];
    std::snprintf(label, sizeof label, "kind%d translated%d hot%d persistent%d fast%d force%d", kind, translated, pipeline_hot,
                  persistent, fast, force);
    const int before = failures;
    fx_check(draws == int(should_draw), label);
    if (kind && should_draw) fx_check(output == 42, "producer write absent at fake consumer");
    fx_check(!early_reads, "metadata inspected before publication");
    fx_check(translation_waits == int(!translated && !skip_unknown && !bounded), "translation wait mode");
    fx_check(bounded_waits == int(bounded && !spent), "bounded translation wait mode");
    fx_check(st_waits == int(bounded && !spent) + (translation_waits + pipeline_waits), "a wait counted only when it could wait");
    if (actor_turf || pipeline_hot || force || !persistent || skip_unknown) fx_check(scans == 0, "unnecessary classification");
    fx_check(pipeline_waits == int(!pipeline_hot && should_draw), "pending pipeline must publish before draw");
    fx_check(admissions == draws, "the draw's buffers admitted once, after its pipeline is known, only when it is drawn");
    std::printf("%s %s draws%d skips%d scans%d twait%d pwait%d\n", failures == before ? "PASS" : "RED", label,
                draws, st_pending_skips, scans, translation_waits, pipeline_waits);
}
static int run_case(const char*) {
    for (int kind = 0; kind <= 4; ++kind)
        for (bool translated : {false, true})
            for (bool hot : {false, true}) scenario(kind, translated, hot, true);
    scenario(1, true, false, false);
    scenario(1, false, false, false);
    scenario(0, false, false, false);
    // (a translation that does not finish within the frame's bound: left out on persistent targets by default)
    for (int kind = 0; kind <= 4; ++kind)
        for (bool hot : {false, true}) scenario(kind, false, hot, true, false);
    actor_turf = true; scenario(0, false, false, true, false); actor_turf = false;
    if (!std::getenv("RX_VK_PIPE_SKIP") && !std::getenv("RX_VK_TRANSLATE_WAIT_MS")) {
        const auto quick_case = [](const char* label, int kind, bool translated, bool gives, double brief, bool fast, int want_draws,
                                   int want_quick, bool want_must, int want_hurries, int want_pwaits, int want_twaits) {
            quick_gives = gives, brief_ms = brief, fast_pipeline = fast;
            scenario(kind, translated, false, true, true, false);
            const int before = failures;
            fx_check(draws == want_draws, label);
            fx_check(quick_calls == want_quick && (!want_quick || last_must == want_must), "quick_pipeline asked as expected");
            fx_check(hurries == want_hurries && brief_waits == want_hurries, "the brief wait hurried and waited as expected");
            fx_check(pipeline_waits == want_pwaits, "the full build waited for as expected");
            fx_check(translation_waits == want_twaits, "a translation still waited out as before");
            fx_check(st_waits == translation_waits + pipeline_waits + brief_waits, "every wait counted");
            fx_check(pipe_entry.pipeline.load() != 0 || !want_draws, "drawn with a pipeline");
            fx_check(admissions == draws, "a quick-path draw admitted exactly when drawn");
            std::printf("%s quick %s\n", failures == before ? "PASS" : "RED", label);
            quick_gives = false, brief_ms = 0, fast_pipeline = false;
        };
        // label, kind, translated, quick gives, brief ms, build done in the brief wait, draws, quick asks, must, hurries, waits
        quick_case("skippable draw drawn with a quick pipeline", 0, true, true, 0, false, 1, 1, false, 0, 0, 0);
        quick_case("memory writer gets one too, as must, and does not wait", 1, true, true, 0, false, 1, 1, true, 0, 0, 0);
        quick_case("skippable, none quick, no brief wait: left out", 0, true, false, 0, false, 0, 1, false, 0, 0, 0);
        quick_case("skippable, none quick, built within the brief wait: drawn", 0, true, false, 100, true, 1, 1, false, 1, 0, 0);
        quick_case("skippable, none quick, not built within it: left out", 0, true, false, 100, false, 0, 1, false, 1, 0, 0);
        quick_case("memory writer, none quick: waits for the full build", 1, true, false, 100, false, 1, 1, true, 0, 1, 0);
        quick_case("untranslated: the translation waited out, then quick", 0, false, true, 100, false, 1, 1, false, 0, 0, 1);
    }
    {   // (SegBind) after the seam: a draw whose descriptors need pieces draws with its segmented variant, whose pipeline is waited
        // for (never the skip rule); one whose variant does not translate is left out once, counted and logged
        const auto seg_case = [](const char* label, int mode, bool seg_hot, int want_draws, int want_seg_waits, int want_lost) {
            seg_mode = mode, seg_waits = seg_lost_logs = skips = 0;
            seg_pipe.ready.store(seg_hot), seg_pipe.pipeline.store(seg_hot ? 3 : 0);
            scenario(0, true, true, true, true, false);   // (a skippable draw, translated, its plain pipeline ready)
            const int before = failures;
            fx_check(draws == want_draws, label);
            fx_check(seg_waits == want_seg_waits, "the segmented variant's pipeline waited for, never left out by the skip rule");
            fx_check(seg_lost_logs == want_lost && skips == want_lost, "a variant that does not translate: exactly one counted, logged skip");
            fx_check(admissions == 1, "the draw admitted once, at its seam, before its variant is chosen");
            std::printf("%s seg %s\n", failures == before ? "PASS" : "RED", label);
            seg_mode = 0;
        };
        seg_case("segmented variant, its pipeline not built yet: waited for and drawn", 1, false, 1, 1, 0);
        seg_case("segmented variant, its pipeline ready: drawn", 1, true, 1, 0, 0);
        seg_case("segmented variant not translated: left out once", 2, false, 0, 0, 1);
    }
    // (the switch's value: a typo is not read as 0)
    double v = 0;
    fx_check(translate_wait::parse("8", v) && v == 8, "parse 8");
    fx_check(translate_wait::parse(" 2.5 ", v) && v == 2.5, "parse 2.5 with spaces");
    fx_check(translate_wait::parse("-1", v) && v == -1, "parse -1");
    for (const char* bad : {"", "8ms", "off", "nan", "inf", " "}) fx_check(!translate_wait::parse(bad, v), "parse rejects a non-number");
    std::printf("%d failures; fake CPU decision check only\n", failures);
    return failures ? 1 : 0;
}
LS_SELF_MAIN(run_case)

TEST_CASE("the draw readiness decision under each RX_VK_PIPE_SKIP and RX_VK_TRANSLATE_WAIT_MS") {
    const int expected_cases = 34;   // (33, and the Longshot turf case: the block has actor_turf)
    for (const char* mode : {(const char*)nullptr, "0", "1", "2"})
        for (const char* wait : {(const char*)nullptr, "8", "0", "8ms"}) {
            CAPTURE((mode ? mode : "unset"));
            CAPTURE((wait ? wait : "unset"));
            ScopedEnv skip("RX_VK_PIPE_SKIP", mode), translate("RX_VK_TRANSLATE_WAIT_MS", wait);
            const SelfRun r = run_self("decide");
            CAPTURE(r.out);
            CHECK(r.status == 0);
            int kinds = 0, quick = 0;
            bool done = false;
            for (size_t at = 0; at < r.out.size();) {
                const size_t end = std::min(r.out.find('\n', at), r.out.size());
                const std::string line = r.out.substr(at, end - at);
                kinds += line.rfind("PASS kind", 0) == 0;
                quick += line.rfind("PASS quick", 0) == 0;
                done |= line == "0 failures; fake CPU decision check only";
                at = end + 1;
            }
            CHECK(done);
            CHECK(kinds == expected_cases);
            if (!mode && !wait) CHECK(quick == 7);   // (the quick path's cases run here)
        }
}

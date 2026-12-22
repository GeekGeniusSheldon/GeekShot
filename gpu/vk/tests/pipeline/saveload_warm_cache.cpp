// The save-load warm cache (vk_draw.cpp, vk_programs.cpp cut): pipeline_cache_play inits the play cache before
// play_cache_begin and indexes at create with no compile; the load marker is not written with RX_VK_PRECOMPILE=0; a state
// new to play is not probed; a pipeline let go undrawn is made again from its cache; a key's first draw is recorded once.
#define _CRT_SECURE_NO_WARNINGS
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "check.h"
#include "std_all.h"
#include <utility>

#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/pipe_fast.h"
#include "gpu/vk/quick_pipe.h"
#include "gpu/vk/setting_text.h"   // (setting_number, setting_choice: the settings as the old switches' text)
using mkwvk::setting_choice;
using mkwvk::setting_number;
#include "settings_stand_in.h"

#define PROF_EXACT() ((void)0)
#define FINE_N(a, b) ((void)0)
#define FINE_X(a, b) ((void)0)
#define VK_NULL_HANDLE nullptr

using VkPipeline = void*;
using VkPipelineCache = void*;
using VkPrimitiveTopology = int;
constexpr int VK_DRIVER_ID_AMD_PROPRIETARY = 1;

struct {
    int driver_id = 0;
    struct { bool pipelineCreationCacheControl = true; } vk13;
    bool eds3_blend = true, eds3_polygon = true, eds3_clamp = true, eds3_a2c = true;
} dev;

struct PipeEntry {
    std::atomic<bool> ready{false};
    std::atomic<VkPipeline> pipeline{nullptr};
    std::atomic<uint8_t> how{0}, quick{0};
};

struct Program {
    uint64_t key = 0;
    uint64_t variant = 0;
    bool fallback = false;
    bool rt_gi = false;       // (a Ray tracing row's lit variant, vk_rt_lit.cpp: none here)
    uint8_t rt_refl = 0;
    uint8_t coat_set = 0;     // (a mod's coat, vk_coat.h)
    bool lit_made() const { return rt_gi || rt_refl || coat_set; }
    bool modules_dropped = false;
    bool mesh = false;
    struct StageStub {
        uint32_t vk_stage = 0;
        struct {
            struct {
                bool Generic(size_t) const { return false; }
            } loads{};
            bool stores_frag_color[8]{};
            uint8_t frag_color_components[8]{};
        } info{};
    };
    std::vector<StageStub> stages{};
};

struct NvnState {
    uint32_t vattr[16]{};
    struct { uint32_t divisor = 0; } vstream[16]{};
    uint64_t blend[8]{};
    int nvattr = 0;
    struct { uint32_t blend_en = 0; } color{};
    struct { uint32_t mask = 0; } chmask{};
    struct { uint32_t mode = 0; } poly{};
    bool depth_clamp = false;
    struct { bool a2c = false; } ms{};
};

struct Targets {
    int n = 1;
    uint32_t samples = 1;
    uint32_t color_format[8]{};
    uint32_t depth_format = 0;
};

struct PipeFast {
    bool on = false;
    PipeEntry* pe = nullptr;
    uint64_t prog = 0, variant = 0;
    int topo = 0;
    uint32_t samples = 0, n = 0, depth = 0, nvattr = 0;
    uint32_t blend_en = 0, chmask = 0, poly = 0, clamp = 0, a2c = 0;
    uint32_t formats[8]{}, vattr[16]{}, div[16]{};
    uint64_t blend[8]{};
};

struct NoteRef {
    uint64_t key = 0, prog = 0, variant = 0;
    int64_t at = 0;
    uint32_t vattr[16]{};
    uint8_t color_types[8]{};
};

struct PipeNote {
    uint64_t key = 0, prog = 0, variant = 0;
    uint32_t n = 1;
    NvnState s{};
};

struct ComputePlan {
    std::unordered_set<uint64_t> keys;
    bool none = false;
};

static thread_local PipeFast pipe_fast[2]{};
static thread_local int pipe_fast_mode = 0;
static inline mkwvk::pipe_fast::StateT<PipeEntry>& pipe_fast_tls() {
    static thread_local mkwvk::pipe_fast::StateT<PipeEntry> st;
    return st;
}
static inline void pipe_fast_check_record(mkwvk::pipe_fast::StateT<PipeEntry>&, const Program&, const Targets&, uint8_t,
                                          uint64_t, uint64_t, PipeEntry*, PipeEntry*, bool) {}
static thread_local bool ask_start_first = false;
thread_local bool gate_busy = false;
static thread_local bool slow_full_build = false;
static thread_local struct {
    int64_t pipes_new = 0;
    uint8_t made_how = 0;
} use_counters;

static struct {
    std::atomic<int64_t> pipes_taken{0};
    std::atomic<int64_t> load_pipes_cold{0};
    std::atomic<int64_t> load_computes_cold{0};
    std::atomic<int64_t> play_pipes_new{0};
    std::atomic<int64_t> play_from_start{0};
    std::atomic<int64_t> play_from_driver{0};
    std::atomic<int64_t> play_compiled{0};
} census;

static std::unordered_map<uint64_t, std::unique_ptr<PipeEntry>> pipelines;
static std::mutex kept_ready_mu;
static std::unordered_map<uint64_t, VkPipeline> kept_ready;
static std::atomic<size_t> kept_ready_n{0};
[[maybe_unused]] static std::unordered_set<uint64_t> kept_released;
[[maybe_unused]] static std::atomic<int64_t> kept_rebuilt{0}, kept_rebuilt_cold{0};

std::mutex note_mu, state_mu;
FILE* note_file = nullptr;
FILE* state_file = nullptr;
static std::unordered_set<uint64_t> noted;

static VkPipelineCache pcache = nullptr;
static bool stub_precompile_wanted = false;
static bool stub_load_at_create = true;
static bool stub_gpl = false;
static bool stub_fresh_note = false;
static bool stub_predicted = false;
static bool stub_probe_hits = true;
static bool stub_probe_busy = false;
static uint8_t stub_probe_how = 2;
static int stub_probe_sleep_ms = 0;
static uint64_t stub_frame_no = 1;
static int stub_pcache_init_calls = 0;
static int stub_play_cache_begin_calls = 0;
static bool stub_pcache_ready_at_play_begin = false;
static int stub_programs_play_begin_calls = 0;
static int stub_start_note_refs_calls = 0;
static bool stub_start_note_refs_take = false;
static int stub_notes_open_calls = 0;
static int stub_state_open_calls = 0;
static int stub_programs_index_calls = 0;
static size_t stub_programs_index_notes = 0;
static size_t stub_programs_index_computes = 0;
static std::unordered_set<uint64_t> stub_kept_keys;
static std::vector<NoteRef> stub_note_refs;
static ComputePlan stub_compute_plan;

int stub_build_calls = 0;
static int stub_build_probe_calls = 0;
[[maybe_unused]] static int stub_build_probe_ask_start_first = 0;
static int stub_jobs_pushed = 0;
[[maybe_unused]] static int stub_predicted_use_calls = 0;
[[maybe_unused]] static int stub_predicted_use_how = 0;
int64_t st_link_us = 0, st_links = 0;
static int fake_pipe_token = 1;

static int stub_marker_writes = 0;
static int stub_strike_writes = 0;
static int stub_lacked_writes = 0;

inline void logf(const char*, ...) {}

inline bool precompile_wanted() { return stub_precompile_wanted; }
inline bool programs_load_at_create() { return stub_load_at_create; }
inline std::unordered_set<uint64_t> program_cache_kept_keys() { return stub_kept_keys; }
inline std::vector<NoteRef> start_note_refs(bool take) {
    ++stub_start_note_refs_calls;
    stub_start_note_refs_take = take;
    return stub_note_refs;
}
inline void notes_open_locked(const std::vector<std::unique_ptr<PipeNote>>*) {
    ++stub_notes_open_calls;
    note_file = reinterpret_cast<FILE*>(1);
}
inline void state_open_locked() {
    ++stub_state_open_calls;
    state_file = reinterpret_cast<FILE*>(1);
}
inline const char* precompile_computes_which() { return "listed"; }
inline ComputePlan computes_plan(const char*, bool) { return stub_compute_plan; }
inline void programs_index(std::vector<NoteRef> notes, const std::unordered_set<uint64_t>& computes) {
    ++stub_programs_index_calls;
    stub_programs_index_notes = notes.size();
    stub_programs_index_computes = computes.size();
}
inline void pcache_init() {
    ++stub_pcache_init_calls;
    if (!pcache) pcache = reinterpret_cast<VkPipelineCache>(0x1234);
}
inline void play_cache_begin() {
    ++stub_play_cache_begin_calls;
    stub_pcache_ready_at_play_begin = (pcache != nullptr);
}
inline void programs_play_begin() { ++stub_programs_play_begin_calls; }
inline void programs_start_measure(bool) {}

#ifdef __linux__
inline bool prepare_left_workers() { return true; }
namespace linux_pressure {
inline bool read_meminfo(uint64_t*, uint64_t*, uint64_t*, uint64_t*, bool*) { return false; }
inline uint64_t avail_reserve(const char*) { return 0; }
inline uint64_t commit_reserve(const char*) { return 0; }
inline uint64_t shortfall(uint64_t, uint64_t, uint64_t, uint64_t, bool) { return 0; }
inline bool should_drop_modules(uint64_t, uint64_t, const char*, const char*, bool = false) { return false; }
}
inline size_t program_cache_drop_modules() { return 0; }
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#endif

inline int topology_class(VkPrimitiveTopology t) { return t; }
inline int pipeline_class(VkPrimitiveTopology t) { return topology_class(t); }   // (draw_key.h: off MoltenVK)
inline bool pipe_same(uint64_t, uint64_t, int, uint32_t, int, uint32_t, const uint32_t[8], int, const uint32_t[16],
                      const uint32_t[16], uint32_t, const uint64_t[8], uint32_t, uint32_t, uint32_t, uint32_t,
                      uint64_t, uint64_t, int, uint32_t, uint32_t, uint32_t, const uint32_t[8], uint32_t,
                      const uint32_t[16], const uint32_t[16], uint32_t, const uint64_t[8], uint32_t, uint32_t,
                      uint32_t, uint32_t) {
    return false;
}
inline uint64_t pipeline_key(const Program& p, const NvnState&, const Targets& at, VkPrimitiveTopology topo) {
    return (uint64_t(at.n) << 48) ^ (p.key << 16) ^ (p.variant << 4) ^ (uint64_t)topo;
}
inline bool pipeline_note(uint64_t, const Program&, const NvnState&, const Targets&, VkPrimitiveTopology, const uint8_t*) {
    return stub_fresh_note;
}
static std::vector<uint64_t> stub_drawn;   // (pipeline_drawn's keys, in order)
inline void pipeline_drawn(uint64_t key) { stub_drawn.push_back(key); }
inline bool predicted_key(uint64_t) { return stub_predicted; }
inline void predicted_use(int how) { ++stub_predicted_use_calls; stub_predicted_use_how = how; }
inline bool gpl_wanted() { return stub_gpl; }
inline bool program_modules_dropped(const Program& p) { return p.modules_dropped; }
static int stub_complete_calls = 0;
inline bool program_cache_complete_graphics(const Program& p) {   // (the modules made again: build_graphics can use them)
    ++stub_complete_calls;
    const_cast<Program&>(p).modules_dropped = false;
    return true;
}
inline VkPipeline gpl_link(const Program&, const NvnState&, const Targets&, VkPrimitiveTopology, uint64_t[2]) { return nullptr; }
inline void gpl_build_cold(const Program&, const NvnState&, const Targets&, VkPrimitiveTopology, int, uint64_t) {}
inline uint64_t texture_frame_no() { return stub_frame_no; }
static uint64_t cached_blend = 0;
inline VkPipeline build_graphics(const Program& p, const NvnState& s, const Targets&, VkPrimitiveTopology, int = -1, bool* cold = nullptr) {
    ++stub_build_calls;
    if (cold) {
        ++stub_build_probe_calls;
        if (ask_start_first) ++stub_build_probe_ask_start_first;
        if (stub_probe_sleep_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(stub_probe_sleep_ms));
        if (p.modules_dropped) return nullptr;
        if (stub_probe_busy) {
            gate_busy = true;
            *cold = true;
            return nullptr;
        }
        if (!stub_probe_hits || s.blend[0] != cached_blend) {
            *cold = true;
            return nullptr;
        }
        use_counters.made_how = stub_probe_how;
        return reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(++fake_pipe_token));
    }
    use_counters.made_how = 3;
    return reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(++fake_pipe_token));
}
inline void jobs_push(std::function<void()>, bool = false, std::atomic<bool>* = nullptr, std::function<void()> = {}) {
    ++stub_jobs_pushed;
}
inline void jobs_push_late(std::function<void()>, std::atomic<bool>* = nullptr, std::function<void()> = {}) { std::abort(); }

// ---- Production blocks cut from gpu/vk/vk_draw.cpp ----
// (the RAM a play-cache start reads, vk_programs.cpp: a 16 GB PC; pipeline_cache_play.inc reads it since #3370)
static uint32_t ram_total_mb() { return 16384; }
#include "cut/warm_pipeline_cache_play.inc"

// ---- Production blocks cut from gpu/vk/vk_programs.cpp ----
namespace load_default {
constexpr double kLongMs = 50.0;
constexpr double kStrikeMs = 500.0;
constexpr double kNowMs = 2000.0;
constexpr long long kNotInCacheMost = 10;
enum class Waits { kFine, kStrike, kMark };
inline bool counts(double ms) { return ms >= kLongMs; }
inline Waits waits_verdict(double long_ms, bool struck_before) {
    if (long_ms > kNowMs) return Waits::kMark;
    if (long_ms > kStrikeMs) return struck_before ? Waits::kMark : Waits::kStrike;
    return Waits::kFine;
}
inline bool caches_lacked(long long n) { return n > kNotInCacheMost; }
constexpr uint64_t kShortRamMb = 1536;
inline bool ram_short(uint64_t avail_mb) { return avail_mb < kShortRamMb; }
enum class Marker { kLacked };
inline bool marker_counts(Marker, uint32_t) { return true; }
inline bool strike_write(const std::string&, double) { ++stub_strike_writes; return true; }
inline bool marker_write(const std::string&, double, double) { ++stub_marker_writes; return true; }
inline bool marker_write_lacked(const std::string&, long long) { ++stub_lacked_writes; return true; }
} // namespace load_default

static std::string load_fallback_path() { return "longshot_load_start.txt"; }
static std::atomic<bool> struck_last_session{false};
static uint64_t sampled_load_ram_mb() { return UINT64_MAX; }   // (there is no RAM sample: every long wait counts)
static std::atomic<int64_t> wait_worst_ns{0}, wait_long_ns{0}, wait_short_ns{0}, wait_unfiltered_ns{0};
static std::atomic<bool> wait_struck{false};
static std::mutex marker_mu;
static bool wait_marked = false, lacked_marked = false;

#include "cut/warm_load_wait_note.inc"
#include "cut/warm_programs_frames_note.inc"

// ---- Production programs_index() cut from gpu/vk/vk_programs.cpp (tested in isolation for one-shot idempotency) ----
namespace prod_index {
using Clock = std::chrono::steady_clock;
struct IndexNote { int64_t at; uint64_t variant, key; };
struct Signature { uint32_t vattr[16]{}; uint8_t color_types[8]{}; };
static std::atomic<bool> index_ready{false};
static std::unordered_map<uint64_t, std::vector<IndexNote>> index_notes;
static std::vector<Signature> index_signatures;
static std::unordered_set<uint64_t> index_computes;
static std::unordered_set<uint64_t> index_kept;
static std::unordered_map<uint64_t, std::vector<uint64_t>> index_compute_variants;
static std::mutex jobs_mu;
static bool workers_started = false;
static inline uint32_t attribute_type_of(uint32_t a) { return a & 0xFFu; }
static inline std::vector<std::pair<uint64_t, uint64_t>> compute_variants_learned() { return {{0x9999, 7}}; }
static inline int workers_cap(bool) { return 0; }
static inline void load_worker(int) {}
static PipeNote saved;
static int reads = 0;
[[maybe_unused]] static FILE* own_handle(const std::string&, int) { return nullptr; }
[[maybe_unused]] static std::string pipe_notes_file() { return {}; }
[[maybe_unused]] static bool pipe_note_at(FILE*, int64_t at, PipeNote* note) {
    ++reads;
    *note = saved;
    return at == 64;
}
[[maybe_unused]] static bool note_key_holds(const Program& p, const PipeNote& note) {
    return pipeline_key(p, note.s, Targets{int(note.n)}, 3) == note.key;
}
struct PipeSource {
    const char* name() const { return "pipeline caches"; }
    VkPipeline graphics(const Program& p, const PipeNote& note) {
        bool cold = false;
        return build_graphics(p, note.s, {}, 3, -1, &cold);
    }
};
static inline PipeSource pipeline_source() { return {}; }
static inline double ms_between(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}
#include "cut/warm_programs_index.inc"
} // namespace prod_index

using prod_index::programs_retry_deferred;
thread_local bool service_skipped = false;   // (vk_draw.cpp, MtlCrash: no compiler service here)
template <class... A> static void graphics_rebuild(A&&...) {}
#include "cut/warm_graphics_pipeline.inc"


static void reset_play_state() {
    pcache = nullptr;
    note_file = nullptr;
    state_file = nullptr;
    noted.clear();
    stub_pcache_init_calls = 0;
    stub_play_cache_begin_calls = 0;
    stub_pcache_ready_at_play_begin = false;
    stub_programs_play_begin_calls = 0;
    stub_start_note_refs_calls = 0;
    stub_start_note_refs_take = false;
    stub_notes_open_calls = 0;
    stub_state_open_calls = 0;
    stub_programs_index_calls = 0;
    stub_programs_index_notes = 0;
    stub_programs_index_computes = 0;
}

static void reset_pipe_counters() {
    stub_build_calls = 0;
    stub_build_probe_calls = 0;
    stub_build_probe_ask_start_first = 0;
    stub_jobs_pushed = 0;
    stub_predicted_use_calls = 0;
    stub_predicted_use_how = 0;
    census.play_from_start = 0;
    census.play_from_driver = 0;
    census.load_pipes_cold = 0;
    census.pipes_taken = 0;
    stub_probe_sleep_ms = 0;
    stub_probe_busy = false;
}

TEST_CASE("save-load warm cache: play-cache init, load-at-create index, marker guard, no cache probe, drawn record") {
    ScopedEnv env1("RX_VK_SYNC_PIPELINES", nullptr), env2("LONGSHOT_PREPARE_ONLY", nullptr), env3("RX_VK_NO_PROGRAM_CACHE", nullptr),
        env4("RX_VK_NO_STATE_LIST", nullptr);
    // 1. Play-cache init + create-time index: precompile_wanted()==false, warm kept keys -> pcache_init runs before
    //    play_cache_begin, and programs_index runs.
    reset_play_state();
    stub_precompile_wanted = false;
    stub_load_at_create = true;
    stub_kept_keys = {0x1111, 0x2222};
    stub_note_refs = {NoteRef{101, 0x1111, 1, 16, {}, {}}, NoteRef{102, 0x2222, 2, 32, {}, {}}};
    stub_compute_plan = {{0x9999}, false};
    pipeline_cache_play();
    CHECK(stub_pcache_init_calls == 1);
    CHECK(stub_play_cache_begin_calls == 1);
    CHECK(stub_pcache_ready_at_play_begin);
    CHECK((stub_start_note_refs_calls == 1 && stub_start_note_refs_take));
    CHECK((stub_notes_open_calls == 1 && noted.count(101) && noted.count(102)));
    CHECK(stub_state_open_calls == 1);
    CHECK((stub_programs_index_calls == 1 && stub_programs_index_notes == 2 && stub_programs_index_computes == 1));
    CHECK(stub_programs_play_begin_calls == 1);

    // 1b. RX_VK_NO_PROGRAM_CACHE=1 -> pcache_init + play_cache_begin still run, indexing & state/notes open are skipped.
    reset_play_state();
    stub_precompile_wanted = false;
    stub_load_at_create = true;
    stub_kept_keys = {0x1111, 0x2222};
    {
        ScopedEnv off("RX_VK_NO_PROGRAM_CACHE", "1");
        pipeline_cache_play();
    }
    CHECK((stub_pcache_init_calls == 1 && stub_pcache_ready_at_play_begin));
    CHECK(stub_start_note_refs_calls == 0);
    CHECK((stub_notes_open_calls == 0 && stub_state_open_calls == 0));
    CHECK(stub_programs_index_calls == 0);
    CHECK(stub_programs_play_begin_calls == 1);

    // 1c. programs_index() one-shot guard: calling programs_index() twice does not duplicate index_notes,
    //     index_signatures, or index_compute_variants.
    {
        std::vector<NoteRef> n1 = {NoteRef{101, 0x1111, 1, 16, {}, {}}, NoteRef{102, 0x2222, 2, 32, {}, {}}};
        std::unordered_set<uint64_t> c1 = {0x9999};
        prod_index::programs_index(n1, c1);
        CHECK(prod_index::index_ready.load());
        CHECK(prod_index::index_notes[0x1111].size() == 1);
        CHECK(prod_index::index_notes[0x2222].size() == 1);
        CHECK(prod_index::index_signatures.size() == 1);
        CHECK(prod_index::index_compute_variants[0x9999].size() == 1);
        // Second call must be a no-op.
        prod_index::programs_index(n1, c1);
        CHECK(prod_index::index_notes[0x1111].size() == 1);
        CHECK(prod_index::index_notes[0x2222].size() == 1);
        CHECK(prod_index::index_signatures.size() == 1);
        CHECK(prod_index::index_compute_variants[0x9999].size() == 1);
    }

    // 2. Cold cache: empty kept keys -> pcache_init + play_cache_begin still run, programs_index is skipped.
    reset_play_state();
    stub_precompile_wanted = false;
    stub_load_at_create = true;
    stub_kept_keys.clear();
    pipeline_cache_play();
    CHECK((stub_pcache_init_calls == 1 && stub_pcache_ready_at_play_begin));
    CHECK(stub_programs_index_calls == 0);

    // 3. When precompile_wanted()==true: pipeline_cache_play does NOT re-run programs_index.
    reset_play_state();
    stub_precompile_wanted = true;
    stub_load_at_create = true;
    stub_kept_keys = {0x1111};
    pipeline_cache_play();
    CHECK((stub_pcache_init_calls == 1 && stub_pcache_ready_at_play_begin));
    CHECK(stub_programs_index_calls == 0);

    // 4. Safety-net guard: RX_VK_PRECOMPILE=0 (!precompile_wanted) must NOT poison longshot_load_start.txt or strike.
    stub_precompile_wanted = false;
    stub_load_at_create = true;
    census.load_pipes_cold = 500;
    census.load_computes_cold = 50;
    wait_worst_ns = 0; wait_long_ns = 0; wait_marked = false; lacked_marked = false; wait_struck = false;
    stub_marker_writes = 0; stub_strike_writes = 0; stub_lacked_writes = 0;
    programs_frames_note();
    load_wait_note(3000LL * 1000000LL);
    CHECK(stub_lacked_writes == 0);
    CHECK((stub_marker_writes == 0 && stub_strike_writes == 0));

    // ... while precompile_wanted()==true still triggers the safety net normally.
    stub_precompile_wanted = true;
    programs_frames_note();
    CHECK(stub_lacked_writes == 1);
    wait_marked = false; wait_struck = false; wait_long_ns = 0;
    load_wait_note(3000LL * 1000000LL);
    CHECK(stub_marker_writes == 1);

    // 5. A pipeline state new to play: no ask of the caches before the background build (no probe), the entry not ready.
    NvnState s{};
    Targets at{};
    uint8_t types[8]{};
    reset_pipe_counters();
    dev.vk13.pipelineCreationCacheControl = true;
    stub_probe_hits = true;
    stub_fresh_note = false;
    stub_predicted = false;
    Program p1{0x10, 1, false, false};
    PipeEntry* e1 = graphics_pipeline(p1, s, at, 3, types);
    CHECK((e1 && !e1->ready.load() && e1->pipeline.load() == nullptr));
    CHECK((stub_build_probe_calls == 0 && stub_jobs_pushed == 1));
    CHECK((census.play_from_start.load() == 0 && census.play_from_driver.load() == 0));

    // 6. A noted state the loader yielded to first use (main's own path): asked of its cache once; cold, it goes to the
    //    background build.
    reset_pipe_counters();
    stub_probe_hits = false;
    Program p2{0x16, 1, false, false};
    const uint64_t k2 = pipeline_key(p2, s, at, 3);
    kept_ready[k2] = nullptr;
    kept_ready_n.store(kept_ready.size(), std::memory_order_release);
    PipeEntry* e2 = graphics_pipeline(p2, s, at, 3, types);
    CHECK((e2 && !e2->ready.load()));
    CHECK((stub_build_probe_calls == 1 && census.load_pipes_cold.load() == 1 && stub_jobs_pushed == 1));

    // 6b. A noted state whose pipeline was made ahead and let go undrawn (pipelines_undrawn_tick_at), its program's modules
    //     let go too since (load_work): the modules made again on this thread, the pipeline made from its cache at once, and
    //     not counted as one the caches lacked at a load (programs_frames_note would write the start marker from that).
    reset_pipe_counters();
    stub_probe_hits = true;
    stub_complete_calls = 0;
    Program p2b{0x17, 1, false, false};
    p2b.modules_dropped = true;
    const uint64_t k2b = pipeline_key(p2b, s, at, 3);
    kept_ready[k2b] = nullptr;
    kept_released.insert(k2b);
    kept_ready_n.store(kept_ready.size(), std::memory_order_release);
    PipeEntry* e2b = graphics_pipeline(p2b, s, at, 3, types);
    CHECK((e2b && e2b->ready.load() && e2b->pipeline.load() != nullptr));
    CHECK((stub_complete_calls == 1 && stub_build_probe_calls == 1 && stub_jobs_pushed == 0));
    CHECK((census.load_pipes_cold.load() == 0 && !kept_released.count(k2b)));
    //     ... and one whose cache has it no more goes to the background build, still not counted as a load's.
    reset_pipe_counters();
    stub_probe_hits = false;
    Program p2c{0x18, 1, false, false};
    const uint64_t k2c = pipeline_key(p2c, s, at, 3);
    kept_ready[k2c] = nullptr;
    kept_released.insert(k2c);
    kept_ready_n.store(kept_ready.size(), std::memory_order_release);
    PipeEntry* e2c = graphics_pipeline(p2c, s, at, 3, types);
    CHECK((e2c && !e2c->ready.load() && stub_jobs_pushed == 1));
    CHECK(census.load_pipes_cold.load() == 0);

    // The logical key omits dynamic blend. AMD can still require the prepared equation even with blending disabled.
    enum Trial { Restored, Warm, Busy, Stale, ChangedTargets, Unreadable, Static, Cold, OtherDriver, SameEquation, Released };
    for (auto trial : {Restored, Warm, Busy, Stale, ChangedTargets, Unreadable, Static, Cold, OtherDriver, SameEquation, Released}) {
        CAPTURE(trial);
        reset_pipe_counters();
        Program prog{uint64_t(0x80 + trial), 7};
        NvnState live{};
        live.blend[0] = 123;
        const auto key = pipeline_key(prog, live, at, 3);
        kept_ready[key] = nullptr;
        kept_ready_n = kept_ready.size();
        prod_index::index_notes[prog.key] = {{64, prog.variant, key}};
        prod_index::saved = {key, prog.key, prog.variant};
        prod_index::reads = 0;
        cached_blend = trial == Warm ? live.blend[0] : 0;
        stub_probe_busy = trial == Busy;
        if (trial == Stale) prod_index::saved.variant++;
        if (trial == ChangedTargets) prod_index::saved.n++;   // matching header, different baked key
        if (trial == Unreadable) prod_index::index_notes[prog.key][0].at++;
        if (trial == SameEquation) prod_index::saved.s = live;
        // Start can release an undrawn pipeline but never publishes a note index.
        const auto released_cold = kept_rebuilt_cold.load();
        if (trial == Released) {
            kept_released.insert(key);
            prod_index::index_ready = false;
        }
        dev.driver_id = trial == OtherDriver ? 0 : VK_DRIVER_ID_AMD_PROPRIETARY;
        dev.eds3_blend = trial != Static;
        stub_probe_hits = trial != Cold;
        auto* entry = graphics_pipeline(prog, live, at, 3, types);
        const bool ready = trial == Restored || trial == Warm;
        const bool retry = trial == Restored || trial == Cold;
        const bool read = retry || trial == Stale || trial == ChangedTargets || trial == Unreadable || trial == SameEquation;
        CHECK(entry->ready.load() == ready);
        CHECK(stub_jobs_pushed == !ready);
        CHECK(stub_build_probe_calls == (retry ? 2 : 1));
        CHECK(prod_index::reads == read);
        CHECK(census.load_pipes_cold.load() == (!ready && trial != Released));
        CHECK(kept_rebuilt_cold.load() == released_cold + (trial == Released));
        CHECK(live.blend[0] == 123);
    }
    prod_index::index_ready = true;
    dev.driver_id = 0;
    cached_blend = 0;
    stub_probe_hits = true;

    // 7. RX_VK_PIPE_FAST=1 fast L1 path: creates once and hits L1 on repeat without re-probing or pushing jobs.
    reset_pipe_counters();
    pipe_fast_mode = 1;
    Program p3{0x22, 1, false, false};
    PipeEntry* e3a = graphics_pipeline(p3, s, at, 3, types);
    PipeEntry* e3b = graphics_pipeline(p3, s, at, 3, types);
    CHECK((e3a && e3a == e3b && stub_jobs_pushed == 1));

    // 8. A key's first draw this session is written in the record of drawn pipelines (pipeline_drawn), once, whichever way
    //    it is made (new, kept ready, deferred, let go); a later draw of it is not; a lit variant's (not in the notes) never.
    pipe_fast_mode = 0;
    reset_pipe_counters();
    const size_t drawn_before = stub_drawn.size();
    CHECK(std::count(stub_drawn.begin(), stub_drawn.end(), k2b) == 1);   // (6b: one let go, drawn)
    CHECK(std::count(stub_drawn.begin(), stub_drawn.end(), k2) == 1);    // (6: one deferred, drawn)
    Program p4{0x31, 1, false, false};
    const uint64_t k4 = pipeline_key(p4, s, at, 3);
    kept_ready[k4] = reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(0x4444));   // (made ahead: kept ready)
    kept_ready_n.store(kept_ready.size(), std::memory_order_release);
    PipeEntry* e4 = graphics_pipeline(p4, s, at, 3, types);
    PipeEntry* e4b = graphics_pipeline(p4, s, at, 3, types);
    CHECK((e4 && e4 == e4b && e4->ready.load()));
    Program p5{0x32, 1, false, false};
    const uint64_t k5 = pipeline_key(p5, s, at, 3);
    graphics_pipeline(p5, s, at, 3, types);   // (new to play: the background build)
    graphics_pipeline(p5, s, at, 3, types);
    Program p6{0x33, 1, false, false};
    p6.rt_gi = true;
    kept_ready[pipeline_key(p6, s, at, 3)] = reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(0x6666));   // (taken)
    kept_ready_n.store(kept_ready.size(), std::memory_order_release);
    CHECK(graphics_pipeline(p6, s, at, 3, types)->ready.load());
    Program p7{0x34, 1, false, false};
    p7.rt_refl = 1;
    kept_ready[pipeline_key(p7, s, at, 3)] = reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(0x7777));   // (taken)
    kept_ready_n.store(kept_ready.size(), std::memory_order_release);
    CHECK(graphics_pipeline(p7, s, at, 3, types)->ready.load());
    Program p8{0x35, 1, false, false};
    p8.coat_set = 1;
    kept_ready[pipeline_key(p8, s, at, 3)] = reinterpret_cast<VkPipeline>(static_cast<uintptr_t>(0x8888));   // (taken)
    kept_ready_n.store(kept_ready.size(), std::memory_order_release);
    CHECK(graphics_pipeline(p8, s, at, 3, types)->ready.load());
    CHECK(stub_drawn.size() == drawn_before + 2);
    CHECK((std::count(stub_drawn.begin(), stub_drawn.end(), k4) == 1 && std::count(stub_drawn.begin(), stub_drawn.end(), k5) == 1));

}

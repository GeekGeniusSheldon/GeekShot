// The start-up bar counts the load-at-create pass after the warm (vk_draw.cpp precompile_run's branch, cut): a first start
// after a preparation stayed at 100% through the second pass; start_steps counts that pass's steps.
#include "check.h"
#include "src_rules.h"
#include "std_all.h"
#include "vk_progress.h"
#include "start_steps.h"
using namespace mkwvk;
typedef void (*Progress)(size_t, size_t);

// (the start: its notes covered or not, a --prepare-shaders run or not; each pass a number of steps)
static bool covered, prepare_only, warm_leaves_marker, load_at_create, rgba16f, by_preparation;
static int warm_calls, create_calls;
static size_t warm_n = 42475, create_n = 4568, steps_guess = 4568;
static PrepareBar bar;
static std::vector<double> after_warm;   // (the bar's fraction at each tick of the second pass)
static bool in_create;
static size_t last_done, last_total, fell_through_total;

static void tick(size_t done, size_t total) {
    bar.at(2, done, total);
    last_done = done, last_total = total;
    const double f = bar.fraction();   // (the painter reads it at every frame)
    if (in_create) after_warm.push_back(f);
}
static void start_tick(size_t done, size_t total) { fell_through_total = total, (void)done; }

namespace stub {
static bool programs_load_at_create() { return load_at_create; }
static bool scene_targets_rgba16f() { return rgba16f; }
static void pcache_init() {}
static bool pcache_file_rejected = false;
static bool pcache_drop_stale() { return false; }
static bool pcache_files_unused() { return false; }
static int remove(const char*) { return 0; }
struct Path { const char* c_str() const { return ""; } };
static Path precompile_built_path() { return {}; }
static bool precompile_covers_notes() { return covered; }
static bool env_on(const char* name) { return prepare_only && !std::strcmp(name, "LONGSHOT_PREPARE_ONLY"); }
static bool notes_lost_by_driver(bool) { return false; }
static bool precompile_marker_by_preparation() { return by_preparation; }
struct StartNoteRefs {};   // (vk_draw.cpp: the start's kept references of the notes, let go when the load at create is not run)
static StartNoteRefs start_note_refs_kept;
static bool prepare_stopped() { return false; }
static size_t program_cache_fallback_steps() { return steps_guess; }
static void pipelines_drawn_open() {}   // (vk_draw.cpp: the record of the keys play draws, opened before play)
static void precompile_warm(Progress progress) {
    warm_calls++;
    for (size_t d = 0; d <= warm_n; d += 997) if (progress) progress(d, warm_n);
    if (progress) progress(warm_n, warm_n);
    covered = warm_leaves_marker;   // (the preparation's own warm leaves it too: warm_bounded.h leaves_marker)
}
static void precompile_at_create(Progress progress) {
    create_calls++;
    if (!create_n) return;   // (no workers, no progress: bounded_wait's kDone)
    in_create = true;
    for (size_t d = 0; d <= create_n; d += 101) if (progress) progress(d, create_n);
    if (progress) progress(create_n, create_n);
    in_create = false;
}

static void run(Progress progress) {
#include "cut/start_create_branch.inc"
    if (progress) progress(1, 7);   // (RX_VK_LOAD=start's own path: its own count)
}
}  // namespace stub
using stub::run;

static void reset(bool c, bool p) {
    load_at_create = warm_leaves_marker = true;
    rgba16f = by_preparation = false;
    warm_calls = create_calls = 0;
    covered = c, prepare_only = p, bar = PrepareBar{}, after_warm.clear(), last_done = last_total = 0;
    bar.skip(0), bar.skip(1), bar.guess(2, 1);
}

TEST_CASE("the start-up bar through a first start's two passes: under 100% until the load at create ends, and moving") {
    // (the first start after a preparation: the warm, then the second pass; under 100% until its end, and moving)
    reset(false, false);
    run(tick);
    CHECK(!after_warm.empty());
    bool under = true;
    for (size_t i = 0; i + 1 < after_warm.size(); i++) under = under && after_warm[i] < 1.0;
    CHECK(under);
    CHECK((after_warm.size() > 2 && after_warm[after_warm.size() - 2] > after_warm.front()));
    CHECK((bar.fraction() == 1.0 && last_done == last_total));
    // (no steps counted before the second pass, while it has some: under 100% through it, 100% at its end)
    steps_guess = 0;
    reset(false, false);
    run(tick);
    CHECK(!after_warm.empty());
    under = true;
    for (size_t i = 0; i + 1 < after_warm.size(); i++) under = under && after_warm[i] < 1.0;
    CHECK(under);
    CHECK((bar.fraction() == 1.0 && last_done == last_total));
    // (and none, with nothing to do: the bar ends at 100% when the pass returns)
    create_n = 0;
    reset(false, false);
    run(tick);
    CHECK((after_warm.empty() && bar.fraction() == 1.0 && last_done == last_total));
    create_n = 4568, steps_guess = 4568;
    // (notes covered: the second pass alone, from 0)
    reset(true, false);
    run(tick);
    CHECK((!after_warm.empty() && after_warm.front() < 0.05 && bar.fraction() == 1.0));
    // (a --prepare-shaders run: the warm alone, at 100% when it ends; it left the marker and loads nothing at create calls after)
    reset(false, true);
    run(tick);
    CHECK((after_warm.empty() && bar.fraction() == 1.0 && covered));
    // (one that found the marker there already does not warm, and goes on to the second pass as before)
    reset(true, true);
    run(tick);
    CHECK(!after_warm.empty());
    // (a warm that leaves no marker in a start: RX_VK_LOAD=start's path, with the start's own progress)
    reset(false, false);
    warm_leaves_marker = false, fell_through_total = 0;
    run(start_tick);
    CHECK(fell_through_total == 7);
    // (the second pass's steps: a step for each program given to it, one more for each mesh fallback program)
    struct Record { uint32_t kind; };
    struct Prog { bool fallback = true, failed = false; std::atomic<bool> ready{true}; };
    std::unordered_map<uint64_t, std::vector<Record>> taken = {
        {1, {{4}, {4}, {5}}},   // (three variants on disk, each a fallback: 6)
        {2, {{4}}},             // (one: 2)
        {3, {{4}, {0}}},        // (a fallback and a variant that is not: 3)
    };
    std::unordered_map<uint64_t, std::vector<std::unique_ptr<Prog>>> programs;
    const auto add = [&](uint64_t key, bool fallback, bool failed, bool ready) {
        auto p = std::make_unique<Prog>();
        p->fallback = fallback, p->failed = failed, p->ready = ready;
        programs[key].push_back(std::move(p));
    };
    add(1, true, false, true);    // (key 1's variant in memory already: given with its records, 2)
    add(3, false, false, false);  // (key 3's, not a fallback, not ready: given all the same, 1)
    add(10, true, false, true), add(10, true, false, true);   // (in memory under a key not taken: fallback_loaded, 4)
    add(11, true, false, false);  // (not ready, 0)
    add(12, true, true, true);    // (failed, 0)
    add(13, false, false, true);  // (not a fallback, 0)
    CHECK(start_steps::create_steps(taken, programs) == 6 + 2 + 3 + 2 + 1 + 4);
    CHECK(start_steps::create_steps(std::unordered_map<uint64_t, std::vector<Record>>{}, programs) == 6);   // (nothing taken: keys 1 and 10 in memory, 3 programs)
}

TEST_CASE("Start warms Psycho preparation until a preparation marker covers the notes") {
    for (bool already_covered : {false, true}) {
        CAPTURE(already_covered);
        reset(already_covered, true);   // (even a play marker covering every note cannot stand in for preparation)
        load_at_create = false;
        rgba16f = true;
        run(tick);
        CHECK(warm_calls == 1);
        CHECK(create_calls == 0);
        CHECK((covered && last_done == warm_n && last_total == warm_n && bar.fraction() == 1.0));
    }
    reset(true, true);
    load_at_create = false;
    rgba16f = by_preparation = true;
    run(tick);
    CHECK(warm_calls == 0);
    CHECK(create_calls == 1);

    // (ordinary play and non-Psycho preparation keep Start's own path)
    for (bool preparing : {false, true}) {
        reset(false, preparing);
        load_at_create = false;
        rgba16f = !preparing;
        run(tick);
        CHECK((warm_calls == 0 && create_calls == 0 && last_total == 7));
    }
}

TEST_CASE("the snapshot takes what load_some(..., fallbacks) takes, and precompile_at_create counts what it gives") {
    const std::string cache = read_repo_file("gpu/vk/vk_progcache.cpp");
    src_has_all(src_block(cache, "size_t program_cache_load_some("),
                {"(fallbacks && (it->second[0].kind & 4))", "fallback_loaded::each(programs, given, fn)"});
    src_has_all(src_block(cache, "size_t program_cache_fallback_steps() {"),
                {"if (!kv.second.empty() && (kv.second[0].kind & 4)) taken.emplace(kv.first, kv.second);", "start_steps::create_steps(taken, programs)"});
    src_has_all(repo_block("gpu/vk/vk_draw.cpp", "void precompile_at_create(void (*progress)(size_t done, size_t total)) {"),
                {"}, false, true);", "const size_t total = pass->fallbacks.size() + pass->kept.size();"});
}

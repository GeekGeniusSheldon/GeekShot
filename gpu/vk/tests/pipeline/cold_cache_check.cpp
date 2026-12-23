// The start's check of the driver's shader cache (vk_draw.cpp notes_lost_by_driver and build_graphics' choice of cache,
// cut): asked of our cache, the driver's behind it. An empty scratch cache made AMD's Windows driver and Intel's read "it
// lost them" at every start and run the warm pass again for 70-90 s. And the sample's rules: no compile, a lost sample
// (most of it) runs the warm pass again.
#include "check.h"
#include "std_all.h"
#include <condition_variable>

// (Vulkan's names, as far as the check reads them)
typedef struct VkDevice_T* VkDevice;
typedef struct VkPipelineCache_T* VkPipelineCache;
typedef struct VkPipeline_T* VkPipeline;
#define VK_NULL_HANDLE nullptr
enum VkResult { VK_SUCCESS = 0 };
enum VkStructureType { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO = 16 };
enum VkPrimitiveTopology { VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST = 3 };
struct VkPipelineCacheCreateInfo { VkStructureType sType; const void* pNext = nullptr; unsigned flags = 0; size_t initialDataSize = 0; const void* pInitialData = nullptr; };

namespace stub {
// (the PC: whether the driver's own disk cache holds the noted pipelines, and whether ours (pcache, read from its file)
// answers them itself, as AMD's and Intel's do; on NVIDIA ours refers to the driver's, so it answers nothing alone)
static bool driver_has, ours_answers;
static VkPipelineCache const ours = reinterpret_cast<VkPipelineCache>(0x9c);
static VkPipelineCache pcache = ours;
static int scratch_made, scratch_let_go, made, let_go, asked_compiling;
static std::vector<VkPipelineCache> asked_with;
static std::string logged;
// (the threads the sample was asked on, and each program's: the stand-ins below are called from every one of them)
static std::mutex mu;
static std::map<uint64_t, std::set<std::thread::id>> prog_threads;
static std::map<uint64_t, int> borrow_calls;   // (program -> times borrowed)
static int note_reads, reads_at_first_probe = -1;   // (reads of the sample so far; how many were done when the first ask began)
static std::set<std::thread::id> ask_threads;
// (fork_join's participants (the stand-in below), and the threads that read a note from the file: this one alone)
static unsigned participants, fork_joins;
static std::set<std::thread::id> arrived, note_threads;
static std::condition_variable arrive_cv;
static int64_t stale_at = -1;        // (a note whose file changed since its reference was taken: another key at that place)
static int64_t stale_prog_at = -1;   // (the same, the key kept and another program named)
static unsigned cpus = 4;
static unsigned usable_cpus() { return cpus; }
static void ub_thread_off() {}
// (Windows Intel: one thread in the compiler at a time, IntelDriverGate. A module's compile (the borrow) waits for it; an
// ask without a compile only tries it, and answers "compile required" while another thread holds it: intel_gate_busy)
static bool intel = false;
static std::mutex intel_gate;
static int intel_busy, unflagged;   // (unflagged: an ask made without driver_cache_only, which counts it as built into ours)
static bool intel_gate_on() { return intel; }

struct { struct { bool pipelineCreationCacheControl = true; } vk13; VkDevice device = nullptr; } dev;
thread_local bool driver_cache_only = false;
thread_local VkPipelineCache driver_ask_cache = VK_NULL_HANDLE;

static VkResult vkCreatePipelineCache(VkDevice, const VkPipelineCacheCreateInfo*, const void*, VkPipelineCache* c) {
    scratch_made++;
    *c = reinterpret_cast<VkPipelineCache>(0x5c + scratch_made);
    return VK_SUCCESS;
}
static void vkDestroyPipelineCache(VkDevice, VkPipelineCache c, const void*) { scratch_let_go += c != VK_NULL_HANDLE; }
static void vkDestroyPipeline(VkDevice, VkPipeline, const void*) { std::lock_guard lk(mu); let_go++; }
static void logf(const char* fmt, ...) {
    std::lock_guard lk(mu);
    char buf[512];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    logged = buf;
}

// (300 notes of 24 programs, in runs of the same program as the notes' file has them: a note's place says its program)
constexpr uint64_t kProgs = 24;
struct NoteRef { uint64_t key = 0, prog = 0, variant = 0; int64_t at = 0; };
struct NvnState {};
struct Targets {};
struct PipeNote { uint64_t key = 0, prog = 0; uint32_t variant = 0; NvnState s; uint32_t topo = 3; };
struct Program { uint64_t key = 0; uint32_t variant = 7; };
struct BorrowTplGuard { explicit BorrowTplGuard(Program&) {} ~BorrowTplGuard() {} };
static size_t notes_n = 300;
static uint32_t notes_variant = 7;   // (another than the programs' 7: none of the sample can be asked)
static std::vector<NoteRef> start_note_refs(bool) {
    std::vector<NoteRef> refs(notes_n);
    for (size_t i = 0; i < refs.size(); i++)
        refs[i].key = 1000 + i, refs[i].at = (int64_t)i, refs[i].prog = i * kProgs / refs.size(), refs[i].variant = notes_variant;
    return refs;
}
static std::string pipe_notes_path() {   // (a file that is there: the notes' file is opened and closed. Not __FILE__: ccache's
    return repo_path("gpu/vk/tests/pipeline/cold_cache_check.cpp");   // base_dir makes it relative to the build folder)
}
static bool pipe_note_at(FILE* f, int64_t at, PipeNote* n) {
    if (!f) return false;
    {
        std::lock_guard lk(mu);
        note_threads.insert(std::this_thread::get_id());
        note_reads++;
    }
    n->key = at == stale_at ? 5 : 1000 + (uint64_t)at, n->prog = at == stale_prog_at ? 99 : (uint64_t)at * kProgs / 300;
    n->variant = notes_variant;
    return true;
}
template <class F> static void program_cache_borrow(uint64_t key, F fn) {
    {
        // (each thread's first borrow waits for every participant to have claimed a program: the sample's spread over the
        // threads is then the check's, not the scheduler's. 5 s at most: a participant that never comes fails the counts below)
        std::unique_lock lk(mu);
        prog_threads[key].insert(std::this_thread::get_id());
        borrow_calls[key]++;
        if (arrived.insert(std::this_thread::get_id()).second) arrive_cv.notify_all();
        arrive_cv.wait_for(lk, std::chrono::seconds(5), [] { return arrived.size() >= participants; });
    }
    if (intel) {   // (its modules made, in Intel's compiler)
        std::lock_guard g(intel_gate);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    Program p;
    p.key = key;
    fn(p);
}
static void ensure_layout(Program&) {}
static Targets note_targets(const PipeNote&) { return {}; }
static VkPrimitiveTopology pipeline_topology(Program&, VkPrimitiveTopology t) { return t; }

// (build_graphics: its choice of cache, cut from the source, for a whole pipeline (part -1) built in no other way; asked with
// the cold flag (FAIL_ON_PIPELINE_COMPILE_REQUIRED) the driver answers from its own disk cache, or from the cache it is
// handed when that one holds the pipeline itself)
static VkPipeline build_graphics(Program&, const NvnState&, Targets, VkPrimitiveTopology, int part, bool* cold) {
    const bool quick_build = false, lib_cached = false;
    #include "cut/cold_check_cache.inc"
    ;
    std::unique_lock<std::mutex> gate;
    if (intel) {
        gate = std::unique_lock<std::mutex>(intel_gate, std::try_to_lock);
        if (!gate.owns_lock()) {
            std::lock_guard lk(mu);
            intel_busy++;
            if (cold) *cold = true;
            return VK_NULL_HANDLE;
        }
    }
    {
        std::lock_guard lk(mu);
        if (reads_at_first_probe < 0) reads_at_first_probe = note_reads;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));   // (an ask's time in the driver: the other threads take the rest)
    std::lock_guard lk(mu);
    ask_threads.insert(std::this_thread::get_id());
    unflagged += !driver_cache_only;
    asked_with.push_back(cache);
    if (!cold) asked_compiling++;
    if (driver_has || (cache && cache == pcache && ours_answers)) return made++, reinterpret_cast<VkPipeline>(0x1000 + made);
    if (cold) *cold = true;
    return VK_NULL_HANDLE;
}

}  // namespace stub
namespace mkwvk::cxx_escape {
// (fork_join's stand-in: part(0) on this thread, part(1) .. part(n - 1) on threads of their own, all joined before it returns;
// its n counted as the participants)
template <class F> void fork_join(const char*, unsigned n, F&& part, void (*start)() = nullptr) {
    {
        std::lock_guard lk(stub::mu);
        stub::participants = n, stub::fork_joins++, stub::arrived.clear();
    }
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < n; t++)
        pool.emplace_back([&part, start, t] {
            if (start) start();
            part(t);
        });
    part(0u);
    for (std::thread& t : pool) t.join();
}
}  // namespace mkwvk::cxx_escape
namespace stub {
#include "cut/notes_lost_by_driver.inc"
}  // namespace stub
using namespace stub;

static bool ask(bool driver, bool ours_holds, bool prepared = false) {
    driver_has = driver, ours_answers = ours_holds;
    asked_with.clear(), logged.clear(), prog_threads.clear(), ask_threads.clear();
    borrow_calls.clear(), note_reads = 0, reads_at_first_probe = -1;
    scratch_made = scratch_let_go = made = let_go = asked_compiling = 0;
    note_threads.clear(), fork_joins = 0;
    const bool lost = notes_lost_by_driver(prepared);
    // (the whole sample asked, whatever thread asked it; a stale note not)
    CHECK((asked_with.size() == (stale_at < 0 && stale_prog_at < 0 ? 48u : 47u)));
    // (on as many threads as the CPUs allow, 8 at most (the 24 programs are more), each one asking; each program's notes on
    // one, under one borrow: AMD's gate, driver_faults.h)
    const unsigned want = intel ? 1u : std::min(cpus, 8u);
    CHECK((fork_joins == 1 && participants == want));
    CHECK((ask_threads.size() == want));
    for (const auto& [prog, threads] : prog_threads) CHECK((threads.size() == 1));
    // (one borrow per sampled program, however many of its notes: a worker reopening the program per note fails here)
    CHECK((borrow_calls.size() == prog_threads.size()));
    for (const auto& [prog, calls] : borrow_calls) CHECK((calls == 1));
    // (the notes read from the file on this thread alone, before any ask: a helper never opens it again)
    CHECK((note_threads.size() == 1 && *note_threads.begin() == std::this_thread::get_id()));
    // (and every read of the sample done when the first ask began: the caller does not read on while workers probe)
    CHECK((note_reads == 48 && reads_at_first_probe == 48));
    CHECK((asked_compiling == 0));                                       // (the cold flag on every ask: nothing compiled)
    CHECK((unflagged == 0));                                             // (each thread asks as the check, not as a build)
    CHECK((!driver_cache_only && driver_ask_cache == VK_NULL_HANDLE));   // (the thread's asking put back)
    CHECK((scratch_made == scratch_let_go));                             // (any cache it made, let go)
    CHECK((made == let_go));                                             // (every pipeline it got, let go)
    CHECK((logged.find("noted pipelines asked") != std::string::npos));
    return lost;
}

TEST_CASE("the cold check asks the cache the load at create is made from: ours, with the driver's own behind it") {
    // (AMD's Windows driver: its own cache answers none of them, ours holds every one: nothing lost, nothing built again.
    // On main the sample was asked of an empty scratch cache: "0 of 48 ... it lost them", and the warm pass at every start)
    CHECK((!ask(false, true)));
    CHECK((logged.find("lost them") == std::string::npos));
    size_t asked_ours = 0;
    for (VkPipelineCache c : asked_with) asked_ours += c == ours;
    CHECK((asked_ours == asked_with.size()));   // (each ask handed our cache)
    // (NVIDIA with its cache emptied (a driver update, or evicted): ours refers to it and answers nothing: lost, as before)
    CHECK((ask(false, false)));
    CHECK((logged.find("lost them") != std::string::npos));
    // (the driver's own cache warm: not lost, as before)
    CHECK((!ask(true, false)));
    CHECK((!ask(true, true)));
    // (no pipeline cache of ours made at this start: the driver alone answers)
    pcache = VK_NULL_HANDLE;
    CHECK((ask(false, true)));
    CHECK((!ask(true, true)));
    pcache = ours;
    // (16 CPUs: 8 threads, no more)
    cpus = 16;
    CHECK((!ask(false, true)));
    cpus = 4;
    // (the notes' file changed since the references were taken (another profile's builder sharing the cache): a note that is
    // not the one its reference names is left out, not asked as another program's)
    stale_at = 0;
    CHECK((!ask(false, true)));
    stale_at = -1;
    stale_prog_at = 0;
    CHECK((!ask(false, true)));
    CHECK((prog_threads.count(99) == 0));   // (not asked as the program it now names)
    stale_prog_at = -1;
    // (Windows Intel with its compiler gate on: on one thread, as before. Asked on several, an ask met the gate held by
    // another thread's module compile, counted cold: "it lost them" and the 70-90 s warm pass again at a start that lost none)
    intel = true, intel_busy = 0;
    CHECK((!ask(false, true)));
    CHECK((intel_busy == 0 && asked_with.size() == 48 && ask_threads.size() == 1));
    intel = false;
    // (one CPU: one thread, the same answers)
    cpus = 1;
    CHECK((!ask(false, true)));
    CHECK((asked_with.size() == 48 && ask_threads.size() == 1));
    cpus = 4;
    // (a preparation's marker judged by an asked sample as a play process's is)
    CHECK((!ask(true, false, true)));
    CHECK((ask(false, false, true)));
}

TEST_CASE("a sample that cannot be asked: a play process's marker trusted, a preparation's built again") {
    const auto unasked = [](bool prepared) {
        logged.clear(), asked_with.clear();
        driver_has = true, ours_answers = true;
        const bool lost = notes_lost_by_driver(prepared);
        CHECK((!driver_cache_only && driver_ask_cache == VK_NULL_HANDLE));
        CHECK((asked_compiling == 0));
        return lost;
    };
    // (no pipelineCreationCacheControl: nothing asked at all)
    dev.vk13.pipelineCreationCacheControl = false;
    CHECK((!unasked(false) && asked_with.empty()));
    CHECK((unasked(true) && asked_with.empty() && logged.find("the shader preparation's") != std::string::npos));
    dev.vk13.pipelineCreationCacheControl = true;
    // (fewer notes than the sample)
    notes_n = 47;
    CHECK((!unasked(false) && unasked(true)));
    notes_n = 300;
    // (a sample of which none could be asked: no program variant of the notes')
    notes_variant = 8;
    CHECK((!unasked(false)));
    CHECK((logged.find("noted pipelines asked") != std::string::npos && logged.find("built again") == std::string::npos));
    CHECK((unasked(true) && logged.find("too few to judge the shader preparation's marker") != std::string::npos));
    notes_variant = 7;
}

#include "source_text.h"

TEST_CASE("a lost sample is asked of our cache without a compile, and runs the warm pass again") {
    // (#702: the driver's cache emptied by an update, each listed pipeline compiled in play with its draws left out)
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string check = src_block(draw, "bool notes_lost_by_driver(bool prepared)");
    CHECK(src_has(check, "pipelineCreationCacheControl"));
    const std::string ask = "driver_cache_only = true, driver_ask_cache = pcache;";
    CHECK(src_has(check, "&cold);"));
    CHECK(src_at(check, ask) < src_at(check, "build_graphics("));
    // (put back by a guard however the function ends, a throw included; the notes' file owned from its open, let go however
    // it ends too)
    const size_t g0 = src_at(check, "struct Restore");
    const std::string guard = check.substr(g0, src_at(check, "} restore;") - g0);
    for (const char* part : {"~Restore()", "driver_cache_only = false, driver_ask_cache = VK_NULL_HANDLE;"}) {
        CAPTURE(part);
        CHECK(src_has(guard, part));
    }
    CHECK(src_at(check, "} restore;") < src_at(check, ask));
    CHECK(src_has(check, "const std::unique_ptr<FILE, int (*)(FILE*)> f(fopen(pipe_notes_path().c_str(), \"rb\"), fclose);"));
    CHECK((check.find("fopen(", check.find("fopen(") + 1) == std::string::npos));   // (opened once, by its owner)
    CHECK_MESSAGE((src_has(check, "const bool few = n_asked < kSample / 3;") &&
                   src_has(check, "const bool lost = few ? prepared : cold_n * 2 > n_asked;")),
                  "lost means most of an asked sample (too few asked: a preparation's marker only)");
    const std::string run = src_block(draw, "void precompile_run(void (*progress)(size_t done, size_t total))");
    const size_t at = src_at(run, "notes_lost_by_driver(precompile_marker_by_preparation())");
    REQUIRE(at != std::string::npos);
    const size_t if_at = run.rfind("if (", at);
    CHECK(src_has(run.substr(if_at, at - if_at), "!env_on(\"LONGSHOT_PREPARE_ONLY\")"));
    CHECK(at < src_at(run, "const bool warms = !precompile_covers_notes() || (prepare_rgba16f && !precompile_marker_by_preparation());"));
    CHECK(src_has(run, "if (warms) precompile_warm("));
    CHECK(src_has(run.substr(at, 120), "remove(precompile_built_path().c_str());"));
}

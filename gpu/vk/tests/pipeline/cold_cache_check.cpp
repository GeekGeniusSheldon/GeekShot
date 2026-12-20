// The start's check of the driver's shader cache (vk_draw.cpp notes_lost_by_driver and build_graphics' choice of cache,
// cut): asked of our cache, the driver's behind it. An empty scratch cache made AMD's Windows driver and Intel's read "it
// lost them" at every start and run the warm pass again for 70-90 s. And the sample's rules: no compile, a lost sample
// (most of it) runs the warm pass again.
#include "check.h"
#include "std_all.h"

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

struct { struct { bool pipelineCreationCacheControl = true; } vk13; VkDevice device = nullptr; } dev;
thread_local bool driver_cache_only = false;
thread_local VkPipelineCache driver_ask_cache = VK_NULL_HANDLE;

static VkResult vkCreatePipelineCache(VkDevice, const VkPipelineCacheCreateInfo*, const void*, VkPipelineCache* c) {
    scratch_made++;
    *c = reinterpret_cast<VkPipelineCache>(0x5c + scratch_made);
    return VK_SUCCESS;
}
static void vkDestroyPipelineCache(VkDevice, VkPipelineCache c, const void*) { scratch_let_go += c != VK_NULL_HANDLE; }
static void vkDestroyPipeline(VkDevice, VkPipeline, const void*) { let_go++; }
static void logf(const char* fmt, ...) {
    char buf[512];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    logged = buf;
}

struct NoteRef { uint64_t at; };
struct NvnState {};
struct Targets {};
struct PipeNote { uint64_t prog = 0; uint32_t variant = 0; NvnState s; uint32_t topo = 3; };
struct Program { uint32_t variant = 7; };
struct BorrowTplGuard { explicit BorrowTplGuard(Program&) {} ~BorrowTplGuard() {} };
static size_t notes_n = 300;
static uint32_t notes_variant = 7;   // (another than the programs' 7: none of the sample can be asked)
static std::vector<NoteRef> start_note_refs(bool) { return std::vector<NoteRef>(notes_n, NoteRef{0}); }
static std::string pipe_notes_path() {   // (a file that is there: the notes' file is opened and closed. Not __FILE__: ccache's
    return repo_path("gpu/vk/tests/pipeline/cold_cache_check.cpp");   // base_dir makes it relative to the build folder)
}
static bool pipe_note_at(FILE*, uint64_t, PipeNote* n) { n->prog = 1, n->variant = notes_variant; return true; }
template <class F> static void program_cache_borrow(uint64_t, F fn) { Program p; fn(p); }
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
    asked_with.push_back(cache);
    if (!cold) asked_compiling++;
    if (driver_has || (cache && cache == pcache && ours_answers)) return made++, reinterpret_cast<VkPipeline>(0x1000 + made);
    if (cold) *cold = true;
    return VK_NULL_HANDLE;
}

#include "cut/notes_lost_by_driver.inc"
}  // namespace stub
using namespace stub;

static bool ask(bool driver, bool ours_holds, bool prepared = false) {
    driver_has = driver, ours_answers = ours_holds;
    asked_with.clear(), logged.clear();
    scratch_made = scratch_let_go = made = let_go = asked_compiling = 0;
    const bool lost = notes_lost_by_driver(prepared);
    CHECK((!asked_with.empty()));
    CHECK((asked_compiling == 0));                                       // (the cold flag on every ask: nothing compiled)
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
    // (put back by a guard however the function ends, a throw included: the file let go with it)
    const size_t g0 = src_at(check, "struct Restore");
    const std::string guard = check.substr(g0, src_at(check, "} restore{f};") - g0);
    for (const char* part : {"~Restore()", "driver_cache_only = false, driver_ask_cache = VK_NULL_HANDLE;", "fclose(f);"}) {
        CAPTURE(part);
        CHECK(src_has(guard, part));
    }
    CHECK(src_at(check, "} restore{f};") < src_at(check, ask));
    CHECK_MESSAGE((src_has(check, "const bool few = asked < kSample / 3;") &&
                   src_has(check, "const bool lost = few ? prepared : cold_n * 2 > asked;")),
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

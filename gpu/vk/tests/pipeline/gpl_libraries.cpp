// A stage library the driver has not compiled is not compiled in the draw, is handed to a worker once, and one that fails
// is not asked for again (vk_draw.cpp gpl_part, gpl_build_cold over a stand-in driver; GPL_OFF: no pipelineCreationCacheControl,
// compiled in the draw as before). And the libraries go into Longshot's own pipeline cache, a warm pass counting once saved.
#include "check.h"
#include "source_text.h"
#include "std_all.h"
using VkPipeline = uint64_t;
using VkPrimitiveTopology = int;
#define VK_NULL_HANDLE 0
struct Program { uint64_t key; };
struct NvnState {};
struct Targets {};
struct { int device; struct { bool pipelineCreationCacheControl; } vk13; } dev;
std::atomic<int64_t> st_lib_hits, st_lib_cold, st_lib_built, st_lib_build_us;
inline uint64_t mix(uint64_t a, uint64_t b) { return (a * 1000003 + b + 1) * 0x9E3779B97F4A7C15ull; }
inline void logf(const char*, ...) {}
int destroyed, compiles_in_draw, compiles;
bool in_draw, driver_keeps;   // (driver_keeps: what it compiles it has from then on)
std::set<uint64_t> driver_has, driver_cannot;   // (by program key: compiled already; never made)
inline void vkDestroyPipeline(int, VkPipeline, void*) { destroyed++; }
VkPipeline build_graphics(const Program& p, const NvnState&, const Targets&, VkPrimitiveTopology, int part, bool* cold = nullptr) {
    if (driver_cannot.count(p.key)) return VK_NULL_HANDLE;
    if (part == 0 || part == 3 || driver_has.count(p.key)) return 1000 + p.key * 4 + part;
    if (cold) return *cold = true, VK_NULL_HANDLE;
    compiles++, compiles_in_draw += in_draw;
    if (driver_keeps) driver_has.insert(p.key);
    return 1000 + p.key * 4 + part;
}
#ifdef GPL_OFF
#include "cut/gpl_cold_off.inc"
#else
#include "cut/gpl_cold.inc"
#endif
#define NEED(...) do { CHECK((__VA_ARGS__)); if (!(__VA_ARGS__)) return 1; } while (0)
int run(bool feature) {
    dev.vk13.pipelineCreationCacheControl = feature;
    NvnState s;
    Targets at;
    const Program warm{1}, cold{2}, broken{3};
    driver_has = {1}, driver_cannot = {3};
    in_draw = true;
    uint64_t k = 0;
    // (the driver has it: made in the draw, and the same one after)
    const VkPipeline w = gpl_part(warm, s, at, 0, 1, 11, &k);
    NEED(w && !k && gpl_part(warm, s, at, 0, 1, 11, &k) == w && !k);
    // (the parts without shaders are made in the draw whatever the driver has)
    NEED(gpl_part(cold, s, at, 0, 0, 20, nullptr) && gpl_part(cold, s, at, 0, 3, 23, nullptr));
    if (!feature) {   // (no pipelineCreationCacheControl: compiled in the draw, as before)
        NEED(gpl_part(cold, s, at, 0, 1, 21, &k) && !k && compiles_in_draw == 1);
        NEED(!gpl_part(broken, s, at, 0, 2, 32, &k) && !k);
        return 0;
    }
    // (cold: nothing in the draw, its key given once for a worker, and not asked of the driver again while it is not there)
    NEED(!gpl_part(cold, s, at, 0, 1, 21, &k) && k && st_lib_cold == 1 && st_lib_hits == 1);
    const uint64_t queued = k;
    k = 0;
    NEED(!gpl_part(cold, s, at, 0, 1, 21, &k) && !k && st_lib_cold == 1);
    in_draw = false;
    gpl_build_cold(cold, s, at, 0, 1, queued);
    in_draw = true;
    NEED(gpl_part(cold, s, at, 0, 1, 21, &k) && !k && compiles == 1 && compiles_in_draw == 0 && st_lib_built == 1);
    // (one the driver cannot make: not cold, not queued, and not tried again)
    NEED(!gpl_part(broken, s, at, 0, 2, 32, &k) && !k);
    driver_cannot.clear();
    NEED(!gpl_part(broken, s, at, 0, 2, 32, &k) && !k && st_lib_cold == 1);
    // (a cold one the worker cannot make: stays missing, and is not given to a worker a second time)
    const Program late{4};
    NEED(!gpl_part(late, s, at, 0, 2, 42, &k) && k);
    const uint64_t queued2 = k;
    k = 0;
    driver_cannot = {4};
    in_draw = false;
    gpl_build_cold(late, s, at, 0, 2, queued2);
    in_draw = true;
    driver_cannot.clear();
    NEED(!gpl_part(late, s, at, 0, 2, 42, &k) && !k && st_lib_cold == 2 && compiles_in_draw == 0 && !destroyed);
    NEED(st_lib_built == 1);   // (the one a worker made, not the one it could not)
    // (cold, and no one to tell: nothing in the draw, and no crash)
    const Program quiet{8};
    NEED(!gpl_part(quiet, s, at, 0, 1, 81, nullptr) && st_lib_cold == 3 && compiles_in_draw == 0);
    return 0;
}
TEST_CASE("a cold library is left to a worker, built once at most") {
#ifdef GPL_OFF
    CHECK(run(false) == 0);
#else
    CHECK(run(true) == 0);
#endif
}

#ifndef GPL_OFF
static std::string fn(const std::string& text, const std::string& start) {   // (from start to the function's closing line)
    const size_t a = src_at(text, start);
    return text.substr(a, text.find("\n}\n", a) - a);
}

TEST_CASE("the wiring: the flag only with the feature, the cold jobs after the pipeline is ready, the counts") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK(src_has(fn(draw, "bool gpl_ask_only() {"), "dev.vk13.pipelineCreationCacheControl"));
    const std::string build = fn(draw, "VkPipeline build_graphics(const Program& p, const NvnState& s, const Targets& at, "
                                       "VkPrimitiveTopology topo, int part, bool* cold) {");
    CHECK(src_has(build, "if (cold) ci.flags |= VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;"));
    CHECK(src_has(build, "if (cold && r == VK_PIPELINE_COMPILE_REQUIRED) return *cold = true, VK_NULL_HANDLE;"));
    const size_t j = src_at(draw, "    auto build = [job] {\n        // (over a linked one");
    const std::string job = draw.substr(j, src_at(draw, "    auto failed = [job]() noexcept {", j) - j);
    CHECK(src_at(job, "job->e->ready.store(true") < src_at(job, "gpl_build_cold("));
    const std::string cold = fn(draw, "void gpl_build_cold(");
    CHECK(src_has(cold, "st_lib_built++"));
    CHECK(src_at(cold, "st_lib_build_us +=") < src_at(cold, "if (!made)"));
    // (the stage libraries kept in the pipeline cache: test_gpl_library_cache)
    for (const char* line : {"const bool lib_cached = (part == 1 || part == 2) && gpl_libs_cached();",
                             "const VkPipelineCache cache = quick_build ? VK_NULL_HANDLE\n"
                             "                                  : lib_cached || (part < 0 && !driver_cache_only) ? pcache : driver_ask_cache;",
                             "VkResult r = graphics_with(cache, &ci, &pl);", "pcache_built_since_save += lib_cached && !cold;",
                             "pcache_built_since_save += !driver_cache_only && !quick_build;"})
        CHECK_MESSAGE(src_has(build, line), line);
    const std::string warm = fn(draw, "bool warm_libraries(");
    CHECK(src_at(warm, "pcache_init();") < src_at(warm, "thread_stack::thread"));
    const size_t saved = src_at(warm, "const bool saved = pcache_saved_now();");
    CHECK(src_at(warm, "if (!saved) return false;", saved) < src_at(warm, "return true;", saved));
    const std::string prep = fn(draw, "bool prepare_run(");
    for (size_t at = prep.find("if (!warm_libraries(progress)) {"); at != std::string::npos; at = prep.find("if (!warm_libraries(progress)) {", at + 1))
        CHECK(src_at(prep, "return false;", at) < src_at(prep, "prepared_for.warmed = warmed;", at));
    CHECK(!src_has(draw, "kWarmRecipe = 1;"));
    CHECK(src_has(fn(draw, "uint64_t warmed_stamp("), "gpl_libs_cached() ? 1u : 3u"));
}
#endif

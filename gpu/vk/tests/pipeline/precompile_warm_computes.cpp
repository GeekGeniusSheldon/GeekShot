// Which compute programs the start's warm builds (vk_draw.cpp precompile_warm, cut; RX_VK_LOAD=create): the plan's where it names
// some, every kept one where it does not (#1344: 4,059 on an Iris Xe, Linux killed the game for memory); and its .built marker.
#include "check.h"
#include "std_all.h"
#include "gpu/vk/pcache_stamp.h"
#include "gpu/vk/warm_bounded.h"

namespace mkwvk {
#include "cut/computes_mix.inc"
}
using mkwvk::mix;
#include "cut/computes_plan_struct.inc"
;
static ComputePlan plan_now;
const ComputePlan& compute_warm_plan() { return plan_now; }
static bool preparing = false;
static uint64_t program_cache_stamp() { return 42; }
static bool pipelines_stamp_ok(uint64_t stamp) { return stamp == 42; }
static std::string built_path;
static std::string precompile_built_path() { return built_path; }
static bool env_on(const char* name) { return preparing && std::string_view(name) == "LONGSHOT_PREPARE_ONLY"; }
#include "cut/warm_built.inc"
std::vector<uint64_t> program_cache_compute_keys() { return {11, 22, 33, 44}; }


static constexpr int VK_DRIVER_ID_AMD_PROPRIETARY = 1;
static struct {
    int driver_id = 0;
    bool mesh_fallback = false, task_mesh_fallback = false, mesh_only_fallback = false, mesh_fallback_forced = false;
    int device = 1;
#include "cut/mesh_uses_fallback.inc"
} dev;
struct Record { unsigned kind; };
static std::mutex disk_mu;
static bool disk_on = true;
static void disk_init() {}
static const std::map<uint64_t, std::vector<Record>> disk_records{{11, {{1}}}, {54, {{4}}}, {55, {{4}}}, {66, {}}};
static const std::map<uint64_t, std::vector<Record>> disk_taken{{55, {{4}}}, {77, {{4}}}};
#include "cut/warm_fallback_keys.inc"

using VkPipeline = int;
struct Program {
    bool fallback = true, failed = false, layout = false;
    std::vector<VkPipeline> fallback_compute;
};
static bool prepare_stopped() { return false; }
static void ensure_layout(Program& p) { p.layout = true; }
static bool fallback_compute_pipelines(Program& p) {
    CHECK(p.layout);
    p.fallback_compute = {1, 0, 2};
    return true;
}
static std::vector<int> released;
static void vkDestroyPipeline(int, VkPipeline pipeline, void*) { released.push_back(pipeline); }

TEST_CASE("the fallback suffix builds and releases the stages it creates") {
    Program p;
    released.clear();
    int mesh_failed = 0, mesh_stages = 0;
    const auto warm = [&](size_t i, size_t ordinary) {
#include "cut/warm_fallback_stage.inc"
    };
    warm(0, 1);
    CHECK_FALSE(p.layout);
    warm(1, 1);
    CHECK(mesh_failed == 0);
    CHECK(mesh_stages == 2);
    CHECK((released == std::vector<int>{1, 2}));
    CHECK(p.fallback_compute.empty());
}

std::vector<uint64_t> warm_keys() {
#include "cut/warm_pick.inc"
    return computes;
}

static bool is(const std::vector<uint64_t>& got, std::vector<uint64_t> want) {
    std::vector<uint64_t> g = got;
    std::sort(g.begin(), g.end());
    std::sort(want.begin(), want.end());
    return g == want;
}

TEST_CASE("the warm's compute programs and its marker") {
    plan_now = {};
    plan_now.keys = {22};
    dev = {VK_DRIVER_ID_AMD_PROPRIETARY, true};
    preparing = false;
    CHECK(is(warm_keys(), {22}));
    preparing = true;
    // The loop dispatches by index. Ordinary programs have to precede the fallback suffix.
    const std::vector<uint64_t> expected{22, 54, 55, 77};   // disk only, both lists, borrowed only
    CHECK(warm_keys() == expected);
    dev = {VK_DRIVER_ID_AMD_PROPRIETARY, false, true, true};   // Automatic on Windows RDNA2
    CHECK(warm_keys() == expected);
    dev.mesh_only_fallback = false;   // Task shaders alone still use compute.
    CHECK(warm_keys() == expected);
    plan_now.learned_only = true;
    CHECK(is(warm_keys(), {22}));
    plan_now.learned_only = false;
    plan_now.none = true;
    CHECK(warm_keys().empty());
    plan_now.none = false;
    dev = {VK_DRIVER_ID_AMD_PROPRIETARY, false};
    CHECK(is(warm_keys(), {22}));
    dev = {0, true};
    CHECK(is(warm_keys(), {22}));
    preparing = false;

    TempDir tmp;
    built_path = tmp / "notes.built";
    plan_now = {};
    plan_now.all = true;
    plan_now.keys = {22};
    CHECK_MESSAGE(is(warm_keys(), {11, 22, 33, 44}), "no switch and no default: not every kept compute program (as before)");

    plan_now = {};
    plan_now.keys = {22, 44, 99};
    CHECK_MESSAGE(is(warm_keys(), {22, 44}),
          "listed (Mesa's Intel driver): not the plan's programs alone (#1344: every kept one, 4,059 on an Iris Xe)");

    plan_now = {};
    plan_now.all = true;   // ("listed" with nothing listed, or "all")
    CHECK_MESSAGE(is(warm_keys(), {11, 22, 33, 44}), "a plan of every program: not every kept one");

    plan_now = {};
    plan_now.none = true;
    plan_now.keys = {22};
    CHECK_MESSAGE(warm_keys().empty(), "none: some compute programs warmed");

    plan_now = {};
    plan_now.keys = {22, 44};
    precompile_built_write(3, plan_now.coverage());
    preparing = true;
    CHECK_MESSAGE(precompile_covers_notes(), "same listed set misses its marker");
    plan_now.keys.insert(99);
    CHECK_MESSAGE(!precompile_covers_notes(), "new listed compute reused the smaller warm");
    plan_now.all = true;
    CHECK_MESSAGE(!precompile_covers_notes(), "All reused the Most warm");
    preparing = false;
    precompile_built_write(3, plan_now.coverage());
    preparing = true;
    plan_now.all = false;
    CHECK_MESSAGE(precompile_covers_notes(), "Most missed the full warm");

    FILE* f = std::fopen(precompile_built_path().c_str(), "wb");
    const uint64_t legacy[2] = {42, 3};
    std::fwrite(legacy, sizeof legacy, 1, f);
    std::fclose(f);
    CHECK_MESSAGE(!precompile_covers_notes(), "Builder trusted legacy compute coverage");
    preparing = false;
    CHECK_MESSAGE(precompile_covers_notes(), "ordinary start discarded its legacy marker");

}

TEST_CASE("a --prepare-shaders run leaves the marker from its warm alone") {
    TempDir tmp;
    built_path = tmp / pcache_stamp::kBuiltFile;   // (its name: pcache_stamp.h finished_for reads it by it)
    plan_now = {};
    plan_now.keys = {22};
    const auto there = [] { return std::filesystem::exists(built_path); };
    preparing = true;
    precompile_built_write(3, plan_now.coverage());
    CHECK_MESSAGE(!there(), "the preparation left the marker by another writer than its warm (the give-up, RX_VK_LOAD=start's)");
    precompile_built_write(3, plan_now.coverage(), true);
    CHECK_MESSAGE((there() && precompile_covers_notes()), "the preparation's warm left no marker that covers its notes");
    const auto words = [] {
        std::vector<uint64_t> w(8);
        FILE* f = std::fopen(precompile_built_path().c_str(), "rb");
        w.resize(f ? std::fread(w.data(), sizeof(uint64_t), w.size(), f) : 0);
        if (f) std::fclose(f);
        return w;
    };
    // (its whole record at once, told as a preparation's; and what a build before it reads there: its stamp, the whole word)
    std::vector<uint64_t> w = words();
    CHECK_MESSAGE(warm_bounded::by_preparation(w.data(), w.size(), pcache_stamp::kBuiltWhole), "not a preparation's record");
    CHECK((w.size() == 5 && w[0] == 42 && w[1] == 3 && w[2] == plan_now.coverage()));
    CHECK(pcache_stamp::finished_for(tmp.path.string() + "/", 42));
    CHECK_MESSAGE(!std::filesystem::exists(built_path + ".part"), "the record's part left behind");
    // (a play process's warm after it rewrites it as its own: three words, then the whole word)
    preparing = false;
    precompile_built_write(3, plan_now.coverage());
    w = words();
    CHECK((w.size() == 3 && !warm_bounded::by_preparation(w.data(), w.size(), pcache_stamp::kBuiltWhole)));
    std::filesystem::remove(built_path);
    precompile_built_write(3, plan_now.coverage());
    CHECK_MESSAGE((there() && precompile_covers_notes()), "a play process left no marker");
}

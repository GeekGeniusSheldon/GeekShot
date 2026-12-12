// Which compute programs the start's warm builds (vk_draw.cpp precompile_warm, cut; RX_VK_LOAD=create): the plan's where it names
// some, every kept one where it does not (#1344: 4,059 on an Iris Xe, Linux killed the game for memory); and its .built marker.
#include "check.h"
#include "std_all.h"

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
static bool env_on(const char*) { return preparing; }
#include "cut/warm_built.inc"
std::vector<uint64_t> program_cache_compute_keys() { return {11, 22, 33, 44}; }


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

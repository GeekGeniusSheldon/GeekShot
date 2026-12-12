// The pipeline state list's compute records (vk_draw.cpp StateRec2 kCompute, cut): each program's first dispatch writes it
// once; the readers keep pipelines and programs apart; computes_plan keeps ready the shipped and learned programs; the
// precompile's compute arm asks the caches first. (scripts/pipeline_states.py's side: tests/py/test_pipeline_state_computes.py)

#include "std_all.h"
#include <cstddef>
#include <filesystem>
#include <iterator>
#include "check.h"
#include "source_text.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/render/nvn_api.h"
#include "settings_stand_in.h"
#include <type_traits>
constexpr uint32_t VK_PRIMITIVE_TOPOLOGY_PATCH_LIST = 10;   // (vulkan_core.h)
enum VkFormat : uint32_t { VK_FORMAT_UNDEFINED = 0 };
typedef uint32_t VkFormatFeatureFlags;
constexpr uint32_t VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT = 0x80, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT = 0x200;
struct VkFormatProperties { uint32_t linearTilingFeatures, optimalTilingFeatures, bufferFeatures; };
constexpr int VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA = 6;
struct { void* physical = (void*)1; int driver_id = 0; } dev;
static bool all_mode = false;
static bool compile_level_all() { return all_mode; }
static const char* override_computes = nullptr;
static const char* fixture_getenv(const char*) { return override_computes; }
static void vkGetPhysicalDeviceFormatProperties(void*, VkFormat, VkFormatProperties* p) {
    p->optimalTilingFeatures = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
}
static bool is_depth_format(VkFormat) { return true; }
static std::string folder;
static std::string state_list_path(const char* name) { return folder + "/" + name; }
static std::string computes_path() { return folder + "/longshot_computes.bin"; }
static bool no_state_list = false;
static bool fixture_env_on(const char* name) { return !std::strcmp(name, "RX_VK_NO_STATE_LIST") && no_state_list; }
static void logf(const char*, ...) {}
#include "cut/state_targets_ok.inc"
#include "cut/computes_read.inc"
#include "cut/state_recs.inc"
#include "cut/computes_hash.inc"

static bool state_v1_portable(StateRec&) { return true; }
static bool state_v2_resolve(const StateRec2& v, StateRec& r) {
    r = StateRec{};
    std::memcpy(r.code, v.code, sizeof r.code);
    return true;
}
#include "cut/state_list_read.inc"
#include "cut/computes_lists.inc"
namespace mkwvk {
#include "cut/computes_mix.inc"
}
using mkwvk::mix;
#include "cut/computes_plan_struct.inc"
;
#include "cut/computes_plan.inc"
std::mutex state_mu;
FILE* state_file = nullptr;
std::unordered_set<uint64_t> state_seen;
#include "cut/computes_record.inc"

static void put(const char* name, const char magic[8], uint32_t size, const std::vector<StateRec2>& recs, size_t tail = 0) {
    FILE* f = std::fopen(state_list_path(name).c_str(), "wb");
    CHECK(f);
    std::fwrite(magic, 8, 1, f), std::fwrite(&size, 4, 1, f);
    for (const StateRec2& r : recs) std::fwrite(&r, sizeof r, 1, f);
    if (tail) { StateRec2 r{}; r.kind = StateRec2::kCompute, r.code[0] = 0x7A11; std::fwrite(&r, tail, 1, f); }
    std::fclose(f);
}
static void put2(const char* name, const std::vector<StateRec2>& recs, size_t tail = 0) { put(name, kStateMagic2, sizeof(StateRec2), recs, tail); }
static void learned(const std::vector<uint64_t>& keys, const char* magic = kComputesMagic) {
    FILE* f = std::fopen(computes_path().c_str(), "wb");
    CHECK(f);
    std::fwrite(magic, 1, 8, f);
    for (const uint64_t k : keys) std::fwrite(&k, 8, 1, f);
    std::fclose(f);
}
static void write_tool_list() {   // (as scripts/pipeline_states.py writes one: a pipeline 5/6, then the program K2)
    StateRec2 g{};
    g.code[0] = 5, g.code[1] = 6, g.topo = 3, g.n = 1, g.samples = 1;
    StateRec2 c{};
    c.code[0] = 0xAAAABBBBCCCCDDDDull, c.kind = StateRec2::kCompute;
    put2("tool_wrote.bin", {g, c});
}
static void gone(const char* name) { std::remove(state_list_path(name).c_str()); }
static StateRec2 compute(uint64_t key) { StateRec2 r{}; r.code[0] = key, r.kind = StateRec2::kCompute; return r; }
static StateRec2 pipeline(uint64_t vs) { StateRec2 r{}; r.code[0] = vs, r.samples = 1, r.n = 1, r.topo = 3; return r; }
static size_t file_size(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return 0;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fclose(f);
    return (size_t)n;
}
using Keys = std::unordered_set<uint64_t>;
TEST_CASE("compute records: written once, read apart from the pipelines; the plan of shipped, own and learned") {
    TempDir tmp;
    folder = tmp.path.string();
    write_tool_list();
    CHECK(!std::strcmp(precompile_computes_which(), "listed"));
    all_mode = true;
    CHECK(precompile_computes_which() == nullptr);
    dev.driver_id = VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA;
    CHECK(!std::strcmp(precompile_computes_which(), "listed"));
    override_computes = "all", all_mode = false;
    CHECK(!std::strcmp(precompile_computes_which(), "all"));
    const uint64_t K1 = 0x1111222233334444ull, K2 = 0xAAAABBBBCCCCDDDDull, K3 = 0x0123456789ABCDEFull;
    const char* own = "longshot_pipeline_states.bin";
    const char* shipped = "longshot_pipeline_states_shipped.bin";
    CHECK((sizeof(StateRec2) == 552 && offsetof(StateRec2, kind) == 544 && StateRec2::kCompute == 1));
    const StateRec2 c1 = compute(K1);
    {
        StateRec2 zero{};
        zero.code[0] = K1, zero.kind = 1;
        CHECK(!std::memcmp(&zero, &c1, sizeof c1));
    }
    CHECK(!targets_ok(c1.n, c1.samples, c1.topo));
    state_record_compute(K1), state_record_compute(K2), state_record_compute(K1), state_record_compute(0);
    CHECK(state_file);
    std::fclose(state_file), state_file = nullptr, state_seen.clear();
    CHECK(file_size(state_list_path(own)) == 12 + 2 * sizeof(StateRec2));
    CHECK(state_list_computes(state_list_path(own)) == (std::vector<uint64_t>{K1, K2}));
    state_record_compute(K2), state_record_compute(K3);
    std::fclose(state_file), state_file = nullptr, state_seen.clear();
    CHECK(state_list_computes(state_list_path(own)) == (std::vector<uint64_t>{K1, K2, K3}));
    {
        int version = 0;
        CHECK((state_list_read(state_list_path(own), &version).empty() && version == 2));   // (no pipelines in it)
    }
    {   // the programs this install's play dispatched before this build (longshot_computes.bin) are in the list from its next
        const uint64_t before = 0x5555666677778888ull;
        learned({K1, before});
        state_record_compute(K2);
        std::fclose(state_file), state_file = nullptr, state_seen.clear();
        CHECK(state_list_computes(state_list_path(own)) == (std::vector<uint64_t>{K1, K2, K3, before}));
        state_record_compute(before);
        std::fclose(state_file), state_file = nullptr, state_seen.clear();
        CHECK(file_size(state_list_path(own)) == 12 + 4 * sizeof(StateRec2));
        std::remove(computes_path().c_str());
        gone(own);
        learned({before});
        state_record_compute(K1);
        std::fclose(state_file), state_file = nullptr, state_seen.clear();
        CHECK(state_list_computes(state_list_path(own)) == (std::vector<uint64_t>{before, K1}));
        std::remove(computes_path().c_str());
        gone(own);
    }
    CHECK(state_list_computes(state_list_path("tool_wrote.bin")) == (std::vector<uint64_t>{K2}));
    {
        const std::vector<StateRec> got = state_list_read(state_list_path("tool_wrote.bin"));
        CHECK((got.size() == 1 && got[0].code[0] == 5 && got[0].code[1] == 6));
    }
    {
        StateRec2 unknown = pipeline(0x77);
        unknown.kind = 7;
        put2("mixed.bin", {pipeline(0x10), compute(K1), unknown, compute(0), pipeline(0x20), compute(K1), compute(K2)});
        int version = 0;
        const std::vector<StateRec> got = state_list_read(state_list_path("mixed.bin"), &version);
        CHECK((version == 2 && got.size() == 2 && got[0].code[0] == 0x10 && got[1].code[0] == 0x20));
        CHECK(state_list_computes(state_list_path("mixed.bin")) == (std::vector<uint64_t>{K1, K1, K2}));
    }
    {
        put2("old2.bin", {pipeline(0x10), pipeline(0x20)});
        CHECK((state_list_read(state_list_path("old2.bin")).size() == 2 && state_list_computes(state_list_path("old2.bin")).empty()));
        StateRec v1{};
        v1.code[0] = 0x30, v1.samples = 1, v1.topo = 3;
        v1.pad = 1;   // (version 1's own padding, wherever it is: no kind is read from a version 1 record)
        FILE* f = std::fopen(state_list_path("old1.bin").c_str(), "wb");
        const uint32_t size = sizeof(StateRec);
        std::fwrite(kStateMagic, 8, 1, f), std::fwrite(&size, 4, 1, f), std::fwrite(&v1, sizeof v1, 1, f), std::fclose(f);
        int version = 0;
        CHECK((state_list_read(state_list_path("old1.bin"), &version).size() == 1 && version == 1));
        CHECK(state_list_computes(state_list_path("old1.bin")).empty());
    }
    CHECK(state_list_computes(state_list_path("none.bin")).empty());
    put("bad_magic.bin", "HKSTATE9", sizeof(StateRec2), {compute(K1)});
    put("bad_size.bin", kStateMagic2, 600, {compute(K1)});
    CHECK((state_list_computes(state_list_path("bad_magic.bin")).empty() && state_list_computes(state_list_path("bad_size.bin")).empty()));
    put2("cut.bin", {compute(K1)}, sizeof(StateRec2) - 1);   // (the last one's key and kind are there, its end is not)
    CHECK(state_list_computes(state_list_path("cut.bin")) == (std::vector<uint64_t>{K1}));
    { FILE* f = std::fopen(state_list_path("empty.bin").c_str(), "wb"); std::fclose(f); }
    CHECK(state_list_computes(state_list_path("empty.bin")).empty());
    const uint64_t A = 0xA, B = 0xB, C = 0xC, D = 0xD, E = 0xE;
    put2(shipped, {pipeline(0x10), compute(A), compute(B), compute(B), compute(C)});
    put2(own, {compute(C), pipeline(0x20), compute(E)});
    learned({C, D});
    {
        const ComputePlan p = computes_plan(nullptr, true);
        CHECK((p.keys == (Keys{A, B, C, D}) && !p.all && !p.none && !p.learned_only));
        CHECK((p.shipped == 3 && p.learned == 2 && p.fresh == 2));
        const ComputePlan q = computes_plan("listed", true);   // (the same once play has dispatched some)
        CHECK((q.keys == p.keys && !q.all && !q.none));
        ComputePlan reversed;
        for (auto key : {D, C, B, A}) reversed.keys.insert(key);
        CHECK(reversed.coverage() == q.coverage());
        reversed.keys.erase(B);
        CHECK((reversed.coverage() != q.coverage() && q.coverage() != ComputePlan::every));
        CHECK(computes_plan("all", true).coverage() == ComputePlan::every);
    }
    {   // the switch for an A/B: the learned ones alone, as before the list named any (and with RX_VK_NO_STATE_LIST)
        const ComputePlan p = computes_plan("learned", true), q = computes_plan(nullptr, false);
        CHECK((p.keys == (Keys{C, D}) && p.learned_only && !p.all && !p.none && !p.shipped && !p.fresh && p.learned == 2));
        CHECK((q.keys == (Keys{C, D}) && !q.learned_only && !q.all && !q.none && !q.shipped));
    }
    CHECK((computes_plan("all", true).all && !computes_plan("all", true).none));
    CHECK((computes_plan("none", true).none && !computes_plan("none", true).all));
    {   // a first start, nothing dispatched here yet: every kept program, as before the list named any (a program the list
        gone(own), std::remove(computes_path().c_str());
        const ComputePlan p = computes_plan(nullptr, true), q = computes_plan("listed", true);
        CHECK((p.all && !p.none && p.shipped == 3 && !p.learned && p.fresh == 3));
        CHECK((q.keys == (Keys{A, B, C}) && !q.all && !q.none && q.shipped == 3 && !q.learned && q.fresh == 3));
        learned({C, D}, "NOTALIST");
        CHECK((computes_plan(nullptr, true).all && computes_plan("listed", true).keys == (Keys{A, B, C})));
        CHECK((computes_plan("learned", true).all && computes_plan("learned", true).keys.empty()));
    }
    {   // the learned ones alone: a shipped list from before the kinds, a damaged one, none
        learned({C, D});
        put2(shipped, {pipeline(0x10), pipeline(0x20)});
        ComputePlan p = computes_plan(nullptr, true);
        CHECK((p.keys == (Keys{C, D}) && !p.all && !p.shipped && !p.fresh));
        put(shipped, "HKSTATE9", sizeof(StateRec2), {compute(A)});
        p = computes_plan(nullptr, true);
        CHECK((p.keys == (Keys{C, D}) && !p.all && !p.shipped));
        gone(shipped);
        p = computes_plan(nullptr, true);
        CHECK((p.keys == (Keys{C, D}) && !p.all && !p.shipped));
        CHECK(computes_plan("listed", true).keys == (Keys{C, D}));
    }
    {   // a shipped list however long: every program it names, none dropped (the bound is the release's check, not the game)
        std::vector<StateRec2> many;
        for (uint64_t k = 1; k <= 5000; k++) many.push_back(compute(0x100000 + k)), many.push_back(compute(0x100000 + k));
        put2(shipped, many);
        const ComputePlan p = computes_plan(nullptr, true);
        CHECK((p.shipped == 5000 && p.fresh == 5000 && p.keys.size() == 5002 && !p.all));
        CHECK((p.keys.count(0x100001) && p.keys.count(0x100000 + 5000) && p.keys.count(C) && p.keys.count(D)));
        gone(shipped);
    }
    {   // nothing anywhere names a compute program: every kept one, as before the list named any
        std::remove(computes_path().c_str());
        const ComputePlan p = computes_plan(nullptr, true);
        CHECK((p.keys.empty() && p.all && !p.none && computes_plan("listed", true).all));
        CHECK((computes_plan("none", true).none && !computes_plan("none", true).all));
    }
}

namespace arm {

#include <cstddef>
using VkResult = int;
using VkPipeline = uintptr_t;
constexpr VkResult VK_SUCCESS = 0, VK_PIPELINE_COMPILE_REQUIRED = 1000297000;
constexpr uintptr_t VK_NULL_HANDLE = 0;
constexpr int VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO = 10, VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO = 11;
constexpr int VK_SHADER_STAGE_COMPUTE_BIT = 12, VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT = 0x100;
constexpr int VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT = 0x1;
static bool env_on(const char*) { return false; }
struct VkComputePipelineCreateInfo {
    int sType;
    struct { int sType = 0, stage = 0; uintptr_t module = 0; const char* pName = nullptr; } stage;
    uintptr_t layout = 0;
    int flags = 0;
};
struct { uintptr_t device = 0x1234; struct { bool pipelineCreationCacheControl = true; } vk13; } dev;
struct Program {
    struct Stage { uintptr_t module; };
    std::vector<Stage> stages{{0x2468}};
    unsigned workgroup[3]{32, 1, 1};
    uintptr_t layout = 0x1357;
    VkPipeline compute_pipeline = 0xbeef;
    std::atomic<bool> optimize_owed{false};
};
struct Pre {
    std::mutex mu;
    bool abandoned = false;
    std::atomic<size_t> computes_cached{0}, computes_compiled{0}, computes_failed{0};
};
static bool in_cache = false, broken = false;
static int asks = 0, compiles = 0, destroys = 0, quick_compiles = 0;
static bool serial = false, quick_row = false;
static bool serial_builds_on() { return serial; }
static bool intel_quick_compute() { return quick_row; }
static void pin_subgroup(decltype(VkComputePipelineCreateInfo::stage)&, unsigned, unsigned long long) {}
static void pin_compute(decltype(VkComputePipelineCreateInfo::stage)& st, const Program& p) { pin_subgroup(st, p.workgroup[0], 1ull * p.workgroup[0] * p.workgroup[1] * p.workgroup[2]); }
static VkResult cached_compute(const VkComputePipelineCreateInfo* ci, VkPipeline* pl) {
    CHECK((ci->stage.module == 0x2468 && ci->layout == 0x1357));
    if (ci->flags & VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT) {
        CHECK(!(ci->flags & VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT));   // (the caches are asked for the optimized one)
        asks++;
        if (!in_cache) return *pl = VK_NULL_HANDLE, VK_PIPELINE_COMPILE_REQUIRED;
        return *pl = 0xcafe, VK_SUCCESS;
    }
    if (ci->flags & VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT) quick_compiles++;
    compiles++;
    if (broken) return *pl = VK_NULL_HANDLE, -4;
    return *pl = 0xcafe, VK_SUCCESS;
}
static void vkDestroyPipeline(uintptr_t, VkPipeline made, const void*) { CHECK(made == 0xcafe); destroys++; }
#include "cut/computes_arm_helpers.inc"
static void actual_arm(Program& program, Pre* pre) {
    std::vector<Program*> computes{&program};
    size_t i = 0;
#include "cut/computes_arm.inc"
}

static void run(bool cache_control, bool cached, bool refuses, bool abandoned, int want_asks, int want_compiles, size_t c, size_t b, size_t f,
                VkPipeline kept) {
    Program program;
    Pre pre;
    pre.abandoned = abandoned;
    dev.vk13.pipelineCreationCacheControl = cache_control, in_cache = cached, broken = refuses;
    asks = compiles = destroys = 0;
    actual_arm(program, &pre);
    CHECK((asks == want_asks && compiles == want_compiles));
    CHECK((pre.computes_cached == c && pre.computes_compiled == b && pre.computes_failed == f));
    CHECK((program.compute_pipeline == kept && destroys == (abandoned && !refuses ? 1 : 0)));
}
TEST_CASE("the precompile's compute arm asks the caches first") {
    run(true, true, false, false, 1, 0, 1, 0, 0, 0xcafe);     // the caches hold it: asked for, not compiled
    run(true, false, false, false, 1, 1, 0, 1, 0, 0xcafe);    // they do not: compiled now
    run(true, false, true, false, 1, 1, 0, 0, 1, 0);          // and the driver refuses it: not kept, counted
    run(false, true, false, false, 0, 1, 0, 1, 0, 0xcafe);    // a driver that cannot say: one call, as before
    run(false, false, true, false, 0, 1, 0, 0, 1, 0);
    run(true, true, false, true, 1, 0, 1, 0, 0, 0xbeef);      // the game went on meanwhile: let go, the program's own kept
    CHECK(quick_compiles == 0);
    const auto intel = [](bool row, bool cached, bool abandoned, int want_quick, bool owed) {
        serial = true, quick_row = row, quick_compiles = 0;
        Program program;
        Pre pre;
        pre.abandoned = abandoned;
        dev.vk13.pipelineCreationCacheControl = true, in_cache = cached, broken = false;
        asks = compiles = destroys = 0;
        actual_arm(program, &pre);
        CHECK((asks == 1 && compiles == (cached ? 0 : 1) && quick_compiles == want_quick));
        CHECK(program.optimize_owed.load() == owed);
        CHECK(program.compute_pipeline == (abandoned ? 0xbeef : 0xcafe));
    };
    intel(true, false, false, 1, true);     // not in the caches: quick, owed
    intel(true, true, false, 0, false);     // the optimized one in the caches: kept, nothing owed
    intel(true, false, true, 1, false);     // the game went on: let go, nothing owed
    intel(false, false, false, 0, false);   // the row off: optimized, as before
}
}  // namespace arm

TEST_CASE("precompile_run keeps ready the plan's programs; a compute record is written at a program's first dispatch alone") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string pre = src_block(draw, "void precompile_run(");
    for (const char* line : {"const ComputePlan plan = env_on(\"LONGSHOT_PREPARE_ONLY\") ? compute_warm_plan()",
                             "if (!plan.all && !plan.none) wanted.insert(plan.keys.begin(), plan.keys.end());", "}, plan.all, true, programs_start_over);"})
        CHECK_MESSAGE(src_has(pre, line), line);
    CHECK((!src_has(pre, "computes_read()") && !src_has(pre, "state_record_compute(")));
    CHECK(!src_has(src_block(draw, "void state_list_prepare("), "state_record_compute("));
    CHECK(src_count(draw, "getenv(\"RX_VK_PRECOMPILE_COMPUTES\")") == 1);
    CHECK(src_has(src_block(draw, "const ComputePlan& compute_warm_plan() {"), "const char* which = precompile_computes_which();"));
    std::string code;   // (the comments left out)
    for (size_t at = 0; at < draw.size();) {
        const size_t nl = std::min(draw.find('\n', at), draw.size());
        code += draw.substr(at, std::min(draw.find("//", at), nl) - at) + "\n";
        at = nl + 1;
    }
    std::vector<std::string> asked;
    for (size_t at = code.find("computes_plan("); at != std::string::npos; at = code.find("computes_plan(", at + 1)) {
        if (at && (std::isalnum((unsigned char)code[at - 1]) || code[at - 1] == '_' || code[at - 1] == ':')) continue;
        size_t e = at + 14;
        for (int depth = 0; depth || (code[e] != ',' && code[e] != ')'); e++) depth += (code[e] == '(') - (code[e] == ')');
        asked.push_back(code.substr(at + 14, e - at - 14));
    }
    for (const std::string& a : asked) CHECK_MESSAGE((a == "const char* which" || a == "which ? which : \"all\"" || a == "precompile_computes_which()"), a);
    CHECK(std::count(asked.begin(), asked.end(), "precompile_computes_which()") >= 2);
    CHECK(std::count(asked.begin(), asked.end(), "which ? which : \"all\"") == 1);
    const std::string once = "if (!p.dispatched.exchange(true, std::memory_order_relaxed)) compute_note(p.key), state_record_compute(p.key);";
    CHECK(src_has(src_block(draw, "void dispatch(VkCommandBuffer cmd, NvnState& s, uint32_t x, uint32_t y, uint32_t z, uint64_t indirect,"), once));
    CHECK(src_count(code, "state_record_compute(") == 2);   // (its definition and that call)
    CHECK(src_has(src_block(draw, "void state_record_compute(uint64_t key) {"),
                  "static const bool off = env_on(\"RX_VK_NO_STATE_LIST\");\n    if (off || !key) return;"));
}

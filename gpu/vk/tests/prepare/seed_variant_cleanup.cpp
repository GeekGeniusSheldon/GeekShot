// Draw variant selection and module ownership (vk_shader.cpp, cut, with the real Stage, Program and curve matcher).
// Synthetic translation counts the candidates and the modules they keep or release.
#include "self_run.h"
#include <array>
#include "std_all.h"
#include "gpu/vk/program_hooks.h"

#define REQ(x) do { if (!(x)) { std::printf("FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using VkShaderModule = uintptr_t;
using VkDescriptorSetLayout = uintptr_t;
using VkPipelineLayout = uintptr_t;
using VkPipeline = uintptr_t;
using VkDescriptorType = uint32_t;
using VkShaderStageFlagBits = uint32_t;
using VkShaderStageFlags = uint32_t;
using VkPrimitiveTopology = uint32_t;
constexpr uintptr_t VK_NULL_HANDLE = 0;
constexpr uint32_t VK_SHADER_STAGE_VERTEX_BIT = 1;
constexpr uint32_t VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST = 3;
namespace Shader {
struct Storage { uint32_t count, cbuf_index; };
struct Info { std::vector<Storage> storage_buffers_descriptors; };
}
struct SegSig { uint64_t hash = 0; };   // (Program::seg: no segmented variant here)
#include "cut/seed_types.inc"
;

struct {
    uintptr_t device = 123;
    bool mesh_shader = true, mesh_fallback = false;
    bool uses_mesh_fallback(bool) const { return false; }
} dev;
std::map<VkShaderModule, unsigned> destroyed;
unsigned created = 0, releases = 0;
VkShaderModule make_test_module() {
    const VkShaderModule module = ++created;
    REQ(destroyed.emplace(module, 0).second);
    return module;
}
void vkDestroyShaderModule(uintptr_t device, VkShaderModule module, const void* allocator) {
    REQ(device == dev.device && allocator == nullptr && module != VK_NULL_HANDLE);
    auto it = destroyed.find(module);
    REQ(it != destroyed.end() && it->second == 0);
    ++it->second;
    ++releases;
}
struct NvnState { uint32_t nvattr = 0, vattr[16]{}; };
struct Code { bool ok = true; };
struct SeedStage { uint32_t stage = 0; size_t code = 0, end = 0; };
struct {
    std::unordered_map<uint64_t, uint32_t> index;
    std::vector<SeedStage> stages;
    std::vector<uint8_t> blob;
} seed;
bool sim_turf_pools_available() { return true; }
std::vector<Program::Answer> answers_portable(const Program& p) { return p.answers; }
Code stage_of_seed(const SeedStage&) { return {}; }
uint64_t mesh_key(const Code*, const Code&, const Code*, const Code*, const uint8_t*) { return 71; }
uint64_t graphics_key(const Code&, const Code*, const uint32_t*, const uint8_t*, const program_hooks::Curve* curve) {
    return curve ? 32 : 31;
}
uint64_t turf_program_key(uint64_t key, bool actor) { return actor ? key + 1 : key; }
const Program* seed_draw_kept(uint64_t, const Program&) { return nullptr; }
std::shared_ptr<const program_hooks::Curve> curve_for(const Code*) { return nullptr; }
thread_local const std::vector<uint8_t>* questions_in = nullptr;
thread_local size_t questions_at = 0;
thread_local const std::vector<Program::Answer>* answers_in = nullptr;
std::mutex shader_mu;
std::unordered_map<uint64_t, std::vector<std::unique_ptr<Program>>> programs;
bool translation_fails = false, null_only = false;
unsigned graphics_calls = 0, mesh_calls = 0;

void synthetic_translation(Program& p, const NvnState& s, unsigned modules) {
    REQ(s.nvattr == 16 && s.vattr[0] == 12);
    REQ(questions_in && questions_in->size() == 1 && (*questions_in)[0] == 4);
    REQ(answers_in && answers_in->size() == 1 && (*answers_in)[0].type == 2);
    REQ(questions_at == 0);
    for (unsigned i = 0; i < modules; ++i) {
        Stage stage;
        if (!null_only) stage.module = make_test_module();
        p.stages.push_back(std::move(stage));
    }
    // Failed translation can also leave a stage with no module.
    p.stages.emplace_back();
    p.variant = 99;
    p.failed = translation_fails;
    p.ready = true;
}
void translate_into(Program& p, const NvnState& s, const Code*, const Code*, const Code*, const uint8_t*) {
    ++graphics_calls;
    synthetic_translation(p, s, 1);
}
void translate_mesh_into(Program& p, const NvnState& s, const Code*, const Code&, const Code*, const Code*, const uint8_t*,
                         bool actor, bool require_pool) {
    REQ(actor == require_pool && actor == (p.key == 72));
    ++mesh_calls;
    synthetic_translation(p, s, 2);
}
#include "cut/seed_variant_of.inc"

static int run_case(const char* case_name) {
    const std::string name = case_name;
    const bool mesh = name == "mesh_failure" || name == "actor" || name == "other_mesh";
    translation_fails = name == "graphics_failure" || name == "mesh_failure" || name == "null_failure";
    null_only = name == "null_failure";
    seed.index.emplace(42, 0);
    seed.stages.push_back({mesh ? 7u : 0u});
    seed.index.emplace(43, 1);
    // The word before the fragment must not make the nonmatching fragment a candidate.
    const float words[] = {2.f, 1.f, name == "other_fragment" ? 3.f : 2.f};
    seed.blob.resize(sizeof words);
    std::memcpy(seed.blob.data(), words, sizeof words);
    seed.stages.push_back({1, sizeof(float), 2 * sizeof(float)});
    seed.index.emplace(44, 2);
    seed.stages.push_back({6});
    const uint64_t code[3] = {42, 43, mesh ? 44u : 0u};
    uint32_t attributes[16] = {12};
    const uint8_t color_types[8]{};
    const std::vector<uint8_t> questions{4};
    const std::vector<Program::Answer> answers{{0, 0, 2, false}};
    if (name == "actor" || name == "other_mesh" || name == "curve" || name == "other_fragment") {
        Program stock;
        stock.key = mesh ? 71 : 31;
        stock.questions = questions;
        stock.answers = answers;
        if (mesh) {
            Stage& stage = stock.stages.emplace_back();
            stage.nvn_stage = 7;
            stage.info.storage_buffers_descriptors.push_back({1, name == "other_mesh" ? 1u : 0u});
        }
        auto curve = std::make_shared<program_hooks::Curve>();
        curve->find = {1.f, 2.f};
        program_hooks::Table hooks;
        hooks.curves.push_back(curve);
        const auto* alt = seed_draw_variant(stock, code, mesh, attributes, color_types, &hooks);
        REQ(questions_in == nullptr && answers_in == nullptr);
        if (name == "other_mesh" || name == "other_fragment") {
            REQ(!alt && programs.empty() && mesh_calls == 0 && graphics_calls == 0);
            return 0;
        }
        REQ(alt && alt->key == stock.key + 1 && alt->curve == (mesh ? nullptr : curve));
        REQ(graphics_calls == (mesh ? 0u : 1u) && mesh_calls == (mesh ? 1u : 0u));
        REQ(programs.size() == 1 && programs.count(alt->key));
        return 0;
    }
    const auto* result = seed_variant_of(code, mesh, attributes, color_types, questions, answers);
    REQ(questions_in == nullptr && answers_in == nullptr);
    REQ(graphics_calls == (mesh ? 0u : 1u) && mesh_calls == (mesh ? 1u : 0u));
    if (translation_fails) {
        REQ(result == nullptr && programs.empty());
        REQ(created == (null_only ? 0u : mesh ? 2u : 1u));
        REQ(releases == created);
    } else {
        REQ(result && programs.size() == 1 && programs.at(31).size() == 1);
        REQ(result == programs.at(31).front().get());
        REQ(result->stages[0].module == 1 && created == 1 && releases == 0);
        REQ(result->codes[0] == 42 && result->codes[1] == 43);
        if (name == "duplicate") {
            const auto* duplicate = seed_variant_of(code, false, attributes, color_types, questions, answers);
            REQ(duplicate == result && programs.at(31).size() == 1);
            REQ(created == 2 && releases == 1);
            REQ(destroyed.at(1) == 0 && destroyed.at(2) == 1);
            REQ(questions_in == nullptr && answers_in == nullptr);
        } else REQ(name == "success");
    }
    // The process owns the synthetic retained handles until exit; clearing the
    // cache must not supply the cleanup under test or hide premature destruction.
    programs.clear();
    return 0;
}

TEST_CASE("seed_variant_of releases a failed translation's modules and keeps a success's; a duplicate destroys only its own") {
    for (const char* c : {"graphics_failure", "mesh_failure", "null_failure", "success", "duplicate"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

TEST_CASE("seed_draw_variant selects a grass reader and a matching fragment and skips unrelated stages") {
    for (const char* c : {"actor", "other_mesh", "curve", "other_fragment"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(run_case)

// The programs a start reads in to note the state lists' pipelines are let go once noted, their records back in the program
// cache's list (vk_draw.cpp state_list_prepare, vk_progcache.cpp program_cache_give_back, cut, on a real cache file): a first
// start on a Steam Machine held 4.7 GB of their modules and made their pipelines in play. RX_VK_STATE_GIVE_BACK=0 keeps them.
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "gpu/vk/spirv_lengths.h"   // (a cut of the renderer uses it)
#include "gpu/vk/private_memory.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include <array>
#include "std_all.h"
#include <cstddef>
#include <utility>
#include "src_rules.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/fallback_loaded.h"
#include "gpu/vk/spirv_pack.h"
#include "gpu/vk/program_hooks.h"   // (a Program's CURVE hook: program_hooks::Curve)

#define REQ(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

#if !defined(_WIN32)
#define _fseeki64 fseeko
#define _ftelli64 ftello
#endif

// Minimal stand-ins so vk_progcache.cpp's real functions compile and run without a GPU or game.
using VkShaderStageFlagBits = uint32_t;
using VkShaderModule = uintptr_t;
using VkDescriptorSetLayout = uintptr_t;
using VkPipelineLayout = uintptr_t;
using VkDescriptorType = uint32_t;
using VkPipeline = uintptr_t;
using VkShaderStageFlags = uint32_t;
using VkPrimitiveTopology = uint32_t;

constexpr VkShaderModule VK_NULL_HANDLE = 0;
constexpr VkShaderStageFlagBits VK_SHADER_STAGE_VERTEX_BIT = 0x01;
constexpr VkShaderStageFlagBits VK_SHADER_STAGE_FRAGMENT_BIT = 0x10;
constexpr VkShaderStageFlagBits VK_SHADER_STAGE_COMPUTE_BIT = 0x20;
constexpr VkPrimitiveTopology VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST = 3;

namespace Shader {
namespace IR {
enum class Attribute : uint64_t { Position = 0 };
}
struct Descriptor {
    uint32_t count = 1;
};
struct Info {
    uint32_t tag = 0;
    std::vector<Descriptor> constant_buffer_descriptors;
    std::vector<Descriptor> storage_buffers_descriptors;
    std::vector<Descriptor> texture_buffer_descriptors;
    std::vector<Descriptor> image_buffer_descriptors;
    std::vector<Descriptor> texture_descriptors;
    std::vector<Descriptor> image_descriptors;
    std::map<IR::Attribute, IR::Attribute> legacy_stores_mapping;
    std::vector<std::vector<uint32_t>> handle_programs;
};
} // namespace Shader

namespace fallback_size {
inline uint32_t spirv_phis(const uint32_t* words, size_t n) { return n ? words[0] : 0; }
inline uint32_t spirv_calls(const uint32_t*, size_t) { return 0; }
}
namespace fallback_lanes {
inline bool spirv_lane_free(const uint32_t*, size_t) { return false; }
}

namespace mkwvk {

struct Dev {
    uintptr_t device = 1;
    struct { bool set_for_lengths = false; } policy;   // (device_policy.h: no array lengths here)
} dev;
inline uint32_t program_cache_format() { return 6; }   // (vk_progcache.cpp: MoltenVK's format, so every field is written and read)

struct UseCounters {
    int64_t loads = 0, load_ns = 0;
    bool background = false;
};
thread_local UseCounters use_counters;
std::atomic<bool> programs_in_play{false};
struct Census {
    std::atomic<int64_t> play_loads{0}, play_load_ns{0};
} census;

void logf(const char*, ...) {}

static size_t next_module_id = 0;
static size_t active_modules = 0;
static bool fail_make_module = false;
static std::unordered_map<VkShaderModule, std::vector<uint32_t>> module_words;

static size_t layouts_destroyed = 0, set_layouts_destroyed = 0;
void vkDestroyPipelineLayout(uintptr_t, VkPipelineLayout l, const void*) {
    REQ(l != 0);
    ++layouts_destroyed;
}
void vkDestroyDescriptorSetLayout(uintptr_t, VkDescriptorSetLayout l, const void*) {
    REQ(l != 0);
    ++set_layouts_destroyed;
}
unsigned usable_cpus() { return 1; }   // (program_cache_load_some reads on this thread alone)

void vkDestroyShaderModule(uintptr_t, VkShaderModule m, const void*) {
    const auto it = module_words.find(m);
    REQ(it != module_words.end() && active_modules > 0);
    module_words.erase(it);
    --active_modules;
}

struct SegSig { uint64_t hash = 0; };   // (Program::seg: no segmented variant here)
#include "cut/seed_types.inc"
;
#include "cut/give_back_given.inc"
;
#include "cut/give_back_disk_record.inc"
;

std::mutex disk_mu;
FILE* disk_in = nullptr;
std::string disk_path;
std::unordered_map<uint64_t, std::vector<DiskRecord>> disk_records;
std::unordered_map<uint64_t, std::vector<DiskRecord>> disk_taken;
FILE* disk_out = nullptr;
bool disk_write_failed = false;
FILE* disk_idx = nullptr;
bool disk_listing = true;
bool disk_on = true;
bool disk_zstd = false;
// (the shader store, as vk_progcache.cpp has it: on when main is given a folder for it)
spirv_pack::Store* store = new spirv_pack::Store;
bool store_on = false;
constexpr uint64_t kStoreWords = 1ull << 63;
constexpr int64_t kInStore = 1ll << 62;
std::atomic<int64_t> st_cache_hits{0};
constexpr uint32_t kCompressedKind = 16;
constexpr size_t kZstdHead = 20;
constexpr size_t kIdxEntry = 20;

std::mutex shader_mu;
std::unordered_map<uint64_t, std::vector<std::unique_ptr<Program>>> programs;

void disk_init() {}
void programs_load_wait(uint64_t) {}
void module_id_learned(uint64_t, uint64_t, VkShaderModule) {}
void descriptor_arrays_note(const Program&) {}   // (the census of indexed descriptor arrays, vk_programs.cpp: none here)
void program_note_loaded(const Program&) {}      // (cached compute WMMA16 fit check, vk_shader.cpp: none here)
namespace rt {   // (the ray tracing rows, vk_rt.h: off here)
bool on() { return false; }
void scene_program_translated(const Program&, const std::vector<std::vector<uint32_t>>&) {}
}   // namespace rt
// (longshot, #1449: the mesh capture's kept SPIR-V, vk_temporal.h: no program is listed here)
bool temporal_meshcap_program(uint64_t) { return false; }
void temporal_meshcap_translated(uint64_t, uint64_t, const std::vector<std::vector<uint32_t>>&) {}
bool env_on(const char*) { return false; }
#define PROF_EXACT() ((void)0)

size_t ZSTD_compressBound(size_t src_size) { return src_size + 32; }
size_t ZSTD_compress(void* dst, size_t dst_cap, const void* src, size_t src_size, int) {
    if (dst_cap < src_size + 4) return ~size_t{0};
    auto* out = static_cast<uint8_t*>(dst);
    out[0] = 'Z'; out[1] = 'S'; out[2] = 'T'; out[3] = 'D';
    for (size_t i = 0; i < src_size; ++i) out[4 + i] = static_cast<const uint8_t*>(src)[i] ^ 0x5Au;
    return src_size + 4;
}
size_t ZSTD_decompress(void* dst, size_t dst_cap, const void* src, size_t src_size) {
    if (src_size < 4) return ~size_t{0};
    const auto* in = static_cast<const uint8_t*>(src);
    if (in[0] != 'Z' || in[1] != 'S' || in[2] != 'T' || in[3] != 'D' || dst_cap != src_size - 4) return ~size_t{0};
    auto* out = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < dst_cap; ++i) out[i] = in[4 + i] ^ 0x5Au;
    return dst_cap;
}
bool ZSTD_isError(size_t code) { return code == ~size_t{0}; }

static bool faulted_program = false;   // (driver_faulted_program: the driver faulted on it, its module never made)
bool driver_faulted_program(uint64_t) { return faulted_program; }
thread_local bool program_cache_module_missed = false;   // (vk_progcache.cpp: a module the driver did not make)
VkShaderModule make_module(const std::vector<uint32_t>& spirv, uint64_t /*program*/ = 0, bool* /*busy*/ = nullptr) {
    if (fail_make_module || spirv.empty()) return VK_NULL_HANDLE;
    const VkShaderModule h = ++next_module_id;
    module_words[h] = spirv;
    ++active_modules;
    return h;
}

#include "cut/give_back_answers.inc"
#include "cut/give_back_reader.inc"
;
#include "cut/give_back_cache.inc"

bool programs_load_at_create() { return true; }
ProgramsGivenBack state_list_give_back(const std::unordered_set<uint64_t>& keys) {
    ProgramsGivenBack back;
#include "cut/give_back_decision.inc"
    return back;
}

} // namespace mkwvk

namespace {

using namespace mkwvk;

const std::vector<uint32_t> vs_spv(64, 0x11112222u), fs_spv(96, 0x33334444u), cs_spv(128, 0x55556666u), fs2_spv(80, 0x77778888u);

std::unique_ptr<Program> graphics_program(uint64_t key, uint8_t answer = 0) {
    auto p = std::make_unique<Program>();
    p->key = key;
    p->stages.resize(2);
    p->stages[0].nvn_stage = 0, p->stages[0].vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
    p->stages[1].nvn_stage = 1, p->stages[1].vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    p->stages[1].info.texture_descriptors.resize(1);
    if (answer) p->answers.push_back({1, 0, answer, false});   // (a texture variant: its fragment stage's first texture)
    p->variant = answers_hash(*p);
    return p;
}
/// A variant translated in this start, as seed_variant_of leaves it: in memory with its modules, ready; saved (a record the
/// list names) or not
Program* made_now(uint64_t key, uint8_t answer, bool saved) {
    std::unique_ptr<Program> p = graphics_program(key, answer);
    for (int k = 0; k < 2; k++) p->stages[k].module = make_module(k ? fs2_spv : vs_spv, key);
    if (saved) program_cache_save(*p, {vs_spv, fs2_spv});
    p->ready.store(true);
    Program* raw = p.get();
    std::lock_guard lk(shader_mu);
    programs[key].push_back(std::move(p));
    return raw;
}
std::vector<int64_t> places(const std::unordered_map<uint64_t, std::vector<DiskRecord>>& list, uint64_t key) {
    std::vector<int64_t> at;
    if (const auto it = list.find(key); it != list.end())
        for (const DiskRecord& d : it->second) at.push_back(d.at);
    return at;
}

void test_give_back(const std::string& dir) {
    const std::string path = dir + "/longshot_programs.bin";
    disk_out = std::fopen(path.c_str(), "wb");
    REQ(disk_out != nullptr);
    const uint64_t header[2] = {0x31505348u, 0x123456789abcdef0ull};
    std::fwrite(header, 8, 2, disk_out);
    std::fflush(disk_out);
    // what a preparation kept: a graphics program with two variants, three more graphics programs, a mesh fallback program
    // and a compute program
    const uint64_t kTwo = 0x3001, kOne = 0x3002, kFallback = 0x3003, kCompute = 0x3004, kNotAsked = 0x3005, kLetGo = 0x3006;
    program_cache_save(*graphics_program(kTwo), {vs_spv, fs_spv});
    program_cache_save(*graphics_program(kOne), {vs_spv, fs_spv});
    {
        Program fb;
        fb.key = kFallback, fb.fallback = true;
        fb.stages.resize(3);
        fb.stages[0].nvn_stage = 0, fb.stages[0].vk_stage = VK_SHADER_STAGE_COMPUTE_BIT;
        fb.stages[1].nvn_stage = 0, fb.stages[1].vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
        fb.stages[2].nvn_stage = 1, fb.stages[2].vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        program_cache_save(fb, {cs_spv, vs_spv, fs_spv});
        Program comp;
        comp.key = kCompute, comp.compute = true;
        comp.stages.resize(1);
        comp.stages[0].nvn_stage = 5, comp.stages[0].vk_stage = VK_SHADER_STAGE_COMPUTE_BIT;
        program_cache_save(comp, {cs_spv});
    }
    program_cache_save(*graphics_program(kTwo, 2), {vs_spv, fs_spv});
    program_cache_save(*graphics_program(kNotAsked), {vs_spv, fs_spv});
    program_cache_save(*graphics_program(kLetGo), {vs_spv, fs_spv});
    disk_path = path;
    disk_in = std::fopen(path.c_str(), "rb");
    REQ(disk_in != nullptr);
    const std::vector<int64_t> two_before = places(disk_records, kTwo), one_before = places(disk_records, kOne);
    REQ(two_before.size() == 2 && one_before.size() == 1 && two_before[0] < two_before[1]);

    // the state lists' programs read in whole, as state_list_prepare reads them (their layouts made for the notes' keys)
    const std::unordered_set<uint64_t> keys{kTwo, kOne, kFallback, kLetGo, 0x9999};
    size_t layouts = 0;
    // (a start the marker took whose loads outgrew the RAM's room before the first record, vk_draw.cpp precompile_run: nothing
    // read, every record back in the list where it was and none left among those taken, the review of #3370)
    REQ(program_cache_load_some(keys, [&](Program&) { layouts++; }, false, false, [] { return true; }) == 0 && layouts == 0);
    REQ(places(disk_records, kTwo) == two_before && places(disk_records, kOne) == one_before);
    REQ(disk_records.count(kFallback) == 1 && disk_records.count(kLetGo) == 1 && disk_taken.empty() && active_modules == 0);
    REQ(program_cache_load_some(keys, [&](Program& p) { p.layout = 7, p.set_layout = 9, layouts++; }, false, false, {}) == 5);
    REQ(layouts == 5 && active_modules == 11);   // (four graphics variants' two modules each, the fallback's three)
    REQ(disk_records.count(kTwo) == 0 && disk_records.count(kOne) == 0 && places(disk_taken, kTwo) == two_before);
    REQ(disk_records.count(kCompute) == 1 && disk_records.count(kNotAsked) == 1);
    // and the variants it then translates by other textures' answers: one kept in the cache (listed as it was saved), and one
    // that no record names
    made_now(kTwo, 5, true);
    Program* const unsaved = made_now(kOne, 6, false);
    const std::vector<int64_t> made_at = places(disk_records, kTwo);
    REQ(made_at.size() == 1 && made_at[0] > two_before[1] && disk_records.count(kOne) == 0);
    REQ(active_modules == 15);
    // one whose modules were let go already for play is the play's from then on
    Program* let_go = nullptr;
    {
        std::lock_guard lk(shader_mu);
        let_go = programs[kLetGo][0].get();
    }
    REQ(program_cache_drop_loaded(*let_go) == 2 && active_modules == 13);

    // a cache that is off, or compressed (its records are only read whole): nothing is given back
    for (bool* off : {&disk_on, &disk_zstd}) {
        *off = !*off;
        const ProgramsGivenBack none = program_cache_give_back(keys);
        REQ(none.programs == 0 && none.modules == 0 && none.kept == 0 && active_modules == 13 && programs.count(kTwo) == 1);
        *off = !*off;
    }

    // Exercise state_list_prepare's actual decision with the switch evaluated in this process.
    const auto records_before = disk_records, taken_before = disk_taken;
    std::unordered_map<uint64_t, std::vector<Program*>> programs_before;
    for (const auto& [key, variants] : programs)
        for (const auto& p : variants) programs_before[key].push_back(p.get());
    const ProgramsGivenBack back = state_list_give_back(keys);
    if (!env_on_or("RX_VK_STATE_GIVE_BACK", 1)) {
        REQ(back.programs == 0 && back.modules == 0 && active_modules == 13);
        REQ(layouts_destroyed == 0 && set_layouts_destroyed == 0);
        REQ(disk_records.size() == records_before.size() && disk_taken.size() == taken_before.size());
        for (const auto& [key, unused] : records_before) {
            (void)unused;
            REQ(places(disk_records, key) == places(records_before, key));
        }
        for (const auto& [key, unused] : taken_before) {
            (void)unused;
            REQ(places(disk_taken, key) == places(taken_before, key));
        }
        REQ(programs.size() == programs_before.size());
        for (const auto& [key, variants] : programs_before) {
            REQ(programs.count(key) == 1 && programs[key].size() == variants.size());
            for (size_t i = 0; i < variants.size(); i++) REQ(programs[key][i].get() == variants[i]);
        }
        std::fclose(disk_in);
        std::fclose(disk_out);
        return;
    }
    // both read variants of the first program and the one made now, and the second program: let go, modules and layouts
    REQ(back.programs == 4 && back.modules == 8);
    REQ(back.code_bytes == 3 * (vs_spv.size() + fs_spv.size()) * 4);   // (the three read from their records say theirs)
    REQ(back.kept == 3);   // (the fallback program, the variant no record names, the one let go for play)
    REQ(active_modules == 5 && layouts_destroyed == 3 && set_layouts_destroyed == 3);
    {
        std::lock_guard lk(shader_mu);
        REQ(programs.count(kTwo) == 0);   // (the variant made now with them: `made` is gone)
        REQ(programs[kOne].size() == 1 && programs[kOne][0].get() == unsaved && unsaved->stages[0].module && unsaved->stages[1].module);
        REQ(programs[kFallback].size() == 1 && programs[kFallback][0]->layout == 7);
        for (const Stage& st : programs[kFallback][0]->stages) REQ(st.module != VK_NULL_HANDLE);
        REQ(programs[kLetGo].size() == 1 && programs[kLetGo][0].get() == let_go && program_modules_dropped(*let_go));
    }
    // their records are in the list again, in the file's order, and no longer among those taken; the others where they were
    std::vector<int64_t> two_after = two_before;
    two_after.push_back(made_at[0]);
    REQ(places(disk_records, kTwo) == two_after && disk_taken.count(kTwo) == 0);
    REQ(places(disk_records, kOne) == one_before && disk_taken.count(kOne) == 0);
    REQ(disk_records.count(kFallback) == 0 && places(disk_taken, kFallback).size() == 1);
    REQ(disk_records.count(kLetGo) == 0 && places(disk_taken, kLetGo).size() == 1);
    REQ(disk_records.count(0x9999) == 0 && disk_taken.count(0x9999) == 0);   // (a key with no program: no empty entry left)
    // a second call has nothing more to give
    const ProgramsGivenBack again = program_cache_give_back(keys);
    REQ(again.programs == 0 && again.modules == 0 && again.kept == 3 && active_modules == 5);

    // the game's create call then reads them as at any later start: the same variants, the same SPIR-V
    std::vector<std::unique_ptr<Program>> loaded;
    program_cache_read(disk_in, &disk_mu, kTwo, disk_records[kTwo], loaded);
    REQ(loaded.size() == 3 && active_modules == 11);
    REQ(loaded[0]->variant == graphics_program(kTwo)->variant && loaded[1]->variant == graphics_program(kTwo, 2)->variant &&
          loaded[2]->variant == graphics_program(kTwo, 5)->variant);
    REQ(module_words[loaded[0]->stages[1].module] == fs_spv && module_words[loaded[2]->stages[1].module] == fs2_spv);
    std::fclose(disk_in);
    std::fclose(disk_out);
    disk_in = disk_out = nullptr;
    disk_path.clear();
}

} // namespace

static int run_case(const char* c) {   // ("store": the SPIR-V kept in a shader store, the records naming it)
    TempDir dir;
    if (!std::strcmp(c, "store")) {
        REQ(mkwvk::store->open(dir / "store"));
        mkwvk::store_on = true;
    }
    test_give_back(dir.path.string());
    if (mkwvk::store_on) mkwvk::store->close();
    return 0;
}

TEST_CASE("the state lists' programs are let go once noted, their records back in the list; RX_VK_STATE_GIVE_BACK=0 keeps them") {
    const char* ons[] = {nullptr, "0"};
    for (const char* on : ons)
        for (const char* c : {"plain", "store"}) {
            ScopedEnv e("RX_VK_STATE_GIVE_BACK", on);
            CAPTURE(c);
            CAPTURE(on ? on : "unset");
            const SelfRun r = run_self(c);
            CHECK_MESSAGE(r.status == 0, r.out);
        }
}

TEST_CASE("state_list_prepare gives its programs back after its last note, behind its switch, where the start loads at create") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string prep = src_block(draw, "void state_list_prepare(");
    src_has_all(prep, {"program_cache_load_some(keys, [](Program& p) { ensure_layout(p); }, false);",
                       "static const bool give_back = env_on_or(\"RX_VK_STATE_GIVE_BACK\", 1);", "if (give_back && programs_load_at_create()) {"});
    src_in_order(prep, {"added += pipeline_note(", "const ProgramsGivenBack back = program_cache_give_back(keys);"});
    CHECK(src_count(prep, "program_cache_give_back(") == 1);
    src_has_all(src_block(draw, "void precompile_warm("), {"program_cache_borrow(progs[i],"});
    src_has_all(src_block(draw, "void precompile_run("), {"program_find(n.prog, n.variant)"});
}

LS_SELF_MAIN(run_case)

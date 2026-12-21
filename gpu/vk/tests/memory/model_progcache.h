// The program cache's stand-ins (a Vulkan with counted modules, the disk files, zstd) its checks compile vk_progcache.cpp's
// cut functions over; include it, then the cuts, then close namespace mkwvk.
#pragma once
#include "std_all.h"
#include <cstddef>
#include <utility>
#include "gpu/vk/compat/longshot_env.h"
#define SPIRV_PACK_NO_ZSTD   // (the store keeps its blobs as they are here: gpu/vk/tests/program/spirv_pack.cpp has zstd's)
#include "gpu/vk/spirv_pack.h"

#define NEED(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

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
constexpr VkShaderStageFlagBits VK_SHADER_STAGE_TASK_BIT_EXT = 0x40;
constexpr VkShaderStageFlagBits VK_SHADER_STAGE_MESH_BIT_EXT = 0x80;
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
static size_t make_module_calls = 0;
static uint64_t last_make_module_program = 0;
static bool fail_make_module = false;
static bool faulted_program = false;   // (driver_faulted_program: the driver faulted on it, its module never made)
bool driver_faulted_program(uint64_t) { return faulted_program; }
thread_local bool program_cache_module_missed = false;   // (vk_progcache.cpp: a module the driver did not make)
static std::unordered_map<VkShaderModule, std::vector<uint32_t>> module_words;

void vkDestroyShaderModule(uintptr_t, VkShaderModule m, const void*) {
    const auto it = module_words.find(m);
    NEED(it != module_words.end() && active_modules > 0);
    module_words.erase(it);
    --active_modules;
}

namespace program_hooks { struct Curve; }
#include "cut/pc_stage.inc"
;
struct SegSig { uint64_t hash = 0; };   // (Program::seg: no segmented variant here)
#include "cut/pc_program.inc"
;
#include "cut/pc_disk_record.inc"
;

std::mutex disk_mu;
FILE* disk_in = nullptr;
std::string disk_path;
std::unordered_map<uint64_t, std::vector<DiskRecord>> disk_records;
std::unordered_map<uint64_t, std::vector<DiskRecord>> disk_taken;
FILE* disk_out = nullptr;
bool disk_write_failed = false;   // (a record that could not be written stops the saves: no write fails here)
FILE* disk_idx = nullptr;
bool disk_listing = true;
bool disk_on = true;
bool disk_zstd = false;
// (the shader store, as vk_progcache.cpp has it: off here, the stages' code read from the file)
spirv_pack::Store* store = new spirv_pack::Store;   // (as vk_progcache.cpp holds it)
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
bool env_on(const char*) { return false; }
#define PROF_EXACT() ((void)0)
namespace rt {   // (the ray tracing hooks the cache functions call: off here)
enum : int { kAO = 1, kShadow = 2, kGI = 4, kRefl = 8 };
inline int mode() { return 0; }
inline bool on() { return false; }
template <class P, class S> inline void scene_program_translated(const P&, const S&) {}
inline bool gi_patch_fragment(std::vector<uint32_t>&) { return false; }
inline uint32_t refl_patch_fragment(std::vector<uint32_t>&, bool) { return 0; }
}
// (longshot, #1449: the mesh capture's kept SPIR-V, vk_temporal.h: no program is listed here)
inline bool temporal_meshcap_program(uint64_t) { return false; }
inline void temporal_meshcap_translated(uint64_t, uint64_t, const std::vector<std::vector<uint32_t>>&) {}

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

VkShaderModule make_module(const std::vector<uint32_t>& spirv, uint64_t program = 0, bool* /*busy*/ = nullptr) {
    ++make_module_calls;
    last_make_module_program = program;
    if (fail_make_module || spirv.empty()) return VK_NULL_HANDLE;
    const VkShaderModule h = ++next_module_id;
    module_words[h] = spirv;
    ++active_modules;
    return h;
}

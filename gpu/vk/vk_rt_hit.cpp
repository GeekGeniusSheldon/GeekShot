// The alpha test of the scene's rays on a device with no opacity micromaps: see vk_rt_hit.h, rt_hit_math.h and shaders/rt_alpha.glsl.
//
// A cut-out's triangles' opacity is baked by shaders/rt_scene_cut.comp, the shader that makes the micromaps' states elsewhere, run
// here as it is: its states go into an arena that lasts as long as the draw is used instead of into a micromap, and the triangle
// array it writes (two words a triangle, for the micromap build) into a scratch buffer nobody reads. A set of bits is kept per
// (geometry, coordinates, texture, threshold): made when a cut-out draw is first met, made again when the memory it was made from was
// written since, or the textures were made again (a placeholder replaced: texture_destroy_generation). The top level's instances
// that have bits get a record, by their number in the top level, in a table uploaded with the instances.
#include "vk_builtin_spv.h"
#include "vk_rt_hit.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "vk_texture.h"

#include "shaders/rt_ao_trace_rq_alpha_comp_spv.h"
#include "shaders/rt_gi_trace_alpha_comp_spv.h"
#include "shaders/rt_hit_uvhash_comp_spv.h"
#include "shaders/rt_gi_trace_alpha_fetch_comp_spv.h"
#include "shaders/rt_refl_lookup_alpha_fetch_frag_spv.h"
#include "shaders/rt_refl_lookup_alpha_fetch_views_frag_spv.h"
#include "shaders/rt_refl_lookup_alpha_frag_spv.h"
#include "shaders/rt_refl_lookup_alpha_views_frag_spv.h"
#include "shaders/rt_scene_cut_comp_spv.h"
#include "shaders/rt_scene_omm_comp_spv.h"
#include "shaders/rt_scene_omm_shape_comp_spv.h"
#include "shaders/rt_scene_debug_alpha_comp_spv.h"
#include "shaders/rt_scene_debug_alpha_fetch_comp_spv.h"
#include "shaders/rt_scene_debug_alpha_fetch_rgba_comp_spv.h"
#include "shaders/rt_scene_debug_alpha_rgba_comp_spv.h"
#include "vk_work.h"   // (after the others: counts the commands that do GPU work, for full_barrier)

namespace mkwvk {
// (longshot, a stutter: built through the pipeline cache kept across runs, with the turn and Intel's gate the game's
// compute pipelines take. Made with none, each pass was compiled again at every start, on the render thread, inside the
// first frame that wanted it)
VkResult shared_compute_pipeline(const VkComputePipelineCreateInfo* ci, VkPipeline* out);   // (vk_draw.cpp)
} // namespace mkwvk

namespace mkwvk::rt::hit {
namespace {

int env_int(const char* name, int unset, int low, int high) {
    const char* e = getenv(name);
    return e && *e ? std::clamp(atoi(e), low, high) : unset;
}

constexpr uint32_t kLevel = 4;           // (the cut-outs' bits' subdivision level, 256 micro-triangles a triangle)
constexpr uint32_t kMeshLevel = 5;       // (the mesh cards' level: a card's texture holds many leaves)
constexpr uint32_t kArenaMb = 128;       // (MB of the arena that holds the baked bits)
constexpr uint64_t kTrisAFrame = 200000; // (most triangles whose bits are baked in one frame: the rest wait their turn)

constexpr size_t kClasses = 9;
const char* const kClassNames[kClasses] = {"opaque", "cutout", "skinned", "cascade", "foliage", "late", "blocker", "caster", "other"};
const char* const kWhyNames[static_cast<size_t>(Why::kCount)] = {"no cut needed", "with bits", "not in the cut family", "terrain holes", "no texture yet", "waiting",
                                                                  "arena full", "not baked", "solid mesh", "static map's"};

/// shaders/rt_scene_cut.comp's push constants
struct Push {
    uint64_t vertices, indices, data, triangles;
    float m[6], threshold;
    uint32_t vskew, iskew, stride, vbytes, base_vertex, count, format, level, wide;
};
static_assert(sizeof(Push) == 96, "rt_scene_cut.comp's push constants");

constexpr uint64_t kScratchBytes = 16 << 20;   // (the triangle arrays of a frame's bakes: 8 bytes a triangle)
constexpr uint32_t kRecordsMin = 4096;         // (one vkCmdUpdateBuffer's worth)
constexpr uint64_t kIdleFrames = 600;          // (frames a set of bits is kept after the last draw that used it)
constexpr uint64_t kCheckFrames = 60;          // (frames between a set of bits' look at whether its texture is the one it was made from)

struct Entry {
    Region region;               // (where its bits are: allocated once and made again in place)
    bool valid = false;          // (the bits are as made from what is now there)
    uint64_t used = 0, retry = 0, queued = 0, checked = 0;   // (the last draw's frame; asked again from this frame; the frame whose flush bakes it)
    uint32_t gen = 0;            // (memory_generation when it was baked)
    uint64_t textures = 0;       // (texture_destroy_generation then)
    uint32_t texture_id = 0;     // (the alpha texture it was made from, and its view then)
    VkImageView view = VK_NULL_HANDLE;
    uint64_t guest[3]{}, bytes[3]{};   // (the memory it was made from: position stream, indices, coordinates)
    Why why = Why::kNoTexture;   // (what kept it from having bits when it last had none)
};
/// shaders/rt_scene_omm.comp's push constants
struct MeshPush {
    uint64_t records, data, triangles;
    uint32_t words, count, uv, header;
    float threshold, lod;
};
static_assert(sizeof(MeshPush) == 48, "rt_scene_omm.comp's push constants");
/// shaders/rt_hit_uvhash.comp's push constants, and the words of a draw's state there (16 of them, 64 bytes)
struct HashPush {
    uint64_t records, state;
    uint32_t words, count, uv, header, force, pad;
};
static_assert(sizeof(HashPush) == 40, "rt_hit_uvhash.comp's push constants");
constexpr uint32_t kStateSlots = 1024, kStateBytes = 64, kStateBaked = 6, kStateRuns = 7, kStateGroups = 8, kStateTris = 13;
struct MeshSet {
    Region region;
    uint64_t used = 0;
    uint32_t slot = ~0u;               // (its place in the state buffer: the hashes of the cards its bits were baked from; none: baked at every capture)
    VkImageView view = VK_NULL_HANDLE; // (the texture, threshold and shape it was baked with: another of them is a bake whatever the hashes)
    uint32_t texture = 0;              // (the view's texture by creation number, and the pack generation: a handle may come again)
    uint64_t pack = 0;
    float threshold = 0;
    bool shape = false, churn = false;
    uint64_t force_at = 0;             // (the frame its bits are baked again whatever the hashes say: a texture's pixels may change under the same view)
    uint32_t seen_baked = 0, seen_runs = 0, seen_tris = 0, win_baked = 0, win_runs = 0;   // (the state's counters when last read)
    uint32_t level = 0;   // (the level its range could be had at when the arena had no room for the one asked: 0 as asked)
};
struct Job {
    Push push;
    VkImageView view;
    uint64_t key;
};
struct Dead {
    uint64_t frame;
    uint32_t offset = 0, words = 0;   // (a range of the arena)
    VkBuffer buffer = VK_NULL_HANDLE;   // (or a buffer)
    VmaAllocation memory = nullptr;
};

struct State {
    std::mutex mu;
    bool tried = false, ready = false;
    VkDescriptorSetLayout set = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkBuffer bits = VK_NULL_HANDLE, scratch = VK_NULL_HANDLE, table = VK_NULL_HANDLE;
    VmaAllocation bits_memory = nullptr, scratch_memory = nullptr, table_memory = nullptr;
    uint64_t bits_address = 0, scratch_address = 0;
    uint32_t table_capacity = 0;
    rt_hit::Arena arena;
    std::unordered_map<uint64_t, Entry> entries;
    std::unordered_map<uint64_t, MeshSet> meshes;   // (a mesh draw's bits, by the scene's key of its bottom level)
    VkPipelineLayout mesh_layout = VK_NULL_HANDLE;
    VkPipeline mesh_card = VK_NULL_HANDLE, mesh_shape = VK_NULL_HANDLE;
    VkPipelineLayout hash_layout = VK_NULL_HANDLE;
    VkPipeline hash_pipe = VK_NULL_HANDLE;
    VkBuffer state = VK_NULL_HANDLE;   // (kStateSlots draws' state: host visible, the GPU decides in it and the CPU reads the counters)
    VmaAllocation state_memory = nullptr;
    uint32_t* state_map = nullptr;
    uint64_t state_address = 0;
    uint32_t state_next = 0;
    std::vector<uint32_t> state_free;
    VkSampler mesh_sampler = VK_NULL_HANDLE;
    std::vector<Job> jobs;
    std::vector<rt_hit::Rec> records;
    std::vector<Dead> dead;
    uint64_t frame = 0, scratch_used = 0, tris_frame = 0;
    // the log: since the last line, and a few said once
    uint64_t st_baked = 0, st_tris = 0, st_placed = 0, st_frames = 0, st_waiting = 0, st_rewritten = 0, st_retextured = 0;
    bool told_full = false, told_texture = false, told_table = false;
    uint64_t st_mesh = 0;   // (mesh draws' bits made since the last line)
    // the census (RX_VK_RT_LOG): instances placed by class and what they got, and what was baked, since the last line
    std::atomic<bool> census{false};   // (read without the lock by tally)
    uint64_t cls[kClasses][static_cast<size_t>(Why::kCount)]{};
    uint64_t st_micro = 0, st_mesh_tris = 0, st_mesh_micro = 0, st_fine = 0, st_tris_census = 0, st_census_frames = 0;
    uint64_t st_mesh_asked = 0, st_mesh_baked = 0, st_mesh_reused = 0;   // (captures asked for bits, and what the GPU decided: baked or the bits stood)
};
State& st() {
    static State& s = *new State;   // (never destroyed: the process leaves with the device alive, as the scene part's)
    return s;
}

uint64_t address_of(VkBuffer b) {
    VkBufferDeviceAddressInfo da{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    da.buffer = b;
    return vkGetBufferDeviceAddress(dev.device, &da);
}
/// A range of guest memory as this recording binds it, by its device address; 0: in no pool (vk_rt_scene.cpp's guest_address)
uint64_t guest_address(uint64_t gpu, uint64_t size) {
    const BufferRef r = gpu_buffer_bind(gpu, size, false, false);   // (never a stream copy: it has no device address)
    if (!r) return 0;
    const uint64_t base = address_of(r.buffer);
    return base ? base + r.offset : 0;
}
uint64_t guest_of(uint64_t gpu) { return gpu < (1ull << 40) ? gpu : host->gpu_guest(gpu); }

void free_dead(State& S) {
    for (size_t i = 0; i < S.dead.size();) {
        Dead& d = S.dead[i];
        if (!retired_done(d.frame, S.frame)) {
            i++;
            continue;
        }
        if (d.words) S.arena.release(d.offset, d.words);
        if (d.buffer) destroy_buffer(d.buffer, d.memory);
        d = S.dead.back();
        S.dead.pop_back();
    }
}

bool make_pipeline(State& S) {
    const VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    li.bindingCount = 1, li.pBindings = &b;
    if (vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &S.set) != VK_SUCCESS) return false;
    const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1, pi.pSetLayouts = &S.set, pi.pushConstantRangeCount = 1, pi.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(dev.device, &pi, nullptr, &S.layout) != VK_SUCCESS) return false;
    // (a model's coordinates may tile: the micromaps' bake's own sampler)
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR, si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, si.maxLod = VK_LOD_CLAMP_NONE;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    if (vkCreateSampler(dev.device, &si, nullptr, &S.sampler) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = BUILTIN_SPV(RT_SCENE_CUT_COMP_SPV).size, mi.pCode = BUILTIN_SPV(RT_SCENE_CUT_COMP_SPV).code;
    VkShaderModule m{};
    if (vkCreateShaderModule(dev.device, &mi, nullptr, &m) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr};
    ci.layout = S.layout;
    const VkResult r = shared_compute_pipeline(&ci, &S.pipeline);
    vkDestroyShaderModule(dev.device, m, nullptr);
    if (r != VK_SUCCESS || !S.pipeline) return false;
    // (the mesh draws' cards: rt_scene_omm.comp, and its outline-only build, in a layout of their own for their push constants)
    const VkPushConstantRange mr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(MeshPush)};
    pi.pPushConstantRanges = &mr;
    VkSamplerCreateInfo ms{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    ms.magFilter = ms.minFilter = VK_FILTER_LINEAR, ms.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, ms.maxLod = VK_LOD_CLAMP_NONE;
    ms.addressModeU = ms.addressModeV = ms.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreatePipelineLayout(dev.device, &pi, nullptr, &S.mesh_layout) != VK_SUCCESS ||
        vkCreateSampler(dev.device, &ms, nullptr, &S.mesh_sampler) != VK_SUCCESS)
        return true;   // (the cut-outs' bits stand without the mesh draws')
    // (the hash that says whether a mesh draw's cards are the cards its bits stand from: no descriptors, push constants alone)
    {
        const VkPushConstantRange hr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(HashPush)};
        VkPipelineLayoutCreateInfo hi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        hi.pushConstantRangeCount = 1, hi.pPushConstantRanges = &hr;
        VkShaderModuleCreateInfo hm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        hm.codeSize = BUILTIN_SPV(RT_HIT_UVHASH_COMP_SPV).size, hm.pCode = BUILTIN_SPV(RT_HIT_UVHASH_COMP_SPV).code;
        VkShaderModule hs{};
        void* map = nullptr;
        if (vkCreatePipelineLayout(dev.device, &hi, nullptr, &S.hash_layout) == VK_SUCCESS && vkCreateShaderModule(dev.device, &hm, nullptr, &hs) == VK_SUCCESS &&
            create_buffer(static_cast<uint64_t>(kStateSlots) * kStateBytes,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, true, S.state,
                          S.state_memory, &map) &&
            map) {
            VkComputePipelineCreateInfo hc{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            hc.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, hs, "main", nullptr};
            hc.layout = S.hash_layout;
            if (shared_compute_pipeline(&hc, &S.hash_pipe) != VK_SUCCESS) S.hash_pipe = VK_NULL_HANDLE;
            S.state_map = static_cast<uint32_t*>(map), S.state_address = address_of(S.state);
            std::memset(map, 0, static_cast<size_t>(kStateSlots) * kStateBytes);
            flush_mapped(S.state_memory, static_cast<uint64_t>(kStateSlots) * kStateBytes);
        }
        if (hs) vkDestroyShaderModule(dev.device, hs, nullptr);
        if (!S.hash_pipe || !S.state_map) {   // (every capture bakes, as before; what was made of the hash goes)
            unmake(S.hash_pipe), unmake(S.hash_layout), unmake(S.state, S.state_memory);
            S.state_map = nullptr, S.state_address = 0;
        }
    }
    ci.layout = S.mesh_layout;
    for (const bool shape : {false, true}) {
        mi.codeSize = shape ? BUILTIN_SPV(RT_SCENE_OMM_SHAPE_COMP_SPV).size : BUILTIN_SPV(RT_SCENE_OMM_COMP_SPV).size;
        mi.pCode = shape ? BUILTIN_SPV(RT_SCENE_OMM_SHAPE_COMP_SPV).code : BUILTIN_SPV(RT_SCENE_OMM_COMP_SPV).code;
        if (vkCreateShaderModule(dev.device, &mi, nullptr, &m) != VK_SUCCESS) continue;
        ci.stage.module = m;
        VkPipeline& out = shape ? S.mesh_shape : S.mesh_card;
        if (shared_compute_pipeline(&ci, &out) != VK_SUCCESS) out = VK_NULL_HANDLE;
        vkDestroyShaderModule(dev.device, m, nullptr);
    }
    return true;
}

/// Everything make_once made, destroyed (S.mu held): what a failed step left behind, the part off
void unmake_all(State& S) {
    unmake(S.pipeline), unmake(S.mesh_card), unmake(S.mesh_shape), unmake(S.hash_pipe);
    unmake(S.layout), unmake(S.mesh_layout), unmake(S.hash_layout);
    unmake(S.sampler), unmake(S.mesh_sampler);
    if (S.set) vkDestroyDescriptorSetLayout(dev.device, S.set, nullptr), S.set = VK_NULL_HANDLE;
    unmake(S.bits, S.bits_memory), unmake(S.scratch, S.scratch_memory), unmake(S.table, S.table_memory), unmake(S.state, S.state_memory);
    S.state_map = nullptr, S.state_address = S.bits_address = S.scratch_address = 0, S.table_capacity = 0;
}

/// Everything that is made once (S.mu held), when the first top level of a run asks. False: no bits, the scene is as it was,
/// and nothing of the part is kept
bool make_once(State& S) {
    if (S.tried) return S.ready;
    S.tried = true;
    if (!dev.push_descriptor || !vkCmdPushDescriptorSetKHR || !dev.null_descriptor) return logf("vk: rt alpha: no push or null descriptors: off"), false;
    S.census = log_on();
    const uint64_t bytes = static_cast<uint64_t>(kArenaMb) << 20;
    if (!make_pipeline(S)) return unmake_all(S), logf("vk: rt alpha: the bake's pipeline was not made: off"), false;
    if (!create_device_buffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, S.bits, S.bits_memory, true) ||
        !create_device_buffer(kScratchBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, S.scratch,
                              S.scratch_memory, true) ||
        !create_device_buffer(static_cast<uint64_t>(kRecordsMin) * sizeof(rt_hit::Rec), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              S.table, S.table_memory))
        return unmake_all(S), logf("vk: rt alpha: its buffers were not made (%llu MB of bits): off", static_cast<unsigned long long>(bytes >> 20)), false;
    S.bits_address = address_of(S.bits), S.scratch_address = address_of(S.scratch), S.table_capacity = kRecordsMin;
    S.arena.reset(static_cast<uint32_t>(bytes / 4));
    logf("vk: rt alpha: on: the cut-outs' opacity baked at level %u (%u words a triangle), level 5 for draws of up to 4096 triangles while the arena is under 5/8 full, the mesh cards' at level %u, into %llu MB, at most %llu "
         "triangles a frame; the rays test it in their candidate loop%s",
         kLevel, rt_hit::words_of(kLevel), kMeshLevel,
         static_cast<unsigned long long>(bytes >> 20), static_cast<unsigned long long>(kTrisAFrame), S.census ? "; census on (a line every 600 frames)" : "");
    return S.ready = true;
}

/// A set of bits is let go: its range is given back to the arena once the frames that may read it are done
void let_go(State& S, Entry& e) {
    if (e.region) S.dead.push_back({S.frame, e.region.offset, e.region.prims * rt_hit::words_of(e.region.level), VK_NULL_HANDLE, nullptr});
    e.region = {};
    e.valid = false;
}

}   // namespace

bool wanted() {
    static const bool on = env_int("RX_VK_RT_ALPHA", 1, 0, 1) != 0;
    return on;
}

void begin(uint64_t frame) {
    State& S = st();
    std::lock_guard lk(S.mu);
    S.frame = frame;
    // (bakes of a frame whose top level was not made: never recorded, so the bits are not there)
    for (const Job& j : S.jobs)
        if (const auto it = S.entries.find(j.key); it != S.entries.end()) it->second.valid = false, it->second.queued = 0;
    S.jobs.clear(), S.records.clear();
    S.scratch_used = S.tris_frame = 0;
    if (!S.ready) return;
    free_dead(S);
    if (frame % 64 == 0) {
        for (auto it = S.meshes.begin(); it != S.meshes.end();) {
            if (frame - it->second.used > kIdleFrames) {
                if (it->second.region) S.dead.push_back({S.frame, it->second.region.offset, it->second.region.prims * rt_hit::words_of(it->second.region.level), VK_NULL_HANDLE, nullptr});
                if (it->second.slot != ~0u) {   // (its state made new for the next draw that has the place)
                    std::memset(S.state_map + static_cast<size_t>(it->second.slot) * kStateBytes / 4, 0, kStateBytes);
                    flush_mapped(S.state_memory, static_cast<uint64_t>(it->second.slot + 1) * kStateBytes);
                    S.state_free.push_back(it->second.slot);
                }
                it = S.meshes.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = S.entries.begin(); it != S.entries.end();) {
            if (frame - it->second.used > kIdleFrames) {
                let_go(S, it->second);
                it = S.entries.erase(it);
            } else {
                ++it;
            }
        }
    }
}

Region cut(const Source& s, uint64_t frame, Why* why) {
    State& S = st();
    std::lock_guard lk(S.mu);
    const auto done = [&](const Region& r, Why w) {
        if (why) *why = r ? Why::kBits : w;
        return r;
    };
    if (!make_once(S) || s.count < 3 || s.itype < 1 || s.itype > 2) return done({}, Why::kNotBaked);
    rt_hit::CutKey key;
    key.geometry = s.geometry, key.buffer = s.cbuf, key.offset = s.coffset, key.stride = s.cstride, key.format = s.cformat;
    key.texture = s.ctexture, key.level = kLevel, key.threshold = s.threshold;
    std::memcpy(key.m, s.m, sizeof key.m);
    const uint64_t h = key.hash();
    Entry& e = S.entries[h];
    e.used = frame;
    if (e.queued == frame) return done(e.valid ? e.region : Region{}, e.why);   // (another instance of the same draw: baked in this frame's flush)
    const uint64_t textures = texture_destroy_generation();
    bool written = false;
    if (e.valid) {
        written = memory_written_since(e.guest[0], e.bytes[0], e.gen) || memory_written_since(e.guest[1], e.bytes[1], e.gen) ||
                  memory_written_since(e.guest[2], e.bytes[2], e.gen);
        if (!written && e.textures == textures) return done(e.region, e.why);
        if (written) e.valid = false, S.st_rewritten++;
        else if (frame < e.retry || frame - e.checked < kCheckFrames) return done(e.region, e.why);   // (not asked again at every texture that goes)
        e.checked = frame;
    }
    if (frame < e.retry) return done({}, e.why);
    // (what it is made from, as this recording binds it)
    const uint64_t unit = static_cast<uint64_t>(1) << s.itype, ibytes = static_cast<uint64_t>(s.count) * unit;
    const uint64_t ia = guest_address(s.ibuf, ibytes), ca = s.coffset < s.csize ? guest_address(s.cbuf, s.csize) : 0;
    nvn_tex nt;
    nvn_view nv;
    bool has_view = false;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t texture_id = 0;
    if (ia && ca && texture_of(static_cast<int>(s.ctexture & 0xFFFFF), &nt, &nv, &has_view))
        if (Texture* t = texture_get(&nt, true))
            view = texture_view(t, &nt, has_view ? &nv : nullptr, VK_IMAGE_VIEW_TYPE_2D, ViewUse::Sample), texture_id = t->id;
    if (!view) {   // (its texture is not there yet: asked again in a little while)
        e.retry = frame + 30, e.why = Why::kNoTexture;
        return done(e.valid ? e.region : Region{}, Why::kNoTexture);
    }
    // (some texture was made again: when it is not this one's, the bits stand)
    if (e.valid && e.texture_id == texture_id && e.view == view) {
        e.textures = textures;
        return done(e.region, e.why);
    }
    if (e.valid) S.st_retextured++;
    const uint32_t prims = static_cast<uint32_t>(s.count) / 3;
    const uint32_t level = e.region ? e.region.level : rt_hit::pick_level(kLevel, prims, S.arena.used(), S.arena.total());
    if ((S.tris_frame + prims * rt_hit::weight_of(level, kLevel) > kTrisAFrame && !S.jobs.empty()) ||   // (a frame's budget: the rest wait their turn; one alone may exceed it)
        S.scratch_used + static_cast<uint64_t>(prims) * 8 > kScratchBytes) {
        S.st_waiting++;
        return done(e.valid ? e.region : Region{}, Why::kWaiting);
    }
    if (!e.region) {
        uint32_t made = level, at = S.arena.alloc(prims * rt_hit::words_of(made));
        if (at == rt_hit::Arena::kNone && made > kLevel) made = kLevel, at = S.arena.alloc(prims * rt_hit::words_of(made));
        if (at == rt_hit::Arena::kNone) {
            e.retry = frame + 300, e.why = Why::kArenaFull;
            if (!S.told_full)
                S.told_full = true, logf("vk: rt alpha: the arena is full (%u of %u words): this draw stays opaque", S.arena.used(), S.arena.total());
            return done({}, Why::kArenaFull);
        }
        e.region = {made, prims, at};
        S.st_fine += made > kLevel;
    }
    Job j{};
    const uint64_t ua = ca + s.coffset;
    j.push.vertices = ua & ~3ull, j.push.vskew = static_cast<uint32_t>(ua & 3), j.push.indices = ia & ~3ull, j.push.iskew = static_cast<uint32_t>(ia & 3);
    j.push.data = S.bits_address + static_cast<uint64_t>(e.region.offset) * 4;
    j.push.triangles = S.scratch_address + S.scratch_used;
    std::memcpy(j.push.m, s.m, sizeof j.push.m);
    j.push.threshold = s.threshold, j.push.stride = s.cstride;
    j.push.vbytes = static_cast<uint32_t>(std::min<uint64_t>(s.csize - s.coffset + j.push.vskew, UINT32_MAX));
    j.push.base_vertex = static_cast<uint32_t>(s.base_vertex), j.push.count = prims, j.push.format = s.cformat, j.push.level = e.region.level, j.push.wide = s.itype == 2;
    j.view = view, j.key = h;
    S.jobs.push_back(j);
    S.scratch_used += (static_cast<uint64_t>(prims) * 8 + 15) & ~15ull;
    S.tris_frame += prims * rt_hit::weight_of(e.region.level, kLevel);
    e.valid = true, e.queued = frame, e.retry = 0, e.why = Why::kBits;
    e.gen = memory_generation(), e.textures = textures, e.texture_id = texture_id, e.view = view;
    e.guest[0] = guest_of(s.vbuf), e.bytes[0] = s.vsize, e.guest[1] = guest_of(s.ibuf), e.bytes[1] = ibytes;
    e.guest[2] = guest_of(s.cbuf), e.bytes[2] = s.csize;
    S.st_baked++, S.st_tris += prims, S.st_tris_census += prims, S.st_micro += static_cast<uint64_t>(prims) << (2 * e.region.level);
    return done(e.region, Why::kBits);
}

uint32_t mesh_level() {
    State& S = st();
    std::lock_guard lk(S.mu);
    make_once(S);
    return kMeshLevel;
}

Region mesh_bake(VkCommandBuffer cmd, uint64_t key, const MeshBake& b, uint64_t frame, Why* why) {
    State& S = st();
    std::lock_guard lk(S.mu);
    const auto refused = [&](Why w) {
        if (why) *why = w;
        return Region{};
    };
    if (!make_once(S) || !b.prims || b.level < rt_hit::kMinLevel || b.level > rt_hit::kMaxLevel) return refused(Why::kNotBaked);
    VkPipeline pipeline = b.shape ? S.mesh_shape : S.mesh_card;
    if (!pipeline || (!b.shape && !b.alpha) || static_cast<uint64_t>(b.prims) * 8 > kScratchBytes) return refused(Why::kNotBaked);
    MeshSet& m = S.meshes[key];
    m.used = frame;
    // (the level asked for, or the finest the arena had room for when it was asked: the range is made again only when the count or that level changes)
    // (a draw whose cards change from capture to capture has nothing to keep: a cheaper level, see rt_hit::churning)
    const uint32_t asked = m.churn ? std::min<uint32_t>(b.level, 4) : b.level;
    const uint32_t level = m.level && m.level < asked ? m.level : asked;
    if (m.region && (m.region.prims != b.prims || m.region.level != level)) {   // (sized for another count: another range)
        S.dead.push_back({S.frame, m.region.offset, m.region.prims * rt_hit::words_of(m.region.level), VK_NULL_HANDLE, nullptr});
        m.region = {};
    }
    if (!m.region) {
        uint32_t made = level, at = S.arena.alloc(b.prims * rt_hit::words_of(made));
        while (at == rt_hit::Arena::kNone && made > rt_hit::kMinLevel) at = S.arena.alloc(b.prims * rt_hit::words_of(--made));
        if (at == rt_hit::Arena::kNone) {
            if (!S.told_full) S.told_full = true, logf("vk: rt alpha: the arena is full (%u of %u words): these cards stay whole", S.arena.used(), S.arena.total());
            return refused(Why::kArenaFull);
        }
        m.region = {made, b.prims, at};
        m.level = made < asked ? made : 0;
        m.force_at = 0;   // (a new range holds nothing)
    }
    const bool gate = S.hash_pipe && (m.slot != ~0u || !S.state_free.empty() || S.state_next < kStateSlots);
    if (gate && m.slot == ~0u) {
        if (!S.state_free.empty()) m.slot = S.state_free.back(), S.state_free.pop_back();
        else m.slot = S.state_next++;
    }
    S.st_mesh_asked++;
    if (gate) {   // (what the GPU decided at the captures before: read a few frames late, which is as good for a rate)
        invalidate_mapped(S.state_memory, static_cast<uint64_t>(m.slot + 1) * kStateBytes);
        const uint32_t* w = S.state_map + static_cast<size_t>(m.slot) * kStateBytes / 4;
        const uint32_t baked = w[kStateBaked], runs = w[kStateRuns], tris = w[kStateTris];
        S.st_mesh_baked += baked - m.seen_baked, S.st_mesh_reused += (runs - m.seen_runs) - (baked - m.seen_baked);
        S.st_mesh_tris += tris - m.seen_tris, S.st_mesh_micro += static_cast<uint64_t>(tris - m.seen_tris) << (2 * m.region.level);
        m.win_baked += baked - m.seen_baked, m.win_runs += runs - m.seen_runs;
        m.seen_baked = baked, m.seen_runs = runs, m.seen_tris = tris;
        if (m.win_runs >= rt_hit::kChurnWindow) m.churn = rt_hit::churning(m.win_baked, m.win_runs), m.win_baked = m.win_runs = 0;
    } else {
        S.st_mesh_baked++, S.st_mesh_tris += b.prims, S.st_mesh_micro += static_cast<uint64_t>(b.prims) << (2 * m.region.level);
    }
    const bool force = frame >= m.force_at || m.view != b.alpha || m.texture != b.texture || m.pack != b.pack || m.threshold != b.threshold ||
                       m.shape != b.shape;
    if (force)
        m.view = b.alpha, m.texture = b.texture, m.pack = b.pack, m.threshold = b.threshold, m.shape = b.shape,
        m.force_at = frame + 600 + (key & 255);
    MeshPush mp{};
    mp.records = b.records, mp.data = S.bits_address + static_cast<uint64_t>(m.region.offset) * 4, mp.triangles = S.scratch_address;
    mp.words = b.words, mp.count = b.prims, mp.uv = b.uv, mp.header = kMeshRecordsHeader | m.region.level << 16, mp.threshold = b.threshold, mp.lod = b.lod;
    if (gate) {   // (are the cards the cards the bits stand from? the GPU says, and orders the bake or none)
        const HashPush hp{b.records, S.state_address + static_cast<uint64_t>(m.slot) * kStateBytes, b.words, b.prims, b.uv, kMeshRecordsHeader, force ? 1u : 0u, 0};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.hash_pipe);
        vkCmdPushConstants(cmd, S.hash_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof hp, &hp);
        rt_mark(cmd, "rt alpha: a mesh draw's cards hashed");   // (RX_VK_CHECKPOINTS: named in a lost device's report)
        vkCmdDispatch(cmd, (b.prims + 63) / 64, 1, 1);
        full_barrier(cmd, "barrier (rt alpha: a mesh draw's cards' coordinates hashed)");
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    if (!b.shape) {
        const VkDescriptorImageInfo ii{S.mesh_sampler, b.alpha, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstBinding = 0, w.descriptorCount = 1, w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w.pImageInfo = &ii;
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.mesh_layout, 0, 1, &w);
    }
    vkCmdPushConstants(cmd, S.mesh_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof mp, &mp);
    if (gate) {
        checkpoint_mark(cmd, key, 'A');   // (RX_VK_CHECKPOINTS: the mesh draw's bits, by its key)
        vkCmdDispatchIndirect(cmd, S.state, static_cast<uint64_t>(m.slot) * kStateBytes + kStateGroups * 4);
    } else {
        checkpoint_mark(cmd, key, 'A');
        vkCmdDispatch(cmd, (b.prims + 63) / 64, 1, 1);
    }
    full_barrier(cmd, "barrier (rt alpha: a mesh draw's bits written)");
    descriptors_disturbed();
    S.st_mesh++;
    if (why) *why = Why::kBits;
    return m.region;
}

void tally(uint8_t mask, const Region& r, Why why) {
    State& S = st();
    if (!S.census.load(std::memory_order_relaxed)) return;   // (no lock a placed instance while the census is off)
    std::lock_guard lk(S.mu);
    if (S.census) S.cls[rt_hit::class_of(mask)][static_cast<size_t>(r ? Why::kBits : why)]++;
}

namespace {
/// The instances' table grown to hold at least `need` records (S.mu held): the old one let go when the frames that read it are
/// done. False when it cannot be made: the table stays as it was
bool grow_table(State& S, uint32_t need) {
    const uint32_t capacity = std::max<uint32_t>(kRecordsMin, need + need / 2);
    VkBuffer table = VK_NULL_HANDLE;
    VmaAllocation memory = nullptr;
    if (!create_device_buffer(static_cast<uint64_t>(capacity) * sizeof(rt_hit::Rec), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              table, memory)) {
        if (!S.told_table) logf("vk: rt alpha: the instances' table was not made for %u instances: the instances past %u have no bits", need, S.table_capacity);
        S.told_table = true;
        return false;
    }
    S.dead.push_back({S.frame, 0, 0, S.table, S.table_memory});
    S.table = table, S.table_memory = memory, S.table_capacity = capacity;
    return true;
}
}   // namespace

bool place(uint32_t instance, const Region& r) {
    if (!r) return false;
    State& S = st();
    std::lock_guard lk(S.mu);
    // (an instance the table cannot hold has no bits this frame: it stays opaque, and no ray reads a record past the table)
    if (!S.ready || (instance >= S.table_capacity && !grow_table(S, instance + 1))) return false;
    rt_hit::set_record(S.records, instance, {r.offset, r.level, r.prims, 0});
    S.st_placed++;
    return true;
}

void flush(VkCommandBuffer cmd, uint32_t instances) {
    State& S = st();
    std::lock_guard lk(S.mu);
    if (!S.ready) return;
    if (!S.jobs.empty()) {
        full_barrier(cmd, "barrier (rt alpha: before the cut-outs' bits)");   // (the game's vertex streams as this frame has them; the rays that read the bits before)
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.pipeline);
        for (const Job& j : S.jobs) {
            const VkDescriptorImageInfo ii{S.sampler, j.view, VK_IMAGE_LAYOUT_GENERAL};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstBinding = 0, w.descriptorCount = 1, w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w.pImageInfo = &ii;
            vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 1, &w);
            vkCmdPushConstants(cmd, S.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof j.push, &j.push);
            rt_mark(cmd, "rt alpha: the cut-outs' bits");   // (RX_VK_CHECKPOINTS: named in a lost device's report)
            vkCmdDispatch(cmd, (j.push.count + 63) / 64, 1, 1);
        }
        descriptors_disturbed();   // (the push constants are ours now: the next dispatch pushes all of its own again)
        S.jobs.clear();
    }
    // (the table holds every instance place() gave bits; past it, none has any: their records are not written)
    if (instances > S.table_capacity) grow_table(S, instances);
    instances = std::min(instances, S.table_capacity);
    if (instances) {
        S.records.resize(instances);
        full_barrier(cmd, "barrier (rt alpha: before the instances' table)");   // (the rays of the frames before have read it)
        for (uint32_t at = 0; at < instances; at += kRecordsMin) {   // (65536 bytes an update at most)
            const uint32_t n = std::min<uint32_t>(kRecordsMin, instances - at);
            vkCmdUpdateBuffer(cmd, S.table, static_cast<uint64_t>(at) * sizeof(rt_hit::Rec), static_cast<uint64_t>(n) * sizeof(rt_hit::Rec),
                              &S.records[at]);
        }
    }
    S.st_frames++;
    if (S.st_frames % 600 == 0) {
        logf("vk: rt alpha: %zu sets of bits (%u of %u KB), in the last %llu frames %llu baked (%llu triangles; %llu as memory was written, %llu as textures were made again), %llu instances with bits, %llu mesh draws' bits made, %llu waiting",
             S.entries.size(), S.arena.used() / 256, S.arena.total() / 256, static_cast<unsigned long long>(S.st_frames), static_cast<unsigned long long>(S.st_baked),
             static_cast<unsigned long long>(S.st_tris), static_cast<unsigned long long>(S.st_rewritten),
             static_cast<unsigned long long>(S.st_retextured), static_cast<unsigned long long>(S.st_placed), static_cast<unsigned long long>(S.st_mesh), static_cast<unsigned long long>(S.st_waiting));
        S.st_baked = S.st_tris = S.st_placed = S.st_waiting = S.st_frames = S.st_rewritten = S.st_retextured = S.st_mesh = 0;
    }
    if (S.census && S.st_census_frames++ >= 599) {
        // (a frame's mean of the instances placed, by class: how many, how many with bits, and the rest by what kept them from having any)
        const double f = static_cast<double>(S.st_census_frames);
        char line[1800];
        int n = snprintf(line, sizeof line, "vk: rt alpha census: instances a frame over %.0f frames:", f);
        for (size_t c = 0; c < kClasses && n < 1500; c++) {
            uint64_t all = 0;
            for (const uint64_t v : S.cls[c]) all += v;
            if (!all) continue;
            n += snprintf(line + n, sizeof line - n, " %s %.1f (", kClassNames[c], static_cast<double>(all) / f);
            bool first = true;
            for (size_t w = 0; w < static_cast<size_t>(Why::kCount) && n < 1700; w++) {
                if (!S.cls[c][w]) continue;
                n += snprintf(line + n, sizeof line - n, "%s%.1f %s", first ? "" : ", ", static_cast<double>(S.cls[c][w]) / f, kWhyNames[w]);
                first = false;
            }
            n += snprintf(line + n, sizeof line - n, ");");
        }
        logf("%s", line);
        size_t churning = 0;
        for (const auto& kv : S.meshes) churning += kv.second.churn;
        logf("vk: rt alpha census: baked in those frames: cut-outs %llu triangles = %llu micro-triangles (%llu sets a level finer than %u); mesh cards: %llu captures asked for "
             "bits, %llu baked (%llu triangles = %llu micro-triangles, at level %u or 4), %llu reused (their coordinates the same as at the bake), %zu of %zu draws "
             "churning (baked again on most captures: level 4); the arena %u of %u KB",
             static_cast<unsigned long long>(S.st_tris_census), static_cast<unsigned long long>(S.st_micro), static_cast<unsigned long long>(S.st_fine), kLevel,
             static_cast<unsigned long long>(S.st_mesh_asked), static_cast<unsigned long long>(S.st_mesh_baked), static_cast<unsigned long long>(S.st_mesh_tris),
             static_cast<unsigned long long>(S.st_mesh_micro), kMeshLevel, static_cast<unsigned long long>(S.st_mesh_reused), churning, S.meshes.size(),
             S.arena.used() / 256, S.arena.total() / 256);
        std::memset(S.cls, 0, sizeof S.cls);
        S.st_micro = S.st_mesh_tris = S.st_mesh_micro = S.st_fine = S.st_tris_census = S.st_mesh_asked = S.st_mesh_baked = S.st_mesh_reused = 0;
        S.st_census_frames = 0;
    }
}

const uint32_t* refl_lookup(bool views, bool fetch, size_t* words) {
    const auto pick = [&](const uint32_t* code, size_t bytes) {
        *words = bytes / 4;
        return code;
    };
    if (views) return fetch ? pick(BUILTIN_SPV_ARGS(RT_REFL_LOOKUP_ALPHA_FETCH_VIEWS_FRAG_SPV))
                            : pick(BUILTIN_SPV_ARGS(RT_REFL_LOOKUP_ALPHA_VIEWS_FRAG_SPV));
    return fetch ? pick(BUILTIN_SPV_ARGS(RT_REFL_LOOKUP_ALPHA_FETCH_FRAG_SPV))
                 : pick(BUILTIN_SPV_ARGS(RT_REFL_LOOKUP_ALPHA_FRAG_SPV));
}
const uint32_t* debug_shader(bool fetch, bool rgba, size_t* words) {
    if (rgba) {
        *words = (fetch ? BUILTIN_SPV(RT_SCENE_DEBUG_ALPHA_FETCH_RGBA_COMP_SPV).size : BUILTIN_SPV(RT_SCENE_DEBUG_ALPHA_RGBA_COMP_SPV).size) / 4;
        return fetch ? BUILTIN_SPV(RT_SCENE_DEBUG_ALPHA_FETCH_RGBA_COMP_SPV).code : BUILTIN_SPV(RT_SCENE_DEBUG_ALPHA_RGBA_COMP_SPV).code;
    }
    *words = (fetch ? BUILTIN_SPV(RT_SCENE_DEBUG_ALPHA_FETCH_COMP_SPV).size : BUILTIN_SPV(RT_SCENE_DEBUG_ALPHA_COMP_SPV).size) / 4;
    return fetch ? BUILTIN_SPV(RT_SCENE_DEBUG_ALPHA_FETCH_COMP_SPV).code : BUILTIN_SPV(RT_SCENE_DEBUG_ALPHA_COMP_SPV).code;
}
const uint32_t* ao_shader(size_t* words) {
    *words = BUILTIN_SPV(RT_AO_TRACE_RQ_ALPHA_COMP_SPV).size / 4;
    return BUILTIN_SPV(RT_AO_TRACE_RQ_ALPHA_COMP_SPV).code;
}
const uint32_t* gi_shader(bool fetch, size_t* words) {
    *words = (fetch ? BUILTIN_SPV(RT_GI_TRACE_ALPHA_FETCH_COMP_SPV).size : BUILTIN_SPV(RT_GI_TRACE_ALPHA_COMP_SPV).size) / 4;
    return fetch ? BUILTIN_SPV(RT_GI_TRACE_ALPHA_FETCH_COMP_SPV).code : BUILTIN_SPV(RT_GI_TRACE_ALPHA_COMP_SPV).code;
}

VkBuffer table() {
    State& S = st();
    std::lock_guard lk(S.mu);
    return S.table;
}
VkBuffer bits() {
    State& S = st();
    std::lock_guard lk(S.mu);
    return S.bits;
}

}   // namespace mkwvk::rt::hit

// (TexelDesc) vk_draw.cpp build_descriptors' texel, sampled and storage-image part, its tail, and push_constants, cut from the
// sources (tests/test_null_descriptors.py, test_texel_views_plan.py and test_null_layout_push.py fill the markers), run over
// programs and resolutions read from stdin. Compiled twice: as the tree has it, and with -DBASE over the B2 cut (no stand-ins, no
// plans, no presence), so that a check can compare the two outputs byte for byte. Prints JSON lines.
//
// stdin, one command a line:
//   mode made 0|1 | mode gate 0|1 | mode zero_missing 0|1 | mode sampled_missing 0|1
//   program NAME compute|graphics|fallback WORDS     a program (and select it); WORDS: its presence_words
//   stage VKSTAGE                                     compute, vertex, fragment, task_cs, mesh_cs, generated_vertex
//   tb COUNT | ib COUNT FORMAT INTEGER | tex COUNT TYPE DEPTH INTEGER MS TABLE | img COUNT TYPE FORMAT INTEGER WRITTEN
//   answer STAGE tb|ib DESC TYPE | seg STAGE tb|ib DESC PIECES
//   el STAGE tb|ib|tex|img DESC K SPEC               the element's resolution (default: a real one)
//   select NAME | build | push draw|dispatch|fallback
// A texel SPEC: unbound, unresolved, fmt:<VkFormat>[:fail|:pieces-fail]; sampled: unbound, unresolved, ok, ok:nosampler,
// depthcolor (a table entry naming a colour texture for a depth comparison); storage image: unbound, noview, ok.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <compare>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <unordered_set>
#include <vector>

#include "texel_codec.h"   // (the generated cut: Shader's enums, Eden's codecs, the renderer's plan)
#ifndef BASE
#include "null_dummies.h"
#define LS_MAC_PATHS 1   // (gpu/vk/mac_paths.h: the macOS paths this models, as an Apple build has them)
constexpr bool kMacPaths = true;
#endif

namespace Shader {
/* DESCRIPTORS */
struct Info {
    std::vector<TextureBufferDescriptor> texture_buffer_descriptors;
    std::vector<ImageBufferDescriptor> image_buffer_descriptors;
    std::vector<TextureDescriptor> texture_descriptors;
    std::vector<ImageDescriptor> image_descriptors;
    std::vector<int> storage_buffers_descriptors;
    bool uses_global_memory = false;
};
namespace Backend::SPIRV {
/* PUSH OFFSETS */
}
} // namespace Shader

namespace mkwvk {
#define FINE_SCOPE(x)
#define FINE_N(x, n)
struct NvnState {};
struct Stage {
    int nvn_stage = 0;
    VkShaderStageFlagBits vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
    Shader::Info info;
};
struct SegSig {
    struct Entry {
        uint16_t stage = 0;
        Shader::SegEntry e;
    };
    std::vector<Entry> entries;
    uint64_t hash = 0;
};
struct Program {
    uint64_t key = 0;
    bool compute = false;
    std::vector<Stage> stages;
    struct Answer {
        uint16_t stage, desc;
        uint8_t type;
        bool image = false;
    };
    static constexpr uint16_t kTexelAnswer = 0x8000;
    std::vector<Answer> answers;
    SegSig seg;
    uint16_t presence_words = 0;
    VkPipelineLayout layout = reinterpret_cast<VkPipelineLayout>(0x77);
    VkShaderStageFlags push_stages = VK_SHADER_STAGE_ALL;
    bool uses_push = true, uses_render_area = false, fallback = false, fallback_task = false, draw_base = false;
};
struct Texture {
    uint32_t id = 0;
    VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    uint64_t gpu = 0;
    uint32_t width = 1, height = 1, depth = 1, layers = 1, levels = 1;
    bool sparse = false, gpu_written = false;
    VkImage image = VK_NULL_HANDLE;
};
struct Targets { uint32_t width = 64, height = 64; int n = 0; };
struct nvn_tex { uint64_t gpu = 0; struct { uint32_t width = 16; } d; int nf = 0; };
struct nvn_view { int format = 0; };
enum class ViewUse { Sample, Attachment, Storage };
struct {
    bool null_descriptor = false;
    VkPhysicalDeviceFeatures features{};
    struct {
        bool typeless_int_view = false;
    } policy;
} dev;
struct ParLock {};
enum { log_error = 1 };
std::vector<std::string> errors;
void logf(const char*, ...) {}
void logf_at(int, const char* f, ...) {
    char b[1024];
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof b, f, a);
    va_end(a);
    errors.push_back(b);
}
bool env_on(const char*) { return false; }

// ---- named handles: every view, image view and sampler the model gives is a name, printed as it ----
std::vector<std::string> names{"null"};
template <class H> H named(const std::string& n) {
    for (size_t i = 0; i < names.size(); i++)
        if (names[i] == n) return reinterpret_cast<H>(i);
    names.push_back(n);
    return reinterpret_cast<H>(names.size() - 1);
}
template <class H> std::string name_of(H h) {
    const size_t i = reinterpret_cast<size_t>(h);
    return i < names.size() ? names[i] : "?" + std::to_string(i);
}

// ---- the model: programs, elements and how each resolves ----
std::map<std::string, Program> programs;
Program* current = nullptr;
struct Key {
    uint16_t stage;
    int kind;   // 0 texel uniform, 1 texel storage, 2 sampled, 3 storage image
    uint32_t desc, k;
    auto operator<=>(const Key&) const = default;
};
std::map<Key, std::string> specs;
std::vector<Key> handles{Key{}};   // (handle id - 1)
bool made = true, gate = true, zero_missing = false, sampled_missing = false;
int stand_in_missing_calls = 0;
const Program* building = nullptr;
template <class D> Key locate(const Stage& st, const D& d, uint32_t k) {
    const Program& p = *building;
    const uint16_t stage = (uint16_t)(&st - p.stages.data());
    const Shader::Info& i = st.info;
    const void* a = &d;
    for (size_t x = 0; x < i.texture_buffer_descriptors.size(); x++) if (a == &i.texture_buffer_descriptors[x]) return {stage, 0, (uint32_t)x, k};
    for (size_t x = 0; x < i.image_buffer_descriptors.size(); x++) if (a == &i.image_buffer_descriptors[x]) return {stage, 1, (uint32_t)x, k};
    for (size_t x = 0; x < i.texture_descriptors.size(); x++) if (a == &i.texture_descriptors[x]) return {stage, 2, (uint32_t)x, k};
    for (size_t x = 0; x < i.image_descriptors.size(); x++) if (a == &i.image_descriptors[x]) return {stage, 3, (uint32_t)x, k};
    std::abort();
}
std::string spec_of(const Key& key) {
    const auto it = specs.find(key);
    if (it != specs.end()) return it->second;
    return key.kind < 2 ? std::string("fmt:") + std::to_string((int)VK_FORMAT_R32_UINT) : "ok";
}
uint32_t handle_for(const Key& key) {
    const std::string spec = spec_of(key);
    if (spec == "unbound") return 0;
    uint32_t id = 0;
    for (size_t i = 1; i < handles.size(); i++)
        if (handles[i] == key) id = (uint32_t)i;
    if (!id) handles.push_back(key), id = (uint32_t)handles.size() - 1;
    return id | (spec == "ok:nosampler" ? 2u : 1u) << 20;   // (bits 20 on: the sampler id sampler_for gets)
}
template <class D> uint32_t handle_of(const NvnState&, const Stage& st, const D& d, uint32_t k) { return handle_for(locate(st, d, k)); }
void stage_handles(const NvnState&, const Stage& st, uint32_t program, uint32_t count, uint32_t* out, uint64_t = 0) {
    const uint16_t stage = (uint16_t)(&st - building->stages.data());
    for (uint32_t k = 0; k < count; k++) out[k] = handle_for({stage, 2, program, k});   // (a table's handle_program: its index)
}
const Key& key_of(uint32_t handle) { return handles.at(handle & 0xFFFFF); }
void desc_fp_note(uint32_t) {}
bool handle_is_storage_pointer(const Shader::Info&, const Shader::TextureDescriptor&, uint32_t) { return false; }
bool texture_of(int id, nvn_tex* t, nvn_view*, bool* has_view) {
    const std::string spec = spec_of(handles.at(id));
    if (spec == "unresolved") return false;
    t->nf = std::atoi(spec.c_str() + 4), t->gpu = 0x10000ull * id, *has_view = false;
    return true;
}
int view_nvn_format(const nvn_tex* t, const nvn_view*) { return t->nf; }
struct VkFormatInfo { VkFormat format; };
VkFormatInfo vk_format(int nf) { return {(VkFormat)nf}; }
static const std::pair<int, uint64_t> kFeatures[] = {
/* FEATURES */
};
VkFormatFeatureFlags texel_buffer_features(VkFormat f) {
    for (const auto& [v, flags] : kFeatures)
        if (v == (int)f) return (VkFormatFeatureFlags)flags;
    return 0;
}
bool texel_codecs_on() { return gate; }
std::vector<std::string> plan_calls;
bool in_native = false;
#ifndef BASE
texel_codec::Plan texel_plan(VkFormat native, Shader::ImageFormat declared, bool storage);
/* TEXEL PLAN */
texel_codec::Plan texel_plan(VkFormat native, Shader::ImageFormat declared, bool storage) {
    const texel_codec::Plan p = texel_plan_real(native, declared, storage);
    if (!in_native) plan_calls.push_back("plan " + std::to_string((int)native) + " " + std::to_string((int)declared) + " " + std::to_string(storage) + " -> " + std::to_string((int)p.view) + " " + std::to_string((int)p.codec));
    return p;
}
texel_codec::Plan texel_plan_native(VkFormat native, Shader::ImageFormat declared, bool storage) {
    in_native = true;
    const texel_codec::Plan p = texel_plan_native_real(native, declared, storage);
    in_native = false;
    plan_calls.push_back("native " + std::to_string((int)native) + " " + std::to_string((int)declared) + " " + std::to_string(storage) + " -> " + std::to_string((int)p.view) + " " + std::to_string((int)p.codec));
    return p;
}
#endif
bool fails(const std::string& spec, const char* what) { return spec.find(what) != std::string::npos; }
std::string id_of(const nvn_tex* t) { return std::to_string(t->gpu / 0x10000); }
#ifndef BASE
VkBufferView texel_zero_view(VkFormat f, bool storage) {
    if (!made || zero_missing) return VK_NULL_HANDLE;   // (no stand-ins: production's texel_zero_buffer is not made)
    return named<VkBufferView>("zero:" + std::to_string((int)f) + (storage ? ":s" : ":u"));
}
VkBufferView texel_buffer_view(const nvn_tex* t, const nvn_view*, bool storage, const texel_codec::Plan& plan) {
    if (plan.zero) return texel_zero_view(plan.view, storage);
    if (fails(spec_of(handles.at(t->gpu / 0x10000)), ":fail")) return VK_NULL_HANDLE;
    return named<VkBufferView>("view:" + id_of(t) + ":" + std::to_string((int)plan.view) + (storage ? ":s" : ":u"));
}
std::vector<std::string> piece_calls;
bool texel_piece_views(const nvn_tex* t, const nvn_view*, bool storage, const texel_codec::Plan& plan, uint32_t pieces, VkBufferView* out) {
    piece_calls.push_back(id_of(t) + " " + std::to_string(pieces));
    const bool fail = fails(spec_of(handles.at(t->gpu / 0x10000)), ":pieces-fail");
    for (uint32_t i = 0; i < pieces; i++) {
        out[i] = named<VkBufferView>("piece:" + id_of(t) + ":" + std::to_string(i) + "/" + std::to_string(pieces) + ":" +
                                     std::to_string((int)plan.view) + (storage ? ":s" : ":u"));
        if (fail && i == 1) return false;   // (a failure after part of the array was written: the caller must not keep it)
    }
    return !fail;
}
#else
VkBufferView texel_buffer_view(const nvn_tex* t, const nvn_view*, bool storage) {   // (B2's: the format's own view)
    if (fails(spec_of(handles.at(t->gpu / 0x10000)), ":fail")) return VK_NULL_HANDLE;
    return named<VkBufferView>("view:" + id_of(t) + ":" + std::to_string(t->nf) + (storage ? ":s" : ":u"));
}
#endif
// (the sampled and storage-image loops' world)
thread_local bool upload_defer_ok = false;
thread_local VkFormat last_view_format = VK_FORMAT_UNDEFINED;
Texture* trace_tex_hit = nullptr;
int64_t st_dummy_textures = 0;
bool dump_on() { return false; }
bool probe_on() { return false; }
void dump_input(char, uint32_t, uint32_t, const Texture*) {}
bool trace_tex_wanted(const Texture*) { return false; }
bool log_img_wanted(uint64_t) { return false; }
bool dump_sampled_wanted(uint64_t) { return false; }
int dump_seq() { return 0; }
uint64_t watch_prog() { return 0; }
void watch_note(const char*, ...) {}
std::vector<const Texture*>& draw_sampled() { static std::vector<const Texture*> v; return v; }
std::vector<Texture*>& dump_sampled() { static std::vector<Texture*> v; return v; }
struct DumpWritten { Texture* tex; uint32_t level; };
std::vector<DumpWritten>& dump_written() { static std::vector<DumpWritten> v; return v; }
void texture_written(Texture*, const char*) {}
bool is_depth_format(VkFormat f) { return f == VK_FORMAT_D32_SFLOAT; }
std::map<uint32_t, Texture> textures;
VkImageView texture_view_of(uint32_t handle, VkImageViewType vt, ViewUse use, VkFormat, Texture** tex, uint32_t* level = nullptr) {
    if (level) *level = 0;
    const Key& key = key_of(handle);
    const std::string spec = spec_of(key);
    if (spec == "unresolved" || spec == "noview") return VK_NULL_HANDLE;
    Texture& t = textures[handle & 0xFFFFF];
    t.id = handle & 0xFFFFF;
    // (a depth descriptor's texture is a depth one, unless the spec names a colour texture for it: depthcolor)
    const bool depth = key.kind == 2 && building->stages[key.stage].info.texture_descriptors[key.desc].is_depth && spec != "depthcolor";
    t.format = depth ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    last_view_format = t.format;
    *tex = &t;
    return named<VkImageView>(std::string(use == ViewUse::Storage ? "image:storage:" : "image:sampled:") + std::to_string(t.id) + ":vt" + std::to_string((int)vt));
}
VkSampler sampler_for(int id, bool compare, bool = false) {
    if (id == 2) return VK_NULL_HANDLE;   // (sampler_make failed)
    return named<VkSampler>(std::string("sampler:game:") + std::to_string(id) + (compare ? ":compare" : ""));
}

// (the texture descriptor memo, tex_desc_memo.h: off here (mode 0), only compiled; and what its branches name)
constexpr int tex_desc_memo_mode = 0;
struct {
    std::atomic<bool> watching{false};
} sampler_book;
namespace tex_desc_memo {
struct State {
    VkSampler zero_sampler[2]{};
};
struct Entry {};
struct HitResult {
    VkDescriptorImageInfo img{};
    const Texture* sampled_tex = nullptr;
    Texture* depth_tex = nullptr;
    uint64_t fp_word = 0;
    bool fp_dummy = false, nonzero_dummy = false;
};
struct PeekResult {
    bool hit = false;
    const Texture* tex = nullptr;
    uint32_t tex_epoch = 0;
};
template <class... A> bool lookup(A&&...) { return false; }
template <class... A> PeekResult peek(A&&...) { return {}; }
template <class... A> void store(A&&...) {}
template <class... A> void sync_generations(A&&...) {}
template <class... A> bool c2_can_read(A&&...) { return false; }
template <class... A> uint32_t c2_handle_of(A&&...) { return 0; }
}   // namespace tex_desc_memo
tex_desc_memo::State& tex_desc_memo_tls() { static tex_desc_memo::State st; return st; }
void tex_desc_touch_slow(tex_desc_memo::State&, tex_desc_memo::Entry&, uint32_t, bool, uint64_t*) {}
uint64_t registrations_generation() { return 0; }
uint64_t texture_destroy_generation() { return 0; }
uint64_t sampler_registrations_generation() { return 0; }
uint32_t texture_slot_version(int) { return 0; }
uint32_t texture_epoch() { return 0; }
bool desc_span_fast_on() { return false; }
bool desc_fp_on = false;
thread_local bool desc_fp_dummy = false;
std::vector<uint64_t>& desc_fp() { static std::vector<uint64_t> v; return v; }
bool tex_desc_exact_stale = false;
bool texture_still_resolved(uint32_t, uint64_t, uint64_t) { return true; }
VkSampler tex_desc_zero_sampler(bool) { return VK_NULL_HANDLE; }
uint64_t tex_desc_checks = 0, tex_desc_hits = 0, tex_desc_misses = 0, tex_desc_mismatches = 0;
// (vk_draw.cpp's: a comparison through a view whose format has no depth comparison (only the depth formats here) is not bound)
void guard_depth_comparison(VkImageView& view, Texture*& texture, VkFormat format, bool comparison, bool, uint64_t, uint32_t) {
    if (!comparison || !view || is_depth_format(format)) return;
    view = VK_NULL_HANDLE;
    texture = nullptr;
}
bool is_depth_texture(const Texture* t) { return t && is_depth_format(t->format); }
namespace draw_overhead_lean {
inline bool image_unbindable(const VkDescriptorImageInfo&, bool) { return false; }
}   // namespace draw_overhead_lean
/* VIEW TYPE */
#ifndef BASE
/* NULL DUMMIES STRUCT */
#endif
/* DUMMIES */
/* DESC WRITER */
DescWriter& dw() { static DescWriter w; return w; }
#ifndef BASE
/* GFX PRESENCE */
GfxPresence& gfx_presence_built() { static GfxPresence g; return g; }
GfxPresence& gfx_presence_pushed() { static GfxPresence g; return g; }
#endif

void build_descriptors(const NvnState& s, const Program& p) {
    building = &p;
    DescWriter& out = dw();
    out.reset();
    out.prog = &p;
    out.views.reserve(4096), out.imgs.reserve(4096);   // (build_descriptors' head reserves desc_counts' numbers: B2's lambda needs them)
    uint32_t binding = 0;
    /* WRITE */;
    for (const Stage& st : p.stages) {
        const Shader::Info& info = st.info;
        const int ns = st.nvn_stage;
        (void)ns;
/* LOOPS */
    }
/* TAIL */
}

// ---- push_constants and what it reads ----
using Shader::Backend::SPIRV::MESH_FALLBACK_PUSH_END;
constexpr uint32_t kPushSize = Shader::Backend::SPIRV::MESH_FALLBACK_PUSH_END;
void checkpoint(VkCommandBuffer, const Program&, char) {}
uint64_t memory_guest_pages() { return 0x123456789abcull; }
bool mesh_args_ready() { return false; }
uint64_t mesh_args_address = 0;
thread_local uint64_t fallback_payload_address = 0x1111, fallback_records_address = 0x2222;
thread_local uint64_t fallback_indirect_input = 0x3333;
thread_local uint32_t fallback_draw_id = 0;
thread_local uint32_t fallback_fit_shift = 0;
void frame_overlap_op(bool) {}
struct CmdBound {
    VkPipelineLayout push_layout = VK_NULL_HANDLE;
    VkShaderStageFlags push_stages = 0;
    uint8_t push_data[kPushSize]{};
    bool push_valid = false;
};
CmdBound& bound() { static CmdBound b; return b; }
bool cmd_fast_on() { return false; }   // (MeshCountDraws: pushed at MESH_DRAW_ID_PUSH_OFFSET, 0 for single draws)
std::vector<std::string> pushes;
void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout layout, VkShaderStageFlags stages, uint32_t offset, uint32_t size, const void* data) {
    std::string s = "{\"layout\":" + std::to_string(reinterpret_cast<uintptr_t>(layout)) + ",\"stages\":" + std::to_string(stages) +
                    ",\"offset\":" + std::to_string(offset) + ",\"size\":" + std::to_string(size) + ",\"bytes\":\"";
    char hex[3];
    for (uint32_t i = 0; i < size; i++) std::snprintf(hex, sizeof hex, "%02x", static_cast<const uint8_t*>(data)[i]), s += hex;
    pushes.push_back(s + "\"}");
}
#ifndef BASE
/* PUSH PRESENCE */
#endif
/* PUSH CONSTANTS */

// ---- the driver ----
std::string quote(const std::string& s) { return "\"" + s + "\""; }
void print_build() {
    const DescWriter& out = dw();
    for (const VkWriteDescriptorSet& w : out.writes) {
        std::string items;
        for (uint32_t i = 0; i < w.descriptorCount; i++) {
            if (i) items += ",";
            if (w.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER || w.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER)
                items += quote(name_of(w.pTexelBufferView[i]));
            else
                items += quote(name_of(w.pImageInfo[i].sampler) + "|" + name_of(w.pImageInfo[i].imageView) + "|" +
                               std::to_string((int)w.pImageInfo[i].imageLayout));
        }
        std::printf("WRITE {\"binding\":%u,\"type\":%d,\"count\":%u,\"items\":[%s]}\n", w.dstBinding, (int)w.descriptorType, w.descriptorCount,
                    items.c_str());
    }
#ifndef BASE
    std::string words;
    for (size_t i = 0; i < out.presence.size(); i++) words += (i ? "," : "") + std::to_string(out.presence[i]);
    std::printf("PRESENCE {\"bits\":%u,\"words\":[%s]}\n", out.presence_bits, words.c_str());
    std::string plans, pieces;
    for (size_t i = 0; i < plan_calls.size(); i++) plans += (i ? "," : "") + quote(plan_calls[i]);
    for (size_t i = 0; i < piece_calls.size(); i++) pieces += (i ? "," : "") + quote(piece_calls[i]);
    std::printf("CALLS {\"plans\":[%s],\"pieces\":[%s],\"missing\":%d,\"errors\":%zu}\n", plans.c_str(), pieces.c_str(),
                (int)st_stand_in_missing.load(), errors.size());
    plan_calls.clear(), piece_calls.clear();
#endif
}
Shader::TextureType ttype(int t) { return (Shader::TextureType)t; }
VkShaderStageFlagBits vk_stage(const std::string& s) {
    if (s == "compute" || s == "task_cs" || s == "mesh_cs") return VK_SHADER_STAGE_COMPUTE_BIT;
    if (s == "fragment") return VK_SHADER_STAGE_FRAGMENT_BIT;
    return VK_SHADER_STAGE_VERTEX_BIT;
}
int kind_of(const std::string& k) { return k == "tb" ? 0 : k == "ib" ? 1 : k == "tex" ? 2 : 3; }
void setup_dummies() {
#ifndef BASE
    dummies = NullDummies{};
    dummies.made = made;
    if (!made) return;
    for (uint32_t vt = 0; vt < NullDummies::kViewTypes; vt++) {
        for (uint32_t c = 0; c < NullDummies::kClasses; c++)
            for (int ms = 0; ms < 2; ms++)
                if (null_dummies::sampled_exists((VkImageViewType)vt, (null_dummies::SampledClass)c, ms) && !(sampled_missing && vt == 1 && c == 0))
                    dummies.sampled[vt][c][ms] = named<VkImageView>("dummy:sampled:vt" + std::to_string(vt) + ":c" + std::to_string(c) + ":ms" + std::to_string(ms));
        for (uint32_t f = 0; f < NullDummies::kStorageFormats; f++)
            if (null_dummies::storage_exists((VkImageViewType)vt))
                dummies.storage[vt][f] = named<VkImageView>("dummy:storage:vt" + std::to_string(vt) + ":f" + std::to_string(f));
    }
    dummies.null_sampler = named<VkSampler>("sampler:null");
    dummies.null_compare_sampler = named<VkSampler>("sampler:null_compare");
    dummies.default_sampler = named<VkSampler>("sampler:default");
    dummies.default_compare_sampler = named<VkSampler>("sampler:default_compare");
#endif
}
void run() {
    std::string line;
    const NvnState s;
    Stage* stage = nullptr;
    const auto cmd = reinterpret_cast<VkCommandBuffer>(0x99);
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        std::string op;
        if (!(in >> op) || op[0] == '#') continue;
        if (op == "mode") {
            std::string what;
            int v = 0;
            in >> what >> v;
            if (what == "made") made = v;
            else if (what == "gate") gate = v;
            else if (what == "zero_missing") zero_missing = v;
            else if (what == "sampled_missing") sampled_missing = v;
            dev.null_descriptor = !made;
            setup_dummies();
        } else if (op == "program") {
            std::string name, kind;
            int words = 0;
            in >> name >> kind >> words;
            Program& p = programs[name];
            p = Program{};
            p.key = 0x1000 + programs.size();
            p.compute = kind == "compute";
            p.fallback = kind == "fallback";
            p.presence_words = (uint16_t)words;
            current = &p, stage = nullptr;
        } else if (op == "select") {
            std::string name;
            in >> name;
            current = &programs.at(name);
        } else if (op == "stage") {
            std::string name;
            in >> name;
            current->stages.push_back(Stage{});
            stage = &current->stages.back();
            stage->vk_stage = vk_stage(name);
        } else if (op == "tb") {
            Shader::TextureBufferDescriptor d{};
            in >> d.count;
            d.handle_program = ~0u;
            stage->info.texture_buffer_descriptors.push_back(d);
        } else if (op == "ib") {
            Shader::ImageBufferDescriptor d{};
            int f = 0, integer = 0;
            in >> d.count >> f >> integer;
            d.format = (Shader::ImageFormat)f, d.is_integer = integer, d.is_written = true, d.is_read = true, d.handle_program = ~0u;
            stage->info.image_buffer_descriptors.push_back(d);
        } else if (op == "tex") {
            Shader::TextureDescriptor d{};
            int t = 0, depth = 0, integer = 0, ms = 0, table = 0;
            in >> d.count >> t >> depth >> integer >> ms >> table;
            d.type = ttype(t), d.is_depth = depth, d.is_integer = integer, d.is_multisample = ms;
            d.handle_program = table ? (uint32_t)stage->info.texture_descriptors.size() : ~0u;
            stage->info.texture_descriptors.push_back(d);
        } else if (op == "img") {
            Shader::ImageDescriptor d{};
            int t = 0, f = 0, integer = 0, written = 0;
            in >> d.count >> t >> f >> integer >> written;
            d.type = ttype(t), d.format = (Shader::ImageFormat)f, d.is_integer = integer, d.is_written = written, d.is_read = true;
            d.handle_program = ~0u;
            stage->info.image_descriptors.push_back(d);
        } else if (op == "answer") {
            int st = 0, desc = 0, type = 0;
            std::string kind;
            in >> st >> kind >> desc >> type;
            current->answers.push_back({(uint16_t)st, (uint16_t)(desc | Program::kTexelAnswer), (uint8_t)type, kind == "ib"});
        } else if (op == "seg") {
            int st = 0, desc = 0, pieces = 0;
            std::string kind;
            in >> st >> kind >> desc >> pieces;
            SegSig::Entry e;
            e.stage = (uint16_t)st;
            e.e.kind = kind == "tb" ? Shader::SegEntry::Kind::TexBuf : Shader::SegEntry::Kind::ImgBuf;
            e.e.desc = (uint16_t)desc, e.e.pieces = (uint8_t)pieces;
            current->seg.entries.push_back(e);
            current->seg.hash = 0x5e9;
        } else if (op == "el") {
            int st = 0;
            uint32_t desc = 0, k = 0;
            std::string kind, spec;
            in >> st >> kind >> desc >> k >> spec;
            specs[{(uint16_t)st, kind_of(kind), desc, k}] = spec;
        } else if (op == "clear") {
            specs.clear();
        } else if (op == "build") {
            build_descriptors(s, *current);
            std::printf("BUILD {\"program\":%llu}\n", (unsigned long long)current->key);
            print_build();
        } else if (op == "push") {
            std::string kind;
            in >> kind;
            const Targets at;
            pushes.clear();
            if (kind == "draw") push_constants(cmd, *current, &at);
            else if (kind == "fallback") push_constants(cmd, *current, nullptr, 7);
            else push_constants(cmd, *current, nullptr);
            for (const std::string& q : pushes) std::printf("PUSH %s\n", q.c_str());
            std::printf("PUSHED {\"kind\":\"%s\",\"count\":%zu}\n", kind.c_str(), pushes.size());
        }
    }
}
} // namespace mkwvk

int main() {
    mkwvk::dev.features.shaderStorageImageReadWithoutFormat = mkwvk::dev.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    mkwvk::setup_dummies();
    mkwvk::run();
    return 0;
}

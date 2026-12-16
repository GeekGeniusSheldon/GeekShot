// The pipeline state list's version 2 records are the same on every GPU (vk_draw.cpp, vk_texture.cpp, vk_shader.cpp,
// vk_formats.cpp, cut) on two made-up GPUs: A samples ASTC and has mesh shaders, B decodes ASTC and runs mesh programs as
// the compute fallback. Targets mapped as a draw maps them; mesh records equal; v1 and v2 lists read (HOS_SCENE_RGBA16F).

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include "check.h"
#include "gpu/render/nvn_api.h"
#include "gpu/vk/draw_key.h"
#include "std_all.h"
#include <iterator>
#include "gpu/vk/compat/longshot_env.h"
#include "settings_stand_in.h"
bool gpu_b = false;
struct { void* physical = (void*)1; bool maintenance5 = false; } dev;
static void vkGetPhysicalDeviceFormatProperties(void*, VkFormat f, VkFormatProperties* p) {
    *p = {};
    const bool astc = f >= VK_FORMAT_ASTC_4x4_UNORM_BLOCK && f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK;
    if (astc) { if (!gpu_b) p->optimalTilingFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT; return; }
    p->optimalTilingFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                               VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
}
static VkFormatProperties format_props(VkFormat f) { VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(nullptr, f, &p); return p; }
struct VkFormatInfo { VkFormat format; bool astc; int block_w, block_h; };
namespace { bool astc_native() { VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(nullptr, VK_FORMAT_ASTC_4x4_UNORM_BLOCK, &p);
    return p.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT; } }
enum class ViewUse { Sample, Attachment, Storage };
struct Texture { int nvn_format = 0; };
struct Stage { VkShaderStageFlagBits vk_stage; };
struct Program {
    bool mesh = false, fallback = false;
    VkPrimitiveTopology fallback_topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    std::vector<Stage> stages;
    struct Answer { uint16_t stage, desc; uint8_t type; bool image = false; };
    std::vector<Answer> answers;
    uint64_t variant = 0;
    struct { uint64_t hash = 0; } seg;   // (a segmented variant's signature: none here)
};
namespace Shader { enum class AttributeType : uint8_t { Float, SignedInt, UnsignedInt, Disabled }; }
static uint64_t seg_variant(uint64_t plain, uint64_t seg_hash) { return seg_hash ? plain ^ seg_hash ^ (1ull << 63) : plain; }   // (no segmented variant here)
#include "cut/portable_astc.inc"
namespace {
#include "cut/portable_r5g5.inc"
}
#include "cut/portable_formats.inc"
#include "cut/portable_scene_view.inc"
#include "cut/portable_texture.inc"
#include "cut/portable_answers.inc"
namespace {
#include "cut/portable_generated.inc"
}
#include "cut/portable_shaders.inc"
#include "cut/key_targets.inc"
;
#include "cut/portable_types.inc"
constexpr VkPrimitiveTopology kMeshDrawTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
#include "cut/portable_topology.inc"
#include "cut/state_targets_ok.inc"
#include "cut/state_recs.inc"
#include "cut/portable_states.inc"
#include "cut/state_list_read.inc"
static VkFormat drawn(int tex_nvn, int view_nvn) {
    const VkFormatInfo fi = vk_format(tex_nvn);
    if (fi.format == VK_FORMAT_UNDEFINED) return VK_FORMAT_UNDEFINED;
    int from = 0;
    const VkFormat image = image_format_of(widened(fi.format, &from), fi.astc);
    return view_format_of(image, fi.astc, false, view_nvn, ViewUse::Attachment, VK_FORMAT_UNDEFINED);
}
static Program mesh_program(bool fallback) {
    Program p;
    p.mesh = !fallback, p.fallback = fallback, p.fallback_topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    p.stages = fallback ? std::vector<Stage>{{VK_SHADER_STAGE_COMPUTE_BIT}, {VK_SHADER_STAGE_COMPUTE_BIT}, {VK_SHADER_STAGE_VERTEX_BIT},
                                             {VK_SHADER_STAGE_FRAGMENT_BIT}}
                        : std::vector<Stage>{{VK_SHADER_STAGE_TASK_BIT_EXT}, {VK_SHADER_STAGE_MESH_BIT_EXT}, {VK_SHADER_STAGE_FRAGMENT_BIT}};
    const uint16_t frag = fallback ? 3 : 2;
    p.answers = {{1, 0, 1}, {frag, 0, 2}, {frag, 1, 0x81}, {frag, 2, 0, true}};
    p.variant = answers_hash(p);
    return p;
}
static uint32_t pack(const Program::Answer& a) { return (uint32_t)a.stage << 28 | (uint32_t)a.desc << 12 | (a.image ? 1u : 0u) << 8 | a.type; }
static StateRec2 record2(const Program& p) {
    StateRec2 r{};
    r.code[0] = 0x11, r.code[1] = 0x22, r.code[2] = 0x33;
    r.mesh = 1, r.topo = kMeshDrawTopology, r.n = 2, r.samples = 1, r.has_depth = 1, r.depth_nvn = NVN_FORMAT_DEPTH24_STENCIL8;
    r.color_nvn[0] = r.view_nvn[0] = NVN_FORMAT_R11G11B10F;
    r.color_nvn[1] = r.view_nvn[1] = 0x79;
    const std::vector<Program::Answer> a = answers_portable(p);
    r.nanswers = (uint32_t)a.size();
    for (size_t i = 0; i < a.size(); i++) r.answers[i] = pack(a[i]);
    r.variant = portable_variant(p);
    return r;
}
static Program a, b;
static StateRec2 ra;
static StateRec v1, native;

TEST_CASE("targets, mesh records and v1 records are the same on both GPUs") {
    for (int b = 0; b < 2; b++) {
        gpu_b = b;
        for (int f = 0; f < 0x100; f++) CHECK(drawn(f, f) == attachment_format(f, f));
        CHECK(attachment_format(NVN_FORMAT_RGBA8, NVN_FORMAT_RGBA8_SRGB) == VK_FORMAT_R8G8B8A8_SRGB);
        CHECK(attachment_format(NVN_FORMAT_RGB8, NVN_FORMAT_RGB8) == VK_FORMAT_R8G8B8A8_UNORM);   // (widened)
        CHECK(attachment_format(NVN_FORMAT_DEPTH24_STENCIL8, NVN_FORMAT_DEPTH24_STENCIL8) == VK_FORMAT_D24_UNORM_S8_UINT);
    }
    gpu_b = false; CHECK(attachment_format(0x79, 0x79) == VK_FORMAT_UNDEFINED);
    gpu_b = true; CHECK(attachment_format(0x79, 0x79) == VK_FORMAT_R8G8B8A8_UNORM);
    a = mesh_program(false), b = mesh_program(true);
    CHECK(a.variant != b.variant);   // (each GPU's own variants differ: the stages are numbered differently)
    CHECK((portable_variant(a) == portable_variant(b) && portable_variant(a) == a.variant));
    ra = record2(a);
    const StateRec2 rb = record2(b);
    CHECK(std::memcmp(&ra, &rb, sizeof ra) == 0);
    for (const Program* p : {&a, &b}) {
        const std::vector<Program::Answer> here = answers_here(*p, answers_portable(*p));
        CHECK(here.size() == p->answers.size());
        for (size_t i = 0; i < here.size(); i++) CHECK((here[i].stage == p->answers[i].stage && here[i].desc == p->answers[i].desc));
        CHECK(answers_hash_of(here) == p->variant);
    }
    CHECK(pipeline_topology(a, (VkPrimitiveTopology)ra.topo) == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    CHECK(pipeline_topology(b, (VkPrimitiveTopology)ra.topo) == VK_PRIMITIVE_TOPOLOGY_POINT_LIST);
    for (int g = 0; g < 2; g++) {
        gpu_b = g;
        StateRec r{};
        CHECK(state_v2_resolve(ra, r));
        CHECK(r.color_format[0] == VK_FORMAT_B10G11R11_UFLOAT_PACK32);
        CHECK(r.color_format[1] == (g ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_UNDEFINED));
        CHECK((r.depth_format == VK_FORMAT_D24_UNORM_S8_UINT && r.has_depth == 1 && r.n == 2));
        CHECK((r.variant == ra.variant && r.mesh == 1 && r.nanswers == 4));
        CHECK(r.color_types[0] == (uint8_t)Shader::AttributeType::Float);
    }
    { StateRec2 v = ra; v.n = 1; v.color_nvn[0] = v.view_nvn[0] = NVN_FORMAT_RGBA8UI; StateRec r{};
      CHECK((state_v2_resolve(v, r) && r.color_types[0] == (uint8_t)Shader::AttributeType::UnsignedInt)); }
    { StateRec2 v = ra; v.nanswers = 25; StateRec r; CHECK(!state_v2_resolve(v, r)); v = ra; v.n = 9; CHECK(!state_v2_resolve(v, r)); }
    v1 = {};
    v1.code[0] = 0x11, v1.code[1] = 0x22, v1.code[2] = 0x33, v1.mesh = 1, v1.topo = VK_PRIMITIVE_TOPOLOGY_POINT_LIST, v1.samples = 1;
    v1.variant = b.variant, v1.nanswers = 4;
    for (size_t i = 0; i < 4; i++) v1.answers[i] = pack(b.answers[i]);
    native = v1;
    native.topo = kMeshDrawTopology, native.variant = a.variant;
    for (size_t i = 0; i < 4; i++) native.answers[i] = pack(a.answers[i]);
    { StateRec r = v1; CHECK((state_v1_portable(r) && std::memcmp(&r, &native, sizeof r) == 0)); }
    { StateRec r = native; CHECK((state_v1_portable(r) && std::memcmp(&r, &native, sizeof r) == 0)); }   // (A's: as it is)
    { StateRec r = v1; r.nanswers = 0; CHECK(!state_v1_portable(r)); }   // (its answers left out: cannot be told)
}

TEST_CASE("lists of each version through the reader") {
    TempDir tmp;
    const std::string dir = tmp.path.string();
    const struct { const char* env; int hdr, tone; bool promoted; } runs[] = {{nullptr, 2, 1, true}, {"on", 2, 1, true}, {"0", 2, 1, false},
        {"false", 2, 1, false}, {" OFF ", 2, 1, false}, {"no", 2, 1, false}, {nullptr, 1, 1, false}, {nullptr, 2, 0, false}};
    for (const auto& [env, hdr, tone, promoted] : runs) {
    CAPTURE(env);
    CAPTURE(hdr);
    CAPTURE(tone);
    ScopedEnv scene("HOS_SCENE_RGBA16F", env);
    {
        FILE* f = std::fopen((dir + "/v2.bin").c_str(), "wb");
        const uint32_t size = sizeof(StateRec2);
        std::fwrite(kStateMagic2, 8, 1, f), std::fwrite(&size, 4, 1, f), std::fwrite(&ra, sizeof ra, 1, f);
        StateRec2 bad = ra; bad.nquestions = 99; std::fwrite(&bad, sizeof bad, 1, f);
        std::fclose(f);
        int version = 0;
        gpu_b = true;
        mkwvk::test_settings().hdr = hdr, mkwvk::test_settings().hdr_tone_mapper = tone;
        const std::vector<StateRec> got = state_list_read(dir + "/v2.bin", &version);
        CHECK((version == 2 && got.size() == (promoted ? 2u : 1u)));
        StateRec packed{};
        CHECK(state_v2_resolve(ra, packed));
        CHECK(std::memcmp(&got[0], &packed, sizeof packed) == 0);
        if (promoted) {
            StateRec2 live = ra;
            live.color_nvn[0] = NVN_FORMAT_RGBX16F;
            StateRec wide{};
            CHECK(state_v2_resolve(live, wide));
            CHECK(wide.color_format[0] == VK_FORMAT_R16G16B16A16_SFLOAT);
            CHECK(std::memcmp(&got[1], &wide, sizeof wide) == 0);
            const auto key = [](const StateRec& r) {
                mkwvk::KeyInputs k{};
                k.prog = r.code[0], k.variant = r.variant, k.samples = r.samples, k.n = r.n;
                k.depth_format = r.depth_format;
                for (uint32_t i = 0; i < r.n; ++i) k.color_format[i] = r.color_format[i];
                return mkwvk::pipeline_key(k);
            };
            CHECK((key(got[1]) == key(wide) && key(got[0]) != key(wide)));
        }
        StateRec2 ms = ra; ms.samples = 4;
        f = std::fopen((dir + "/ms.bin").c_str(), "wb");
        std::fwrite(kStateMagic2, 8, 1, f), std::fwrite(&size, 4, 1, f), std::fwrite(&ms, sizeof ms, 1, f);
        std::fclose(f);
        const auto multisampled = state_list_read(dir + "/ms.bin");
        CHECK((multisampled.size() == 1 && multisampled[0].samples == 4));
        StateRec2 other = ra; other.n = 1; other.color_nvn[0] = other.view_nvn[0] = NVN_FORMAT_RGBA8;
        f = std::fopen((dir + "/other.bin").c_str(), "wb");
        std::fwrite(kStateMagic2, 8, 1, f), std::fwrite(&size, 4, 1, f), std::fwrite(&other, sizeof other, 1, f);
        std::fclose(f);
        StateRec unchanged{};
        CHECK(state_v2_resolve(other, unchanged));
        const auto unpromoted = state_list_read(dir + "/other.bin");
        CHECK((unpromoted.size() == 1 && std::memcmp(&unpromoted[0], &unchanged, sizeof unchanged) == 0));
    }
    {
        FILE* f = std::fopen((dir + "/v1.bin").c_str(), "wb");
        const uint32_t size = sizeof(StateRec);
        std::fwrite(kStateMagic, 8, 1, f), std::fwrite(&size, 4, 1, f), std::fwrite(&v1, sizeof v1, 1, f);
        std::fclose(f);
        int version = 0;
        const std::vector<StateRec> got = state_list_read(dir + "/v1.bin", &version);
        CHECK((version == 1 && got.size() == 1 && std::memcmp(&got[0], &native, sizeof native) == 0));
    }
    }
}

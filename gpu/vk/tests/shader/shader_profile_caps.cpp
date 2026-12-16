// make_profile (vk_shader.cpp, cut) allows only what the GPU has: SignedZeroInfNanPreserve, denorm modes, 64-bit buffer atomics
// and subgroup operations per stage (VUID-RuntimeSpirv-...-06294/06297/06300/06278/06343); a fresh process a device.
#include "self_run.h"
#include "std_all.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/stage.h"

enum VkShaderStageFlagBits : uint32_t {
    VK_SHADER_STAGE_VERTEX_BIT = 1,
    VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT = 2,
    VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT = 4,
    VK_SHADER_STAGE_GEOMETRY_BIT = 8,
    VK_SHADER_STAGE_FRAGMENT_BIT = 16,
    VK_SHADER_STAGE_COMPUTE_BIT = 32,
    VK_SHADER_STAGE_TASK_BIT_EXT = 64,
    VK_SHADER_STAGE_MESH_BIT_EXT = 128,
    VK_SHADER_STAGE_ALL = 0x7fffffff,
};
using VkShaderStageFlags = uint32_t;
using VkBool32 = uint32_t;
constexpr VkBool32 VK_FALSE = 0;
enum VkShaderFloatControlsIndependence {
    VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_32_BIT_ONLY = 0,
    VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL = 1,
    VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE = 2,
};
constexpr uint32_t VK_DRIVER_ID_AMD_PROPRIETARY = 1, VK_DRIVER_ID_MESA_RADV = 3, VK_DRIVER_ID_MOLTENVK = 14;
#define VK_MAKE_VERSION(major, minor, patch) ((((uint32_t)(major)) << 22U) | (((uint32_t)(minor)) << 12U) | ((uint32_t)(patch)))
struct {
    uint32_t sg32_stages = 0, subgroup_size = 32, subgroup_max = 32, driver_id = 0, max_workgroup_subgroups = 32;
    VkShaderStageFlags subgroup_stages = 0;
    struct {
        VkShaderFloatControlsIndependence denormBehaviorIndependence{}, roundingModeIndependence{};
        VkBool32 shaderSignedZeroInfNanPreserveFloat16{}, shaderSignedZeroInfNanPreserveFloat32{},
            shaderSignedZeroInfNanPreserveFloat64{}, shaderDenormPreserveFloat16{}, shaderDenormPreserveFloat32{},
            shaderDenormPreserveFloat64{}, shaderDenormFlushToZeroFloat16{}, shaderDenormFlushToZeroFloat32{},
            shaderDenormFlushToZeroFloat64{};
    } float_controls;
    struct {
        bool shaderFloat16 = true;
        bool shaderStorageImageArrayNonUniformIndexing = true, shaderUniformTexelBufferArrayNonUniformIndexing = true,
             shaderStorageTexelBufferArrayNonUniformIndexing = true;
        VkBool32 shaderBufferInt64Atomics{};
    } vk12;
    bool float_atomic_add = false;
    // (driverVersion: make_profile's RADV mesh workaround, need_mesh_num_workgroups, reads it)
    struct { uint32_t driverVersion = 0; struct { uint64_t minStorageBufferOffsetAlignment = 16; } limits; } props;
    struct { bool gather_offset = false, warp64 = false, frag_shuffle_fallback = false; } policy;
} dev;
#include "settings_stand_in.h"
#include "cut/subgroup_internal.inc"
static bool texel_codecs_on() { return false; }   // (vk_shader.cpp: no carrier codecs in this check)
#include "cut/subgroup_profiles.inc"

#define REQ(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
static int run_case(const char* spec) {
    using Shader::Stage;
    // (spec "i,f,s": the denorm independence, a mask of the flags the device has (1 signed zero fp16, 2 signed zero fp32, 4 denorm
    // preserve fp32, 8 denorm flush fp32, 16 64-bit buffer atomics) and supportedStages)
    char* at = nullptr;
    const auto independence = VkShaderFloatControlsIndependence(std::strtoul(spec, &at, 0));
    const uint32_t flags = uint32_t(std::strtoul(at + 1, &at, 0));
    dev.subgroup_stages = uint32_t(std::strtoul(at + 1, nullptr, 0));
    auto& fc = dev.float_controls;
    fc.denormBehaviorIndependence = fc.roundingModeIndependence = independence;
    fc.shaderSignedZeroInfNanPreserveFloat16 = (flags & 1) != 0;
    fc.shaderSignedZeroInfNanPreserveFloat32 = (flags & 2) != 0;
    fc.shaderDenormPreserveFloat32 = (flags & 4) != 0;
    fc.shaderDenormFlushToZeroFloat32 = (flags & 8) != 0;
    dev.vk12.shaderBufferInt64Atomics = (flags & 16) != 0;
    const bool modes = independence != VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE;
    const Shader::Profile& p = profile();
    REQ(p.support_fp16_signed_zero_nan_preserve == ((flags & 1) != 0));
    REQ(p.support_fp32_signed_zero_nan_preserve == ((flags & 2) != 0));
    REQ(p.support_fp32_denorm_preserve == (modes && (flags & 4) != 0));
    REQ(p.support_fp32_denorm_flush == (modes && (flags & 8) != 0));
    REQ(p.support_separate_denorm_behavior == (independence == VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL));
    REQ(p.support_int64_atomics == ((flags & 16) != 0));
    const auto has = [&](VkShaderStageFlags bit) { return (dev.subgroup_stages & bit) != 0; };
    REQ(p.SupportsSubgroupStage(Stage::VertexA) == has(VK_SHADER_STAGE_VERTEX_BIT));
    REQ(p.SupportsSubgroupStage(Stage::VertexB) == has(VK_SHADER_STAGE_VERTEX_BIT));
    REQ(p.SupportsSubgroupStage(Stage::TessellationControl) == has(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT));
    REQ(p.SupportsSubgroupStage(Stage::TessellationEval) == has(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT));
    REQ(p.SupportsSubgroupStage(Stage::Geometry) == has(VK_SHADER_STAGE_GEOMETRY_BIT));
    REQ(p.SupportsSubgroupStage(Stage::Fragment) == has(VK_SHADER_STAGE_FRAGMENT_BIT));
    REQ(p.SupportsSubgroupStage(Stage::Compute) == has(VK_SHADER_STAGE_COMPUTE_BIT));
    REQ(p.SupportsSubgroupStage(Stage::Task) == has(VK_SHADER_STAGE_TASK_BIT_EXT));
    REQ(p.SupportsSubgroupStage(Stage::Mesh) == has(VK_SHADER_STAGE_MESH_BIT_EXT));
    // (the compute profile: the mesh fallback runs task and mesh programs as compute shaders, so the compute stage's support)
    const Shader::Profile& c = profile_pinned();
    for (const Stage s : {Stage::Compute, Stage::Task, Stage::Mesh})
        REQ(c.SupportsSubgroupStage(s) == has(VK_SHADER_STAGE_COMPUTE_BIT));
    return 0;
}

TEST_CASE("the shader profile follows the device's float controls, 64-bit atomics and subgroup stages") {
    // (independence 0 32_BIT_ONLY, 1 ALL, 2 NONE; each flag off alone with ALL and with 32_BIT_ONLY)
    std::vector<std::string> cases = {"1,31,0xff", "2,0,0xff", "1,31,0x30", "2,0,0x20", "1,31,0x10", "2,0,0", "2,31,0xff", "0,31,0xff"};
    for (const char* ind : {"1", "0"})
        for (int bit : {1, 2, 4, 8, 16}) cases.push_back(std::string(ind) + "," + std::to_string(31 & ~bit) + ",0xff");
    for (const std::string& c : cases) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(run_case)

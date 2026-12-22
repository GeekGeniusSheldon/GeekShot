// build_graphics (vk_draw.cpp) with pipeline creation intercepted: the mesh fallback's vertex stage reads records by
// vertex index, with no vertex bindings, so it must not ask for dynamic binding stride (VUID-vkCmdDrawIndirect-pStrides-
// 04913) but keeps dynamic topology and primitive restart; ordinary vertex input keeps all three, native mesh none. And the
// draw's pipeline and vertex binds replayed for ordinary, fallback and ordinary draws with the same buffers.
#define _CRT_SECURE_NO_WARNINGS
#include "check.h"
#include "settings_stand_in.h"
#include <vulkan/vulkan.h>
#include "std_all.h"
#include <utility>
#include "compat/longshot_env.h"

// Only the collaborators outside pipeline-state construction are stood in.
namespace Shader {
struct Info {
    struct Loads {
        uint32_t mask = 0;
        bool Generic(uint32_t i) const { return (mask & (1u << i)) != 0; }
    } loads;
};
}
struct Stage {
    VkShaderStageFlagBits vk_stage;
    VkShaderModule module = VK_NULL_HANDLE;
    Shader::Info info{};
};
struct Program {
    uint64_t key = 1;
    bool mesh = false, fallback = false;
    std::vector<Stage> stages;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderStageFlags push_stages = 0;
};
constexpr uint32_t kPushSize = 128;   // (vk_draw.cpp's is the SPIR-V back end's: no push is made here)
bool cmd_fast_on() { return true; }   // (RX_VK_CMD_FAST, as shipped)
bool program_modules_dropped(const Program&) { return false; }
// Plain fields model the state consumed below; NVN's packed command ABI is not under test.
struct nvn_va_st { uint32_t fmt = 0, stream = 0, offset = 0; };
struct nvn_blend_st { uint32_t src_rgb = 0, dst_rgb = 0, eq_rgb = 0, src_a = 0, dst_a = 0, eq_a = 0; };
struct NvnState {
    nvn_va_st vattr[16]{};
    int nvattr = 0;
    struct Stream { uint32_t stride = 0, divisor = 0; } vstream[16];
    struct Buffer { uint64_t address = 0, size = 0; } vbuf[16];
    bool depth_clamp = false;
    struct { uint32_t mode = 2; } poly;
    struct { bool a2c = false; } ms;
    struct { uint32_t blend_en = 0; } color;
    nvn_blend_st blend[8]{};
};
struct Texture;
#include "cut/pstate_targets.inc"
;
struct {
    bool vertex_divisor = false, eds3_clamp = false, eds3_polygon = false;
    bool provoking_vertex = false, eds3_a2c = false, eds3_blend = false;
    bool task_mesh_fallback = false;
    bool vrs = false, vrs_attach = false;
    uint32_t max_vertex_divisor = 0;
    VkPhysicalDeviceProperties props{};
    VkDriverId driver_id = VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
} dev;
void logf(const char*, ...) {}
void pin_subgroup(VkPipelineShaderStageCreateInfo&) {}
thread_local VkShaderModule rt_xfb_vertex = VK_NULL_HANDLE;   // (the ray tracing's transform feedback capture: unset here)
thread_local VkResult build_graphics_result = VK_SUCCESS;     // (vk_draw.cpp: what the last build came to, for the warm)
VkFormat vertex_format(int fmt) { return fmt == 1 ? VK_FORMAT_R32_SFLOAT : VK_FORMAT_UNDEFINED; }
VkFormat supported_vertex_format(VkFormat fmt) { return fmt; }
VkBlendFactor blend_factor(int) { return VK_BLEND_FACTOR_ONE; }
VkBlendOp blend_op(int) { return VK_BLEND_OP_ADD; }
uint32_t target_write_mask(const Program&, const NvnState&, int) { return 15; }
bool depth_aspect(VkFormat) { return false; }
bool has_stencil(VkFormat) { return false; }
bool gpl_libs_cached() { return false; }
bool driver_faults_on() { return false; }
namespace driver_faults {
struct Quarantine {
    enum { kReady, kBusy, kFaulted };
    int begin(uint64_t, bool) { return kReady; }
    bool end(uint64_t, bool) { return false; }
};
}
driver_faults::Quarantine& fault_quarantine() { static driver_faults::Quarantine q; return q; }
std::string driver_faults_path() { return {}; }
void driver_fault_note(uint64_t) {}
constexpr VkResult kDriverFault = static_cast<VkResult>(-77);
bool driver_cache_only = false, quick_build = false, gate_busy = false, slow_full_build = false;
int test_slow_ms() { return 0; }
VkPipelineCache pcache = VK_NULL_HANDLE, driver_ask_cache = VK_NULL_HANDLE;
uint64_t pcache_built_since_save = 0, st_pipelines = 0, st_pipeline_us = 0;
void census_pipeline(const Program&, const NvnState&, const Targets&, VkPrimitiveTopology) {}   // (ModeCensus's count: log-only)
void census_fan_made(VkPipeline, VkPrimitiveTopology) {}   // (FanKey's census on MoltenVK: log-only)

// The Windows-only optimizer workaround is not the behavior under test.
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2*) {}

struct Observed {
    unsigned calls = 0;
    bool vertex_input = false, input_assembly = false;
    uint32_t bindings = 0, attributes = 0;
    VkVertexInputBindingDescription binding{};
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    std::vector<VkDynamicState> dynamic;
    std::vector<VkShaderStageFlagBits> stages;
} observed;
std::vector<std::pair<VkPipeline, bool>> stride_modes;
VkResult graphics_with(VkPipelineCache, const VkGraphicsPipelineCreateInfo* ci, VkPipeline* out) {
    ++observed.calls;
    observed.vertex_input = ci->pVertexInputState != nullptr;
    observed.input_assembly = ci->pInputAssemblyState != nullptr;
    if (const auto* vi = ci->pVertexInputState) {
        observed.bindings = vi->vertexBindingDescriptionCount;
        observed.attributes = vi->vertexAttributeDescriptionCount;
        if (observed.bindings) observed.binding = vi->pVertexBindingDescriptions[0];
    }
    if (ci->pInputAssemblyState) observed.topology = ci->pInputAssemblyState->topology;
    observed.dynamic.assign(ci->pDynamicState->pDynamicStates,
                            ci->pDynamicState->pDynamicStates + ci->pDynamicState->dynamicStateCount);
    for (uint32_t i = 0; i < ci->stageCount; ++i) observed.stages.push_back(ci->pStages[i].stage);
    *out = reinterpret_cast<VkPipeline>(uintptr_t{stride_modes.size() + 1});
    const bool static_stride = ci->pVertexInputState &&
        std::find(observed.dynamic.begin(), observed.dynamic.end(), VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE) == observed.dynamic.end();
    stride_modes.emplace_back(*out, static_stride);
    return VK_SUCCESS;
}
#include "cut/pstate_build.inc"

// Replay actual cache decisions; buffer resolution and Vulkan calls are authored stand-ins.
#define FINE_SCOPE(...)
#define FINE_N(...)
// (what the command buffer has bound: vk_draw.cpp's CmdBound and the structs it is made of, as they are there)
#define private_memory_bound(...)   // (vk_draw.cpp's RX_VK_LMEM_LOG first binds: log-only)
VkPipeline last_pipeline = VK_NULL_HANDLE;
#include "cut/pstate_bound_parts.inc"
#include "cut/pstate_cmd_bound.inc"
;
CmdBound bound_state{};
struct BufferRef {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
#include "cut/pstate_kept_vertex.inc"
KeptVertex kept_vb[16]{};
#include "draw_key.h"
using mkwvk::vertex_bind_reuse;
using mkwvk::vertex_set_same;
using mkwvk::vertex_bind_range;
unsigned vertex_binds = 0, pipeline_binds = 0, buffer_lookups = 0, binding_errors = 0;
bool model_stride_valid = false;
VkBuffer zero_buffer = reinterpret_cast<VkBuffer>(uintptr_t{1});
uint64_t gpu_bind_stamp() { return 1; }
uint64_t lean_bind_stamp() { return gpu_bind_stamp(); }   // (RX_VK_DRAW_OVERHEAD_LEAN: =0's, the stamp itself)
BufferRef gpu_buffer_bind(uint64_t addr, uint64_t, bool) {
    ++buffer_lookups;
    return {reinterpret_cast<VkBuffer>(static_cast<uintptr_t>(addr)), 16};
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint point, VkPipeline pl) {
    ++pipeline_binds;
    if (point != VK_PIPELINE_BIND_POINT_GRAPHICS) ++binding_errors;
    const auto found = std::find_if(stride_modes.begin(), stride_modes.end(), [pl](const auto& item) { return item.first == pl; });
    if (found == stride_modes.end()) ++binding_errors;
    else if (found->second) model_stride_valid = false;
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers2(VkCommandBuffer, uint32_t first, uint32_t count,
    const VkBuffer* buffers, const VkDeviceSize* offsets, const VkDeviceSize* sizes, const VkDeviceSize* strides) {
    ++vertex_binds;
    if (first != 0 || count != 16 || !buffers || !offsets || !sizes || !strides) ++binding_errors;
    else if (buffers[2] != reinterpret_cast<VkBuffer>(uintptr_t{0x1000}) ||
             offsets[2] != 16 || sizes[2] != 64 || strides[2] != 16) ++binding_errors;
    model_stride_valid = true;
}
void replay_vertex_binding(const Program& p, VkPipeline pl, const NvnState& s) {
    VkCommandBuffer cmd = reinterpret_cast<VkCommandBuffer>(uintptr_t{1});
    CmdBound& cb = bound_state;
#include "cut/pstate_bind_pipeline.inc"
    if (p.mesh || p.fallback) return; // These draw paths return before ordinary vertex-buffer binding.
    // (draw()'s SegBind pre-pass gathers, before the vertex block: none here; no stream of these draws lies across a segment's cut)
    struct { VkBuffer buffer = VK_NULL_HANDLE; uint64_t offset = 0; explicit operator bool() const { return buffer != VK_NULL_HANDLE; } } seg_vb[16];
    const uint64_t seg_vb_bytes[16]{};
    const bool seg_vertex = false;
#include "cut/pstate_bind_vertices.inc"
    (void)vertex_complete;
}

void check(bool ok, const char* kind, int part, const char* what) {
    CAPTURE(kind);
    CAPTURE(part);
    CHECK_MESSAGE(ok, what);
}
bool dynamic(VkDynamicState state) {
    return std::find(observed.dynamic.begin(), observed.dynamic.end(), state) != observed.dynamic.end();
}
TEST_CASE("fallback, native mesh and ordinary pipelines' state; the vertex cache across them") {
    NvnState state{};
    state.nvattr = 1;
    nvn_va_st attribute{};
    attribute.fmt = 1;
    attribute.stream = 2;
    std::memcpy(&state.vattr[0], &attribute, sizeof attribute);
    state.vstream[2].stride = 16;
    Targets targets{};
    dev.props.vendorID = 0x8086;
    VkPipeline pipelines[3]{};
    for (int kind = 0; kind < 3; ++kind) {
        const char* name = kind == 0 ? "ordinary" : kind == 1 ? "native mesh" : "fallback";
        Program p;
        p.mesh = kind == 1;
        p.fallback = kind == 2;
        if (kind == 1) {
            p.stages = {{VK_SHADER_STAGE_TASK_BIT_EXT}, {VK_SHADER_STAGE_MESH_BIT_EXT}, {VK_SHADER_STAGE_FRAGMENT_BIT}};
        } else {
            if (p.fallback) p.stages = {{VK_SHADER_STAGE_COMPUTE_BIT}, {VK_SHADER_STAGE_COMPUTE_BIT}};
            p.stages.push_back({VK_SHADER_STAGE_VERTEX_BIT});
            p.stages.back().info.loads.mask = 1;
            p.stages.push_back({VK_SHADER_STAGE_FRAGMENT_BIT});
        }
        for (int part : {-1, 0}) {
            if (p.mesh && part == 0) continue; // Native mesh has no vertex-input library.
            observed = {};
            const auto pipeline = build_graphics(p, state, targets, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, part, nullptr);
            if (part == -1) pipelines[kind] = pipeline;
            check(pipeline != VK_NULL_HANDLE && observed.calls == 1, name, part, "pipeline creation reached once");
            check(observed.vertex_input == !p.mesh, name, part, "vertex-input state presence");
            check(observed.input_assembly == !p.mesh, name, part, "input-assembly state presence");
            check(observed.bindings == (kind == 0 ? 1u : 0u), name, part, "vertex binding count");
            check(observed.attributes == (kind == 0 ? 1u : 0u), name, part, "vertex attribute count");
            if (kind == 0)
                check(observed.binding.binding == 2 && observed.binding.stride == 16, name, part, "ordinary vertex binding preserved");
            if (!p.mesh)
                check(observed.topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, name, part, "input-assembly topology preserved");
            check(dynamic(VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE) == (kind == 0), name, part,
                  "dynamic stride only for ordinary vertex input");
            check(dynamic(VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY) == !p.mesh, name, part,
                  "dynamic topology retained for non-mesh graphics");
            check(dynamic(VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE) == !p.mesh, name, part,
                  "dynamic primitive restart retained for non-mesh graphics");
            const std::vector<VkShaderStageFlagBits> expected = part == 0 ? std::vector<VkShaderStageFlagBits>{}
                : p.mesh ? std::vector<VkShaderStageFlagBits>{VK_SHADER_STAGE_TASK_BIT_EXT, VK_SHADER_STAGE_MESH_BIT_EXT,
                                                             VK_SHADER_STAGE_FRAGMENT_BIT}
                         : std::vector<VkShaderStageFlagBits>{VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT};
            check(observed.stages == expected, name, part, "graphics stages preserved without fallback compute stages");
        }
    }
    state.vbuf[2].address = 0x1000;
    state.vbuf[2].size = 64;
    Program ordinary, fallback, native_mesh;
    fallback.fallback = true;
    native_mesh.mesh = true;
    replay_vertex_binding(ordinary, pipelines[0], state);
    check(vertex_binds == 1 && model_stride_valid, "sequence", -1, "first ordinary draw sets strides");
    replay_vertex_binding(fallback, pipelines[2], state);
    check(vertex_binds == 1 && !model_stride_valid, "sequence", -1, "fallback invalidates stride without a vertex bind");
    replay_vertex_binding(ordinary, pipelines[0], state);
    check(vertex_binds == 2 && model_stride_valid, "sequence", -1, "third draw rebinds identical buffers after fallback");
    check(buffer_lookups == 1, "sequence", -1, "resolved buffer reference remains cached");
    replay_vertex_binding(ordinary, pipelines[0], state);
    check(vertex_binds == 2 && pipeline_binds == 3, "sequence", -1, "repeated ordinary draw still skips redundant binds");
    replay_vertex_binding(native_mesh, pipelines[1], state);
    replay_vertex_binding(ordinary, pipelines[0], state);
    check(vertex_binds == 2 && model_stride_valid, "sequence", -1, "native mesh without vertex-input state preserves strides");
    check(binding_errors == 0, "sequence", -1, "intercepted bind arguments are intact");
}
